// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.

#include "VrmImportUI.h"
#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"
#include "UObject/Object.h"
#include "Factories/ImportSettings.h"
#include "VrmConvert.h"
#include "Misc/Paths.h"

void UVrmImportUI::ApplyFileDefaults(const FString& SourceFile)
{
	const UVrmImportUI* Defaults = GetDefault<UVrmImportUI>();
	bRemoveRootBoneRotation = Defaults->bRemoveRootBoneRotation;
	bRemoveRootBonePosition = Defaults->bRemoveRootBonePosition;
	bVrm10RemoveLocalRotation = Defaults->bVrm10RemoveLocalRotation;
	bMergeMaterial = Defaults->bMergeMaterial;
	bMergePrimitive = Defaults->bMergePrimitive;

	const FString Extension = FPaths::GetExtension(SourceFile).ToLower();
	ModelScale = Defaults->ModelScale;
	bForceTwoSided = Defaults->bForceTwoSided;
	if (Extension == TEXT("pmx"))
	{
		ModelScale = 0.1f;
		bForceTwoSided = true;
	}
	else if (Extension == TEXT("bvh"))
	{
		ModelScale = 0.01f;
	}

#if UE_VERSION_OLDER_THAN(5,2,0)
	bSingleUAssetFile = true;
#endif
}

const FImportOptionData* UVrmImportUI::GenerateOptionData() {

	FImportOptionData &d = data;

#define c(a)  d.a = a;

	d.init();

	c(bUEFN);

	c(bAPoseRetarget);

	c(bMobileBone);

	c(MaterialType);

	c(bForceOverride);

	c(ModelScale);

	c(AnimationTranslateScale);

	c(PlayRateScale);

	c(bRemoveRootBoneRotation);

	c(bRemoveRootBonePosition);

	c(bVrm10RemoveLocalRotation);

	c(bVrm10UseBindToRestPose);

	c(bVrm10Bindpose);

	c(bForceOriginalBoneName);

	c(bGenerateHumanoidRenamedMesh);

	c(bGenerateIKBone);

	c(bGenerateRigIK);

	c(bSkipPhysics);

	c(bSkipRetargeter);

	c(bSkipMorphTarget);

	c(bEnableMorphTargetNormal);

	c(bForceOriginalMorphTargetName);

	c(bRemoveBlendShapeGroupPrefix);

	c(bForceOpaque);

	c(bForceTwoSided);

	c(bSingleUAssetFile);

	c(bDefaultGridTextureMode);

	c(bBC7Mode);

	c(bMipmapGenerateMode);

	c(bUseUE5Material);

	c(bGenerateOutlineMaterial);

	c(bMergeMaterial);

	c(bMergePrimitive);

	c(bOptimizeVertex);

	c(bRemoveDegenerateTriangles);

	c(BoneWeightInfluenceNum);

	c(bSimpleRoot);

	c(bActiveBone);

	c(bSkipNoMeshBone);

	c(bIgnoreVRMValidation);

	c(bDebugOneBone);

	c(bDebugNoMesh);

	c(bDebugNoMaterial);

	c(Skeleton);

	return &data;
}

