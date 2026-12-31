// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "VrmMeshRedrawComponent.h"
#include "VrmFurComponent.generated.h"

class UTexture2D;
class FVrmFurExtension;

UENUM(BlueprintType)
enum class EVrmFurPreset : uint8 { Short, Plush, Long, Custom };

/** Attach under a GPU skinned mesh. Density controls the average number of fins per source triangle. */
UCLASS(BlueprintType, Blueprintable, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmFurComponent : public UVrmMeshRedrawComponent
{
	GENERATED_BODY()

public:
	UVrmFurComponent();

	UFUNCTION(BlueprintCallable, Category="Fur")
	void ApplyFurPreset(EVrmFurPreset Preset);

	/** Select a starting shape. Custom retains the current shape. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Fur", meta=(DisplayName="Preset"))
	EVrmFurPreset FurPreset = EVrmFurPreset::Custom;

	/** Editing length selects the segment count. Loading existing assets preserves their saved count. */
	UFUNCTION(BlueprintSetter, Category="Fur")
	void SetFurLength(float NewLength);

	UPROPERTY(EditAnywhere, BlueprintSetter=SetFurLength, Category="Fur", meta=(Units="cm", ClampMin="0", ClampMax="30"))
	float Length = 2.f;

	/** Guard fins per triangle. Zero disables fins and undercoat. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="40"))
	float Density = 4.f;

	/** Multiplier for ribbon width and strand coverage. One preserves the authored profile. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(DisplayName="Thickness", ClampMin="0.1", ClampMax="2"))
	float FurThickness = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="1"))
	float Variation = 0.36f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="1"))
	float Clumping = 0.3f;

	/** Short coat amount. Zero disables it. 1.5 preserves the authored density and relative length. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="2"))
	float Undercoat = 1.5f;

	/** Softer roots spread more and shade less. 0.5 preserves the authored profile. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="1"))
	float RootSoftness = 0.5f;

	/** Zero disables the fine surface effect. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur", meta=(ClampMin="0", ClampMax="1"))
	float FuzzStrength = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Fur")
	FLinearColor TipColor = FLinearColor::White;

	/** Lower stiffness and damping and allow more bend as softness increases. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurMotion", meta=(ClampMin="0", ClampMax="1"))
	float Softness = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurMotion", meta=(ClampMin="0", ClampMax="2"))
	float Gravity = 0.18f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurMotion", meta=(ClampMin="0", ClampMax="3"))
	float Inertia = 0.4f;

	/** Response to scene wind and fallback wind alike. Zero disables both. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurMotion", meta=(ClampMin="0", UIMax="3"))
	float Wind = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTextures")
	TObjectPtr<UTexture2D> FurMask;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTextures")
	TObjectPtr<UTexture2D> LengthMask;

	/** Tangent space direction in RG, neutral at 0.5. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTextures")
	TObjectPtr<UTexture2D> FlowMap;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTextures")
	TObjectPtr<UTexture2D> StrandNoise;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurAdvanced", meta=(ClampMin="1", ClampMax="64"))
	float StrandDensity = 13.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurAdvanced")
	FVector Flow = FVector::ZeroVector;

	/** Follow active directional sources. With none, use Wind Direction and Wind Strength. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurAdvanced")
	bool bUseSceneWind = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurAdvanced")
	FVector WindDirection = FVector::RightVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurAdvanced", meta=(ClampMin="0", ClampMax="2"))
	float Turbulence = 0.3f;

	UPROPERTY(EditAnywhere, Category="FurAdvanced")
	TSoftObjectPtr<UMaterialInterface> FuzzMaterial;

	UPROPERTY(EditAnywhere, Category="FurAdvanced")
	TSoftObjectPtr<UMaterialInterface> FinMaterial;

	/** Masked fin variant for VRM4U Subsurface Profile slots. Clear to use Fin Material for all slots. */
	UPROPERTY(EditAnywhere, Category="FurAdvanced")
	TSoftObjectPtr<UMaterialInterface> ProfileFinMaterial;

	// Preserve authored values and Blueprint access. The compact Details panel edits
	// multipliers above, never baking those multipliers into the source values.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning")
	bool bEnableFin = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning")
	bool bEnableFuzz = true;

	/** Use direct diffuse on non-profile sources. VRM4U SSSProfile slots keep their MToon inputs. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning")
	bool bUseDiffuseAlbedo = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0.01", ClampMax="10"))
	float Width = 1.25f;

	/** Extra width at the root only. Zero keeps the original profile. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="2"))
	float RootSpread = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning")
	bool bEnableUndercoat = true;

	/** Additional single-segment fins per guard fin. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(EditCondition="bEnableUndercoat", ClampMin="0", ClampMax="2"))
	float UndercoatDensity = 1.5f;

	/** Fraction of the outer coat length, after the length mask. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(EditCondition="bEnableUndercoat", ClampMin="0", ClampMax="1"))
	float UndercoatLength = 0.42f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(EditCondition="bEnableUndercoat", ClampMin="0.1", ClampMax="2"))
	float UndercoatWidth = 1.2f;

	/** Relative response to wind and movement. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(EditCondition="bEnableUndercoat", ClampMin="0", ClampMax="1"))
	float UndercoatMotion = 0.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="1", ClampMax="4"))
	int32 Segments = 2;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="1"))
	float RootBlend = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="1"))
	float RootAO = 0.18f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0.05", ClampMax="1"))
	float Thickness = 0.68f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="1"))
	float ViewCompensation = 0.25f;

	/** Multiplier for WindDirectionalSource speed times strength, including gusts. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(EditCondition="bUseSceneWind", ClampMin="0", UIMax="10"))
	float SceneWindScale = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="2"))
	float WindStrength = 0.13f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="10"))
	float WindFrequency = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="1", ClampMax="900"))
	float Stiffness = 125.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="60"))
	float Damping = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="FurTuning", meta=(ClampMin="0", ClampMax="1.5"))
	float MaxBend = 0.75f;

#if WITH_EDITOR
	using Super::PreEditChange;
	virtual void PreEditChange(FProperty* PropertyThatWillChange) override;
	virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif
	virtual void RefreshRedraw() override;
	virtual void OnUnregister() override;
	virtual void OnRegister() override;

protected:
	virtual FPrimitiveSceneProxy* CreateRedrawProxy(const USkinnedMeshComponent& Source,
		TConstArrayView<UMaterialInterface*> Materials) const override;
	virtual FBoxSphereBounds AdjustRedrawBounds(const FBoxSphereBounds& BoundsIn) const override;
	virtual UMaterialInterface* GetSlotDefault(int32 Slot, UMaterialInterface* Source) const override;
	virtual void RefreshSlotFilter() override { RefreshRedraw(); }

private:
	friend class AVrmFurPreviewActor;
	void SetPresetValues(EVrmFurPreset NewPreset);
	// Keep the same VRM4U surface graph for all columns in comparison levels.
	bool bMatchPreviewSurface = false;
	void RestoreBase();
#if WITH_EDITOR
	bool bResumeAfterPIEStart = false;
	void ResumeEditorMaterials();
	// A numeric edit unregisters the component before the new value is applied.
	// Keep weak references for that one re-registration only.
	struct FEditMaterials
	{
		TWeakObjectPtr<UMaterialInstanceDynamic> Skin;
		TWeakObjectPtr<UMaterialInstanceDynamic> Fin;
	};
	TMap<int32, FEditMaterials> EditMaterials;
#endif
	TWeakObjectPtr<USkinnedMeshComponent> AppliedSource;
	UPROPERTY(Transient, DuplicateTransient)
	TMap<int32, TObjectPtr<UMaterialInterface>> Previous;
	UPROPERTY(Transient, DuplicateTransient)
	TMap<int32, TObjectPtr<UMaterialInstanceDynamic>> Base;
	UPROPERTY(Transient, DuplicateTransient)
	TMap<int32, TObjectPtr<UMaterialInstanceDynamic>> Fins;
	TSharedPtr<FVrmFurExtension, ESPMode::ThreadSafe> Extension;
};
