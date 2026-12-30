// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshRedrawComponent.h"

#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Materials/Material.h"
#include "PrimitiveSceneInfo.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveViewRelevance.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "SceneInterface.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "SkeletalMeshDeformerHelpers.h"
#include "SkeletalRenderPublic.h"

class FVrmMeshRedrawSceneProxy final : public FPrimitiveSceneProxy
{
public:
	FVrmMeshRedrawSceneProxy(const UVrmMeshRedrawComponent& Component, const USkinnedMeshComponent& Source,
		TConstArrayView<UMaterialInterface*> DrawMaterials)
		: FPrimitiveSceneProxy(&Component)
		, SourceId(Source.GetPrimitiveSceneId())
		, ExpectedData(Source.GetSkeletalMeshRenderData())
	{
		bAlwaysHasVelocity = true;
		const USkinnedAsset& Asset = *Source.GetSkinnedAsset();
		const bool bHasMorphs = !Asset.GetMorphTargets().IsEmpty();
		LODs.SetNum(Asset.GetLODNum());
		for (int32 LOD = 0; LOD < LODs.Num(); ++LOD)
		{
			FLOD& Layout = LODs[LOD];
			if (!ExpectedData->LODRenderData.IsValidIndex(LOD)) continue;
			const FSkeletalMeshLODInfo* Info = Asset.GetLODInfo(LOD);
			const auto& Sections = ExpectedData->LODRenderData[LOD].RenderSections;
			const bool bDeformed = Source.GetMeshDeformerInstanceForLOD(LOD) != nullptr;
			// Build a compact section list once. Empty slots never enter the per-view gather.
			for (int32 Index = 0; Index < Sections.Num(); ++Index)
			{
				const int32 Mapped = Info && Info->LODMaterialMap.IsValidIndex(Index) ? Info->LODMaterialMap[Index] : INDEX_NONE;
				const int32 Slot = DrawMaterials.IsValidIndex(Mapped) ? Mapped : int32(Sections[Index].MaterialIndex);
				if (!DrawMaterials.IsValidIndex(Slot)) continue;
				UMaterialInterface* Material = DrawMaterials[Slot];
				if (!Material) continue;
				if (!Material->CheckMaterialUsage_Concurrent(bDeformed ? MATUSAGE_MeshDeformer : MATUSAGE_SkeletalMesh) ||
					(!bDeformed && bHasMorphs && !Material->CheckMaterialUsage_Concurrent(MATUSAGE_MorphTargets)))
				{
					continue;
				}
				Layout.Add({Index, Slot, Material->GetRenderProxy()});
				Relevance |= Material->GetRelevance_Concurrent(GetScene().GetShaderPlatform());
			}
		}
	}

	virtual SIZE_T GetTypeHash() const override
	{
		static const uint8 Unique = 0;
		return reinterpret_cast<SIZE_T>(&Unique);
	}

	virtual uint32 GetMemoryFootprint() const override
	{
		SIZE_T Size = sizeof(*this) + GetAllocatedSize() + LODs.GetAllocatedSize();
		for (const FLOD& Layout : LODs)
		{
			Size += Layout.GetAllocatedSize();
		}
		return uint32(Size);
	}

	virtual bool CanBeOccluded() const override
	{
		return !Relevance.bDisableDepthTest && !Relevance.bPostMotionBlurTranslucency && !ShouldRenderCustomDepth();
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View) && View->Family->EngineShowFlags.SkeletalMeshes;
		Result.bDynamicRelevance = true;
		Result.bShadowRelevance = IsShadowCast(View);
		Result.bRenderCustomDepth = ShouldRenderCustomDepth();
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Result.bRenderInDepthPass = ShouldRenderInDepthPass();
		Result.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
		Relevance.SetPrimitiveViewRelevance(Result);
		Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
		return Result;
	}

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
		uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		// Resolve each gather. The source proxy, mesh object and factory can all be replaced independently.
		const FPrimitiveSceneInfo* Info = GetScene().GetPrimitiveSceneInfo(SourceId);
		if (!Info || !Info->Proxy || Info->Proxy->IsNaniteMesh()) return;
		const FSkeletalMeshObject* Object = FSkeletalMeshDeformerHelpers::GetSkeletalMeshObject(&GetScene(), SourceId);
		if (!Object || !Object->HaveValidDynamicData()) return;
		const FSkeletalMeshRenderData& Data = Object->GetSkeletalMeshRenderData();
		if (&Data != ExpectedData) return;
		const int32 LOD = Object->GetLOD();
		if (!LODs.IsValidIndex(LOD) || !Data.LODRenderData.IsValidIndex(LOD) || !Object->LODInfo.IsValidIndex(LOD)) return;
		const int32 FirstLOD = Data.GetFirstValidLODIdx(Data.CurrentFirstLODIdx);
		if (FirstLOD == INDEX_NONE || LOD < FirstLOD) return;

		const FLOD& Layout = LODs[LOD];
		const FSkeletalMeshLODRenderData& RenderLOD = Data.LODRenderData[LOD];
		const auto* Indices = RenderLOD.MultiSizeIndexContainer.GetIndexBuffer();
		if (!Indices || !Indices->IndexBufferRHI) return;
		const TArray<bool>& Hidden = Object->LODInfo[LOD].HiddenMaterials;
		for (const FSectionDraw& Draw : Layout)
		{
			const int32 SectionIndex = Draw.SectionIndex;
			if (!RenderLOD.RenderSections.IsValidIndex(SectionIndex)) continue;
			const FSkelMeshRenderSection& Section = RenderLOD.RenderSections[SectionIndex];
			if (Section.bDisabled || !Section.NumTriangles || !Section.GetNumVertices()) continue;
			if (Hidden.IsValidIndex(Draw.Slot) && Hidden[Draw.Slot]) continue;

			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (!(VisibilityMap & (1u << ViewIndex)) || !Info->Proxy->IsShown(Views[ViewIndex])) continue;
				const FVertexFactory* Factory = Object->GetSkinVertexFactory(Views[ViewIndex], LOD, SectionIndex);
				if (!Factory || !Factory->IsInitialized()) continue;

				// Only geometry belongs to the source. Register the draw against this primitive
				// so GPU Scene, custom stencil, pass flags and primitive data remain independent.
				FMeshBatch& Batch = Collector.AllocateMesh();
				Batch.VertexFactory = Factory;
				Batch.MaterialRenderProxy = Draw.Material;
				Batch.LODIndex = LOD;
				Batch.Type = PT_TriangleList;
				Batch.ReverseCulling = IsLocalToWorldDeterminantNegative();
				Batch.CastShadow = Section.bCastShadow;
				FMeshBatchElement& Element = Batch.Elements[0];
				Element.IndexBuffer = Indices;
				Element.FirstIndex = Section.BaseIndex;
				Element.NumPrimitives = Section.NumTriangles;
				Element.MinVertexIndex = Section.GetVertexBufferIndex();
				Element.MaxVertexIndex = Element.MinVertexIndex + Section.GetNumVertices() - 1;
				Element.PrimitiveUniformBuffer = GetUniformBuffer();
				Collector.AddMesh(ViewIndex, Batch);
			}
		}
	}

private:
	struct FSectionDraw
	{
		int32 SectionIndex;
		int32 Slot;
		const FMaterialRenderProxy* Material;
	};
	using FLOD = TArray<FSectionDraw>;

	const FPrimitiveComponentId SourceId;
	const FSkeletalMeshRenderData* ExpectedData; // After construction only used for identity checks.
	TArray<FLOD> LODs;
	FMaterialRelevance Relevance;
};
#endif

FPrimitiveSceneProxy* UVrmMeshRedrawComponent::CreateSceneProxy()
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	USkinnedMeshComponent* Source = GetReadySourceMesh();
	if (Source && (Source->IsA<USkeletalMeshComponent>() || Source->IsA<UPoseableMeshComponent>()) &&
		Source->GetNumMaterials() > 0 && Source->GetSkeletalMeshRenderData())
	{
		const auto& Slots = Source->GetSkinnedAsset()->GetMaterials();
		TArray<UMaterialInterface*, TInlineAllocator<16>> DrawMaterials;
		DrawMaterials.Init(nullptr, Slots.Num());
		bool bHasDraw = false;
		for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
		{
			UMaterialInterface* SourceMaterial = Source->GetMaterial(Slot);
			UMaterialInterface* Material = ResolveMaterial(Slot, SourceMaterial);
			if (!ShouldDrawSlot(Slot, Slots[Slot].MaterialSlotName, SourceMaterial, Material)) continue;
			DrawMaterials[Slot] = Material;
			bHasDraw = true;
		}
		if (bHasDraw) return new FVrmMeshRedrawSceneProxy(*this, *Source, DrawMaterials);
	}
#endif
	return nullptr;
}
