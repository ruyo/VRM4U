// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "CoreMinimal.h"
#include "VrmMeshRedrawComponent.h"
#include "VrmMeshOutlineComponent.generated.h"

class UMaterialInstanceDynamic;
class UVrmAssetListObject;

/** MToon outlines drawn with the source mesh's GPU geometry. Parent mode reads VRM OutlineMaterials.
 * Common uses Common Material. Overrides Only draws just the materials assigned with Set Material. */
UCLASS(BlueprintType, Blueprintable, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmMeshOutlineComponent : public UVrmMeshRedrawComponent
{
	GENERATED_BODY()

public:
	/** Select the built-in VRM4U forced outline material and switch to Common mode. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category="Outline")
	void UseBuiltinOutline();

	/** Optional asset list for Parent mode. Leave empty for automatic lookup from the mesh. */
	UPROPERTY(EditAnywhere, BlueprintSetter=SetOutlineAssetList, Category="Outline", meta=(EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Parent"))
	TObjectPtr<UVrmAssetListObject> VrmAssetList;

	/** Apply the common width, color and fade to imported outlines as well. */
	UPROPERTY(EditAnywhere, BlueprintSetter=SetOverrideOutlineStyle, Category="Outline", meta=(EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Parent"))
	bool bOverrideOutlineStyle = false;

	UPROPERTY(EditAnywhere, BlueprintSetter=SetOutlineWidth, Category="Outline", meta=(ClampMin="0.0", EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Common || (MaterialMode == EVrmMeshRedrawMaterialMode::Parent && bOverrideOutlineStyle)"))
	float OutlineWidth = 1.f;

	UPROPERTY(EditAnywhere, BlueprintSetter=SetOutlineColor, Category="Outline", meta=(EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Common || (MaterialMode == EVrmMeshRedrawMaterialMode::Parent && bOverrideOutlineStyle)"))
	FLinearColor OutlineColor = FLinearColor::Black;

	UPROPERTY(EditAnywhere, BlueprintSetter=SetOutlineFadeDistance, Category="Outline", meta=(ClampMin="0.0", Units="cm", EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Common || (MaterialMode == EVrmMeshRedrawMaterialMode::Parent && bOverrideOutlineStyle)"))
	float OutlineFadeDistance = 5000.f;

	/** Use one MID in Common mode. This disables per-slot Z offset and mask transfer. */
	UPROPERTY(EditAnywhere, BlueprintSetter=SetUseSameMaterial, Category="Outline", meta=(EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Common"))
	bool bUseSameMaterial = false;

	/** Additional exclusions by zero-based material slot index. */
	UPROPERTY(EditAnywhere, BlueprintSetter=SetNoOutlineList, Category="Outline")
	TArray<int32> NoOutlineList;

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetOutlineAssetList(UVrmAssetListObject* AssetList);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetOverrideOutlineStyle(bool bOverride);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetOutlineWidth(float Width);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetOutlineColor(FLinearColor Color);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetOutlineFadeDistance(float Distance);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetUseSameMaterial(bool bSame);

	UFUNCTION(BlueprintSetter, Category="Outline")
	void SetNoOutlineList(const TArray<int32>& Indices);

	virtual void RefreshRedraw() override;
	virtual bool IsSlotEnabled(int32 Slot, FName Name) const override;
	virtual void SetMaterial(int32 ElementIndex, UMaterialInterface* Material) override;

protected:
	virtual UMaterialInterface* GetSlotDefault(int32 Slot, UMaterialInterface* SourceMaterial) const override;
	virtual void RefreshSlotFilter() override;
	virtual void SyncSource(UWorld* World) override;
	virtual void OnUnregister() override;

private:
	void UpdateOutlineInstances(bool bReloadParameters = false);
	void ApplyStyle(UMaterialInstanceDynamic& Instance) const;
	void UpdateStyle();
	bool bSkippedOverrides = false;
	bool bInstancesShared = false;

	// Keep this cook reference soft. VRM4URender loads before editor import modules.
	UPROPERTY()
	TSoftObjectPtr<UMaterialInterface> BuiltinOutline = TSoftObjectPtr<UMaterialInterface>(
		FSoftObjectPath(TEXT("/VRM4U/MaterialUtil/UE5/Material/MI_VrmMToonOptLitOutlineForce.MI_VrmMToonOptLitOutlineForce")));

	UPROPERTY(Transient, DuplicateTransient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> OutlineInstances;
};
