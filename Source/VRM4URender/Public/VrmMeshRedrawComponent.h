// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "CoreMinimal.h"
#include "Components/MeshComponent.h"
#include "VrmMeshRedrawComponent.generated.h"

class USkinnedMeshComponent;
class USkinnedAsset;

UENUM(BlueprintType)
enum class EVrmMeshRedrawMaterialMode : uint8
{
	Parent,
	Common,
	OverridesOnly
};

/** Draw the nearest skeletal or poseable mesh ancestor again using its current GPU geometry.
 *  Each component has its own materials, visibility and custom stencil. UE 5.8+, non-Nanite. */
UCLASS(BlueprintType, Blueprintable, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmMeshRedrawComponent : public UMeshComponent
{
	GENERATED_BODY()

public:
	UVrmMeshRedrawComponent();

	/** Per-slot SetMaterial overrides take priority in every mode. Overrides Only skips unset slots. */
	UPROPERTY(EditAnywhere, BlueprintSetter=SetMaterialMode, Category="Redraw")
	EVrmMeshRedrawMaterialMode MaterialMode = EVrmMeshRedrawMaterialMode::Parent;

	UPROPERTY(EditAnywhere, BlueprintSetter=SetCommonMaterial, Category="Redraw",
		meta=(EditCondition="MaterialMode == EVrmMeshRedrawMaterialMode::Common"))
	TObjectPtr<UMaterialInterface> CommonMaterial;

	/** Empty includes all slots. Match parent slot names after LOD remapping. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Redraw")
	TArray<FName> MaterialSlots;

	/** Exclusions take precedence over Material Slots and material overrides. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Redraw")
	TArray<FName> ExcludeSlots;

	UFUNCTION(BlueprintSetter, Category="Redraw")
	void SetMaterialMode(EVrmMeshRedrawMaterialMode Mode);

	UFUNCTION(BlueprintSetter, Category="Redraw")
	void SetCommonMaterial(UMaterialInterface* Material);

	UFUNCTION(BlueprintCallable, Category="Redraw")
	void SetSlotFilter(const TArray<FName>& Included, const TArray<FName>& Excluded);

	UFUNCTION(BlueprintPure, Category="Redraw")
	USkinnedMeshComponent* GetSourceMesh() const;

	/** Rebuild the proxy after changing settings directly in C++ or preparing derived materials. */
	UFUNCTION(BlueprintCallable, Category="Redraw")
	virtual void RefreshRedraw();

	virtual bool IsSlotEnabled(int32 Slot, FName Name) const;

	virtual int32 GetNumMaterials() const override;
	virtual UMaterialInterface* GetMaterial(int32 ElementIndex) const override;
	virtual int32 GetMaterialIndex(FName MaterialSlotName) const override;
	virtual TArray<FName> GetMaterialSlotNames() const override;
	virtual bool IsMaterialSlotNameValid(FName MaterialSlotName) const override;
	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FMatrix GetRenderMatrix() const override;
	virtual void UpdateBounds() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

protected:
	/** Called after slot resolution and filtering. DrawMaterials is valid only during this call. */
	virtual FPrimitiveSceneProxy* CreateRedrawProxy(const USkinnedMeshComponent& Source,
		TConstArrayView<UMaterialInterface*> DrawMaterials) const;

	/** Apply the same world-space adjustment when computing bounds and checking for source changes. */
	virtual FBoxSphereBounds AdjustRedrawBounds(const FBoxSphereBounds& SourceBounds) const { return SourceBounds; }

	static bool IsVrmNone(const UMaterialInterface* Material);
	USkinnedMeshComponent* GetReadySourceMesh() const;
	UMaterialInterface* ResolveMaterial(int32 Slot, UMaterialInterface* SourceMaterial) const;
	virtual UMaterialInterface* GetSlotDefault(int32 Slot, UMaterialInterface* SourceMaterial) const;
	bool ShouldDrawSlot(int32 Slot, FName Name, UMaterialInterface* SourceMaterial, UMaterialInterface* Material) const;
	virtual void RefreshSlotFilter();
	virtual void SyncSource(UWorld* World);
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	virtual void OnAttachmentChanged() override;

private:
	TWeakObjectPtr<USkinnedMeshComponent> LastSource;
	TWeakObjectPtr<USkinnedAsset> LastAsset;
	bool bWaitingForAsset = false;
};
