// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "VrmMeshShadowCaptureComponent.generated.h"

class UTextureRenderTarget2D;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UCanvas;
class FVrmMeshShadowCaptureExtension;

UENUM(BlueprintType)
enum class EVrmMeshShadowCaptureMaterialMode : uint8
{
	ParentMaterials UMETA(DisplayName = "Use Mesh Materials"),
	Dedicated UMETA(DisplayName = "Use Shadow Material")
};

/** Orthographic shadow of selected material slots on the nearest skinned mesh ancestor (UE 5.4+).
 *  The capture projects along its own local +X. Intermediate scene components are supported. */
UCLASS(BlueprintType, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmMeshShadowCaptureComponent : public USceneComponent
{
	GENERATED_BODY()
public:
	UVrmMeshShadowCaptureComponent();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mesh Shadow Capture")
	bool bEnabled = true;

	/** Use the current Direct Lights or previous TLV sample from a Vrm Light Direction ancestor (UE 5.6-5.9).
	 * GPU projection still rotates when Skip CPU Rotation is enabled on the ancestor.
	 * Disable to project from the scene component transform. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mesh Shadow Capture", meta=(DisplayName="Use GPU Light Direction"))
	bool bUseGPULightDirection = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mesh Shadow Capture", meta=(ClampMin="0.01", Units="cm"))
	float OrthoWidth = 35.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mesh Shadow Capture", meta=(Units="cm"))
	float NearPlane = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Mesh Shadow Capture", meta=(Units="cm"))
	float FarPlane = 60.f;

	/** Names of slots on the nearest skinned mesh ancestor. An empty list includes all slots. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster")
	TArray<FName> MaterialSlots;

	/** Use Mesh Materials evaluates each mesh slot with its current overrides. Use Shadow Material applies ShadowMaterial or the built-in alpha caster. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster")
	EVrmMeshShadowCaptureMaterialMode MaterialMode = EVrmMeshShadowCaptureMaterialMode::ParentMaterials;

	/** Optional surface material with Used with Skeletal Mesh enabled. Leave empty for the built-in caster. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster", meta=(EditCondition="MaterialMode == EVrmMeshShadowCaptureMaterialMode::Dedicated"))
	TObjectPtr<UMaterialInterface> ShadowMaterial;

	/** Built-in mode samples UV0 alpha. If the parameter is missing the section casts a solid shadow. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster", meta=(EditCondition="MaterialMode == EVrmMeshShadowCaptureMaterialMode::Dedicated && ShadowMaterial == nullptr"))
	bool bUseOpacityMask = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster", meta=(EditCondition="MaterialMode == EVrmMeshShadowCaptureMaterialMode::Dedicated && ShadowMaterial == nullptr && bUseOpacityMask"))
	FName MaskTextureParameter = TEXT("mtoon_tex_MainTex");

	/** Cutoff for translucent materials and the built-in caster. Masked surfaces use their own clip value. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow Caster", meta=(ClampMin="0", ClampMax="1"))
	float MaskThreshold = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings", meta=(ClampMin="16", ClampMax="4096"))
	int32 Resolution = 1024;

	/** 1 = hard, 2/3/4 = filtered with a 2/4/6 texel footprint. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings", meta=(ClampMin="1", ClampMax="4"))
	int32 PCFQuality = 2;

	/** Always refresh on the first eligible view of each frame while enabled. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, DuplicateTransient, Category="Capture Settings")
	bool bCaptureEveryFrame = true;

	/** Always ignore the mesh's recent render history. This does not force mesh animation or skinning. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, DuplicateTransient, Category="Capture Settings")
	bool bUpdateWhenNotRendered = true;

	/** Optional dedicated output. Reinitialized to linear R32f, Resolution x Resolution. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Output")
	TObjectPtr<UTextureRenderTarget2D> RT_ShadowDepth;

	/** Optional dedicated output. Reinitialized to linear RGBA32f, 10 x 64. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Output")
	TObjectPtr<UTextureRenderTarget2D> RT_ShadowProjectionData;

	/** Actual outputs, including automatically created transient targets. */
	UPROPERTY(Transient, DuplicateTransient, BlueprintReadOnly, Category="Output")
	TObjectPtr<UTextureRenderTarget2D> ShadowDepth;

	UPROPERTY(Transient, DuplicateTransient, BlueprintReadOnly, Category="Output")
	TObjectPtr<UTextureRenderTarget2D> ShadowProjectionData;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Debug")
	bool bDrawFrustum = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Debug")
	bool bPreviewShadowDepth = false;

	/** Request a refresh on the next rendered view, even if already captured this frame. */
	UFUNCTION(BlueprintCallable, Category="Mesh Shadow Capture")
	void CaptureShadow();

	UFUNCTION(BlueprintCallable, Category="Mesh Shadow Capture")
	bool ApplyToMaterial(UMaterialInstanceDynamic* Material, FName DepthParameter = "ShadowDepth", FName ProjectionParameter = "ShadowProjectionData");

protected:
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	virtual void OnAttachmentChanged() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
	friend class FVrmMeshShadowCaptureExtension;
	bool EnsureTargets();
	void DrawPreview(UCanvas* Canvas, APlayerController* Controller);

	UPROPERTY(Transient, DuplicateTransient)
	TObjectPtr<UTextureRenderTarget2D> AutoDepth;

	UPROPERTY(Transient, DuplicateTransient)
	TObjectPtr<UTextureRenderTarget2D> AutoProjection;

	TSharedPtr<FVrmMeshShadowCaptureExtension, ESPMode::ThreadSafe> Extension;
	FDelegateHandle PreviewHandle;
	bool bRequested = true;
	bool bHasCapture = false;
	uint64 LastFrame = MAX_uint64;
};
