// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.

#include "VrmConvertMorphTarget.h"
#include "VrmConvert.h"

#include "VrmAssetListObject.h"
#include "LoaderBPFunctionLibrary.h"
#include "VRM4ULoaderLog.h"

#include "Engine/SkeletalMesh.h"
#include "RenderingThread.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Animation/MorphTarget.h"

#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"

#include "Algo/BinarySearch.h"
#include "Async/ParallelFor.h"

#if WITH_EDITOR

#if !UE_VERSION_OLDER_THAN(5,5,0)
#include "Editor.h"
#endif

#if UE_VERSION_OLDER_THAN(5,8,0)
#else
#include "MeshDescription.h"
#include "MeshAttributes.h"
#include "SkeletalMeshAttributes.h"
#endif // 5.8

#endif // editor

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/mesh.h>
#include <assimp/postprocess.h>
#include <assimp/GltfMaterial.h>
#include <assimp/vrm/vrmmeta.h>

namespace {
	bool PopulateMorphLOD0(USkeletalMesh* Mesh, UMorphTarget* Morph, TArray<FMorphTargetDelta>&& Deltas)
	{
#if WITH_EDITOR
		const auto& Sections = Mesh->GetImportedModel()->LODModels[0].Sections;
		Morph->PopulateDeltas(Deltas, 0, Sections);
		if (!Morph->HasValidData())
		{
			return false;
		}
#else
		const auto& Sections = Mesh->GetResourceForRendering()->LODRenderData[0].RenderSections;
		// Match PopulateDeltas' position threshold when deciding whether to keep the target.
		if (!Deltas.ContainsByPredicate([](const FMorphTargetDelta& Delta)
		{
			return Delta.PositionDelta.SizeSquared() > FMath::Square(THRESH_POINTS_ARE_NEAR);
		}))
		{
			return false;
		}
#endif

#if UE_VERSION_OLDER_THAN(5,0,0)
		auto& Models = Morph->MorphLODModels;
#else
		auto& Models = Morph->GetMorphLODModels();
#endif
		Models.SetNum(1);
		FMorphTargetLODModel& Model = Models[0];
		// Keep VRM4U's full set of deltas, including small movements on other sections.
		Model.Vertices = MoveTemp(Deltas);
		Model.NumBaseMeshVerts = Model.Vertices.Num();
#if !UE_VERSION_OLDER_THAN(5,0,0)
		Model.NumVertices = Model.Vertices.Num();
#endif
		Model.Vertices.Sort([](const FMorphTargetDelta& A, const FMorphTargetDelta& B)
		{
			return A.SourceIdx < B.SourceIdx;
		});

		// GPU skinning only applies the morph to the sections listed here.
		Model.SectionIndices.Reset();
		for (int32 SectionIndex = 0; SectionIndex < Sections.Num(); ++SectionIndex)
		{
			const auto& Section = Sections[SectionIndex];
			const uint32 First = Section.GetVertexBufferIndex();
			const uint32 End = First + Section.GetNumVertices();
			const int32 Index = Algo::LowerBoundBy(Model.Vertices, First, &FMorphTargetDelta::SourceIdx);
			if (Model.Vertices.IsValidIndex(Index) && Model.Vertices[Index].SourceIdx < End)
			{
				Model.SectionIndices.Add(SectionIndex);
			}
		}
		return true;
	}
}

static bool readMorph2(TArray<FMorphTargetDelta> &MorphDeltas, aiString targetName,const aiScene *aiData, const UVrmAssetListObject *assetList) {

	MorphDeltas.Reset(0);
	uint32_t currentVertex = 0;

	FMorphTargetDelta morphinit;
#if	UE_VERSION_OLDER_THAN(5,0,0)
	morphinit.PositionDelta = FVector::ZeroVector;
	morphinit.SourceIdx = 0;
	morphinit.TangentZDelta = FVector::ZeroVector;
#else
	morphinit.PositionDelta = FVector3f::ZeroVector;
	morphinit.SourceIdx = 0;
	morphinit.TangentZDelta = FVector3f::ZeroVector;
#endif

	for (uint32_t m = 0; m < aiData->mNumMeshes; ++m) {
		const auto &mesh = assetList->MeshReturnedData->meshInfo[m];

		const aiMesh &aiM = *(aiData->mMeshes[m]);

		for (uint32_t a = 0; a < aiM.mNumAnimMeshes; ++a) {
			const aiAnimMesh &aiA = *(aiM.mAnimMeshes[a]);
			if (targetName != aiA.mName) {
				continue;
			}

			if (aiM.mNumVertices != aiA.mNumVertices) {
				UE_LOG(LogVRM4ULoader, Warning, TEXT("Skipping morph with mismatched vertex count."));
				continue;
			}

			TArray<FMorphTargetDelta> tmpData;
			tmpData.Reserve(aiA.mNumVertices);

			const bool bIncludeNormal = VRMConverter::Options::Get().IsEnableMorphTargetNormal() && aiA.mNormals && aiM.mNormals;

			int VertexCount = 0;

			for (uint32_t i = 0; i < aiA.mNumVertices; ++i) {

				if (mesh.vertexUseFlag.Num() > 0) {
					if (mesh.vertexUseFlag[i] == false) {
						continue;
					}
				}

#if	UE_VERSION_OLDER_THAN(5,0,0)
				FMorphTargetDelta v = { FVector::ZeroVector, FVector::ZeroVector, 0 };
#else
				FMorphTargetDelta v = { FVector3f::ZeroVector, FVector3f::ZeroVector, 0 };
#endif
				v.SourceIdx = VertexCount + currentVertex;
				++VertexCount;

				if (aiA.mVertices) {

					auto aiV = aiA.mVertices[i] - aiM.mVertices[i];

					v.PositionDelta.Set(
						-aiV[0] * 100.f,
						aiV[2] * 100.f,
						aiV[1] * 100.f
					);

					if (VRMConverter::Options::Get().IsVRM10Model()) {
						v.PositionDelta.Set(
							aiV[0] * 100.f,
							-aiV[2] * 100.f,
							aiV[1] * 100.f
						);
					}

					// apply original root bone rotation
					FVector tmp;
					tmp.Set(v.PositionDelta.X, v.PositionDelta.Y, v.PositionDelta.Z);
					tmp = assetList->model_root_transform.TransformVector(tmp);
					v.PositionDelta.Set(tmp.X, tmp.Y, tmp.Z);
				}

				v.PositionDelta *= VRMConverter::Options::Get().GetModelScale();


				if (bIncludeNormal) {

					auto aiV = aiA.mNormals[i] - aiM.mNormals[i];

#if	UE_VERSION_OLDER_THAN(5,0,0)
					FVector n(
#else
					FVector3f n(
#endif
						-aiV[0],
						aiV[2],
						aiV[1]);

					if (VRMConverter::Options::Get().IsVRM10Model()) {
						n.Set(
							aiV[0],
							-aiV[2],
							aiV[1]);
					}

					if (n.Size() > 1.f) {
						v.TangentZDelta = n.GetUnsafeNormal();
					}

					if (VRMConverter::Options::Get().IsVRM10Model()) {
						v.TangentZDelta.X *= -1.f;
						v.TangentZDelta.Y *= -1.f;
					}
				}

				// skip invalid vertex data
				if (v.PositionDelta.Size() == 0) {
					if (bIncludeNormal == false) {
						continue;
					}
					if (v.TangentZDelta.Size() == 0) {
						continue;
					}
				}

				tmpData.Add(v);
			} // vertex loop


			MorphDeltas.Append(tmpData);
		}
		if (mesh.vertexUseFlag.Num() > 0) {
			currentVertex += mesh.useVertexCount;
		}else{
			currentVertex += aiM.mNumVertices;
		}
	}
	return MorphDeltas.Num() != 0;
}


bool VRMConverter::ConvertMorphTarget(UVrmAssetListObject *vrmAssetList) {
	if (Options::Get().IsSkipMorphTarget()) {
		return true;
	}

	if (vrmAssetList->SkeletalMesh == nullptr) {
		return false;
	}

	USkeletalMesh *sk = vrmAssetList->SkeletalMesh;

	TArray<FString> MorphNameList;
	TArray<FString> MorphNameList_Strict;
	TMap<FString, FString> MorphName_Orig_to_Name;

	TArray<UMorphTarget*> MorphTargetList;
	TMap<FString, UMorphTarget*> MorphNameToTargetMap; // UE5.8用: 名前とターゲットのマッピング

	for (uint32_t m = 0; m < aiData->mNumMeshes; ++m) {
		const aiMesh &aiM = *(aiData->mMeshes[m]);
		for (uint32_t a = 0; a < aiM.mNumAnimMeshes; ++a) {
			const aiAnimMesh &aiA = *(aiM.mAnimMeshes[a]);
			//aiA.
			TArray<FMorphTargetDelta> MorphDeltas;

			FString morphName = UTF8_TO_TCHAR(aiA.mName.C_Str());
			FString morphNameOrg = morphName;
			if (VRMConverter::Options::Get().IsForceOriginalMorphTargetName()) {
			}else{

				auto mName = MorphName_Orig_to_Name.Find(morphNameOrg);
				if (mName) {
					continue;
					//morphName = *mName;
				} else {
					morphName = VRMUtil::MakeName(morphName);

					bool isInvalidName = VRMUtil::IsNoSafeName(morphName);

					auto tmp = morphName;
					int i = 0;
					while (MorphNameList.Find(tmp) != INDEX_NONE || isInvalidName) {
						++i;
						isInvalidName = false;
						tmp = TEXT("UE5EA_patch_") + morphName + TEXT("_") + FString::FromInt(i);
					}
					morphName = tmp;

					MorphName_Orig_to_Name.Add(morphNameOrg, morphName);
				}

			}
			if (morphName == TEXT("")) {
				//morphName = FString::Printf("%d_%d", m, a);
			}


			if (MorphNameList.Find(morphName) != INDEX_NONE) {
//				continue;
			}

			MorphNameList.AddUnique(morphName);
			MorphNameList_Strict.AddUnique(morphNameOrg);
			if (readMorph2(MorphDeltas, aiA.mName, aiData, vrmAssetList) == false) {
				continue;
			}

			//FString sss = FString::Printf(TEXT("%02d_%02d_"), m, a) + FString(aiA.mName.C_Str());
			FString sss = morphName;// FString::Printf(TEXT("%02d_%02d_"), m, a) + FString();
			UMorphTarget *mt = NewObject<UMorphTarget>(sk, *sss);

			if (PopulateMorphLOD0(sk, mt, MoveTemp(MorphDeltas))) {
				mt->BaseSkelMesh = sk;
				MorphTargetList.Add(mt);
				MorphNameToTargetMap.Add(morphName, mt); // UE5.8用: マッピングを追加
			}
		}
	}

#if WITH_EDITOR

#if UE_VERSION_OLDER_THAN(5,8,0)

	// to avoid no morph target
	// on Immediate
	VRMSetUseLegacyMeshDerivedDataKey(sk, true);

	FSkeletalMeshImportData RawMesh;
	sk->LoadLODImportedData(0, RawMesh);

	RawMesh.MorphTargetNames = MorphNameList;



	sk->SaveLODImportedData(0, RawMesh);
	sk->SetLODImportedDataVersions(0, ESkeletalMeshGeoImportVersions::Before_Versionning, ESkeletalMeshSkinningImportVersions::Before_Versionning);
#else
	// UE5.8以降: MeshDescriptionに直接モーフターゲットを登録
	FMeshDescription* MeshDescription = sk->GetMeshDescription(0);

	// MeshDescriptionがnullの場合は、LODImportedDataから作成
	if (!MeshDescription)
	{
		FSkeletalMeshImportData RawMesh;
		sk->LoadLODImportedData(0, RawMesh);

		// ImportedDataからMeshDescriptionを作成
		FMeshDescription TempMeshDescription;
		FSkeletalMeshAttributes MeshAttributes(TempMeshDescription);
		MeshAttributes.Register();

		// 頂点位置の追加
		TVertexAttributesRef<FVector3f> VertexPositions = MeshAttributes.GetVertexPositions();
		for (int32 i = 0; i < RawMesh.Points.Num(); ++i)
		{
			FVertexID VertexID = TempMeshDescription.CreateVertex();
			VertexPositions[VertexID] = FVector3f(RawMesh.Points[i]);
		}

		// 面とウェッジの追加
		TMap<int32, FPolygonGroupID> MaterialIndexToPolygonGroupID;
		for (int32 FaceIndex = 0; FaceIndex < RawMesh.Faces.Num(); ++FaceIndex)
		{
			const SkeletalMeshImportData::FTriangle& Face = RawMesh.Faces[FaceIndex];

			// ポリゴングループの取得または作成
			FPolygonGroupID PolygonGroupID;
			if (!MaterialIndexToPolygonGroupID.Contains(Face.MatIndex))
			{
				PolygonGroupID = TempMeshDescription.CreatePolygonGroup();
				MaterialIndexToPolygonGroupID.Add(Face.MatIndex, PolygonGroupID);
			}
			else
			{
				PolygonGroupID = MaterialIndexToPolygonGroupID[Face.MatIndex];
			}

			// 三角形の頂点インデックス
			TArray<FVertexInstanceID> VertexInstanceIDs;
			VertexInstanceIDs.SetNum(3);

			for (int32 CornerIndex = 0; CornerIndex < 3; ++CornerIndex)
			{
				int32 WedgeIndex = FaceIndex * 3 + CornerIndex;
				const SkeletalMeshImportData::FVertex& Wedge = RawMesh.Wedges[Face.WedgeIndex[CornerIndex]];

				FVertexInstanceID VertexInstanceID = TempMeshDescription.CreateVertexInstance(FVertexID(Wedge.VertexIndex));
				VertexInstanceIDs[CornerIndex] = VertexInstanceID;

				// UVの設定
				TVertexInstanceAttributesRef<FVector2f> UVs = MeshAttributes.GetVertexInstanceUVs();
				UVs.Set(VertexInstanceID, 0, FVector2f(Wedge.UVs[0]));

				// 法線の設定
				TVertexInstanceAttributesRef<FVector3f> Normals = MeshAttributes.GetVertexInstanceNormals();
				Normals[VertexInstanceID] = FVector3f(Face.TangentZ[CornerIndex]);

				// 接線の設定
				TVertexInstanceAttributesRef<FVector3f> Tangents = MeshAttributes.GetVertexInstanceTangents();
				Tangents[VertexInstanceID] = FVector3f(Face.TangentX[CornerIndex]);

				// バイノーマルの設定
				TVertexInstanceAttributesRef<float> BinormalSigns = MeshAttributes.GetVertexInstanceBinormalSigns();
				BinormalSigns[VertexInstanceID] = GetBasisDeterminantSign(
					FVector(Face.TangentX[CornerIndex].GetSafeNormal()), 
					FVector(Face.TangentY[CornerIndex].GetSafeNormal()), 
					FVector(Face.TangentZ[CornerIndex].GetSafeNormal())
				);
			}

			// ポリゴンの作成
			TempMeshDescription.CreatePolygon(PolygonGroupID, VertexInstanceIDs);
		}

		// スキニング情報の追加
		// UE5.8ではスキニング情報はVertexに紐付く
		FSkinWeightsVertexAttributesRef VertexSkinWeights = MeshAttributes.GetVertexSkinWeights();

		// インフルエンスをVertexIDごとにグループ化
		TMap<int32, TArray<SkeletalMeshImportData::FRawBoneInfluence>> VertexInfluences;
		for (const SkeletalMeshImportData::FRawBoneInfluence& Influence : RawMesh.Influences)
		{
			VertexInfluences.FindOrAdd(Influence.VertexIndex).Add(Influence);
		}

		// 各頂点のスキニング情報を設定
		for (const auto& Pair : VertexInfluences)
		{
			FVertexID VertexID(Pair.Key);
			if (TempMeshDescription.IsVertexValid(VertexID))
			{
				const TArray<SkeletalMeshImportData::FRawBoneInfluence>& Influences = Pair.Value;

				// インフルエンスをウェイトでソート（降順）
				TArray<SkeletalMeshImportData::FRawBoneInfluence> SortedInfluences = Influences;
				SortedInfluences.Sort([](const SkeletalMeshImportData::FRawBoneInfluence& A, const SkeletalMeshImportData::FRawBoneInfluence& B) {
					return A.Weight > B.Weight;
				});

				// 最大4つのインフルエンスを設定
				TArray<UE::AnimationCore::FBoneWeight> BoneWeightArray;
				for (int32 i = 0; i < FMath::Min(SortedInfluences.Num(), 4); ++i)
				{
					BoneWeightArray.Add(UE::AnimationCore::FBoneWeight(SortedInfluences[i].BoneIndex, SortedInfluences[i].Weight));
				}
				VertexSkinWeights.Set(VertexID, TArrayView<const UE::AnimationCore::FBoneWeight>(BoneWeightArray));
			}
		}

		// 基本メッシュデータをMeshDescriptionに変換
		sk->CreateMeshDescription(0, MoveTemp(TempMeshDescription));
		sk->CommitMeshDescription(0);

		// 再度取得
		MeshDescription = sk->GetMeshDescription(0);
	}

	if (MeshDescription)
	{
		FSkeletalMeshAttributes MeshAttributes(*MeshDescription);
		MeshAttributes.Register();

		// 各モーフターゲットをMeshDescriptionに登録
		for (const FString& MorphName : MorphNameList)
		{
			UMorphTarget** mtPtr = MorphNameToTargetMap.Find(MorphName);
			if (!mtPtr || !(*mtPtr))
			{
				continue;
			}

			UMorphTarget* mt = *mtPtr;

			// モーフターゲット属性を登録（法線なし）
			if (MeshAttributes.RegisterMorphTargetAttribute(*MorphName, false))
			{
				TVertexAttributesRef<FVector3f> PositionDelta = MeshAttributes.GetVertexMorphPositionDelta(*MorphName);

				// モーフターゲットのデルタデータを取得
				const FMorphTargetLODModel& MorphLODModel = mt->GetMorphLODModels()[0];

				// 各頂点のデルタをMeshDescriptionに設定
				for (const FMorphTargetDelta& Delta : MorphLODModel.Vertices)
				{
					// SourceIdxからVertexIDを取得
					FVertexID VertexID(Delta.SourceIdx);
					if (MeshDescription->IsVertexValid(VertexID))
					{
						PositionDelta.Set(VertexID, Delta.PositionDelta);
					}
				}
			}
		}

		sk->CommitMeshDescription(0);
	}

#endif
#endif // editor

#if	UE_VERSION_OLDER_THAN(5,0,0)
#else
	{
		FSkeletalMeshLODInfo* LODInfoPtr = sk->GetLODInfo(0);
		if (LODInfoPtr) {
			LODInfoPtr->ReductionSettings.NumOfTrianglesPercentage = 1.f;
		}
	}
#endif

	{
		// remove all morph & morph curve
		sk->UnregisterAllMorphTarget();

#if WITH_EDITOR
#if	UE_VERSION_OLDER_THAN(5,3,0)
#else
		{
			TArray<FName> namelist;
			VRMGetSkeleton(sk)->GetCurveMetaDataNames(namelist);
			for (auto name : namelist) {
				FCurveMetaData* m = VRMGetSkeleton(sk)->GetCurveMetaData(name);
				if (m == nullptr) continue;
				if (m->Type.bMorphtarget) {
					VRMGetSkeleton(sk)->RemoveCurveMetaData(name);
				}
			}
		}
#endif
#endif
	}

#if	UE_VERSION_OLDER_THAN(5,8,0)
	for (int i=0; i<MorphTargetList.Num(); ++i){
		auto *mt = MorphTargetList[i];
		if (i == MorphTargetList.Num() - 1) {
			sk->RegisterMorphTarget(mt);
		} else {
			VRMGetMorphTargets(sk).Add(mt);
		}
	}

#else

	// UE5.8: Register all morph targets using RegisterMorphTarget
	for (int i=0; i<MorphTargetList.Num(); ++i){
		auto *mt = MorphTargetList[i];
		sk->RegisterMorphTarget(mt, false);
	}
	sk->InitMorphTargets(true);
	sk->SetMorphTargets(MorphTargetList);

	//MorphLODModelsPerTargetName
#endif

	USkeleton* Skeleton = VRMGetSkeleton(sk);
	for (auto name : MorphNameList) {
#if WITH_EDITOR && !UE_VERSION_OLDER_THAN(5,5,0)
		// UnrealEditor -game has no GEditor. Create the curve without an undo transaction.
		if (!GEditor)
		{
			Skeleton->AddCurveMetaData(*name, /*bTransact=*/false);
		}
#endif
		FCurveMetaData* FoundCurveMetaData = Skeleton->GetCurveMetaData(*name);
		if (FoundCurveMetaData) {
			FoundCurveMetaData->Type.bMorphtarget = true;
			continue;
		}

		Skeleton->AccumulateCurveMetaData(*name, false, true);
	}

#if WITH_EDITOR
#if UE_VERSION_OLDER_THAN(5,8,0)
	sk->PostEditChange();
#else
	// UE5.8: Force rebuild of skeletal mesh before PostEditChange
	sk->Build();
	sk->PostEditChange();
#endif
#else

	if (sk->GetResourceForRendering()) {
		if (sk->GetResourceForRendering()->LODRenderData.Num() > 0) {

#if	UE_VERSION_OLDER_THAN(5,0,0)
#else
			if (VRMConverter::IsImportMode() == false) {
				for (auto& RenderSection : sk->GetResourceForRendering()->LODRenderData[0].RenderSections) {
					RenderSection.DuplicatedVerticesBuffer.DupVertData.SetNum(1);
				}
			}
#endif

#if	UE_VERSION_OLDER_THAN(5,4,0)
			sk->GetResourceForRendering()->LODRenderData[0].InitResources(false, 0, VRMGetMorphTargets(sk), sk);
#else
			{
				TArray<UMorphTarget*> morphtargets;
				for (auto morphtarget : VRMGetMorphTargets(sk)) {
					morphtargets.Add(morphtarget);
				}
#if UE_VERSION_OLDER_THAN(5,7,0)
			sk->GetResourceForRendering()->LODRenderData[0].InitResources(false, 0, morphtargets, sk);
#else
			sk->GetResourceForRendering()->LODRenderData[0].InitResources(false, 0, sk);
#endif

			}
#endif
		}
	}

#endif // editor

	return true;
}


VrmConvertMorphTarget::VrmConvertMorphTarget()
{
}

VrmConvertMorphTarget::~VrmConvertMorphTarget()
{
}
