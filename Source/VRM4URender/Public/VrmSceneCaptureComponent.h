// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.

#pragma once

#include "Components/SceneCaptureComponent2D.h"
#include "Misc/EngineVersionComparison.h"
#include "VrmSceneCaptureComponent.generated.h"

//DECLARE_LOG_CATEGORY_EXTERN(LogCineCapture, Log, All);

class FVrmSceneCaptureSceneViewExtension;
class ULightComponent;
class UPrimitiveComponent;

UENUM(BlueprintType)
enum class EVrmShadowLightSelection : uint8
{
	AutoDirectional,
	Component,
	ComponentTag
};

UENUM(BlueprintType)
enum class EVrmShadowMaskSource : uint8
{
	None,
	AutoDirectional,
	Component,
	ComponentTag,
	AllWithComponentTag,
	CapturedAtlas UMETA(Hidden), // Keep existing channel assignments and enum values valid.
	AllLocalLights
};

USTRUCT(BlueprintType)
struct VRM4URENDER_API FVrmShadowMaskChannel
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow")
	EVrmShadowMaskSource Source = EVrmShadowMaskSource::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow", meta=(EditCondition="Source == EVrmShadowMaskSource::Component", EditConditionHides))
	TObjectPtr<ULightComponent> Component;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow", meta=(EditCondition="Source == EVrmShadowMaskSource::ComponentTag || Source == EVrmShadowMaskSource::AllWithComponentTag", EditConditionHides))
	FName ComponentTag;

	/** Filter this channel at the current UE shadow quality. Disable for a single depth comparison per projection. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Shadow", meta=(DisplayName="PCF"))
	bool bPCF = true;
};

/**
* Scene Capture component that follows the level editor viewport associated
* with its world or Player 0's game view, and copies GBuffer-derived and
* scene-texture data into render targets.
*/
UCLASS(meta = (BlueprintSpawnableComponent))
//UCLASS(hidecategories = (Transform, Collision, Object, Physics, SceneComponent, PostProcessVolume, Projection, Rendering, PlanarReflection), ClassGroup = Rendering, editinlinenew, meta = (BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmSceneCaptureComponent2D : public USceneCaptureComponent2D
{
	GENERATED_UCLASS_BODY()
public:
	
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_BaseColor;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_Normal;

	/** Metallic / Specular / Roughness (GBufferB) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_MRS;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_Depth;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_CustomStencil;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings")
	TObjectPtr<UTextureRenderTarget2D> RT_CustomDepth;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings", meta = (UIMin = 1.0, UIMax = 10.0))
	float RenderTargetResolutionDivisorX = 1.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Capture Settings", meta = (UIMin = 1.0, UIMax = 10.0))
	float RenderTargetResolutionDivisorY = 1.f;

public:
	/** Optional linear RGB visibility mask. Each channel is 1 outside its lights' influence. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	TObjectPtr<UTextureRenderTarget2D> RT_ShadowMask;

	/** Divide the unscaled view width for the RGB shadow mask independently of other outputs. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow", meta=(ClampMin="1", UIMin="1", UIMax="10"))
	float ShadowMaskResolutionDivisorX = 1.f;

	/** Divide the unscaled view height for the RGB shadow mask independently of other outputs. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow", meta=(ClampMin="1", UIMin="1", UIMax="10"))
	float ShadowMaskResolutionDivisorY = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	FVrmShadowMaskChannel ShadowMaskR;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	FVrmShadowMaskChannel ShadowMaskG;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	FVrmShadowMaskChannel ShadowMaskB;

	/** Raw light depth atlas. Use an R32f render target; its dimensions set the atlas resolution. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	TObjectPtr<UTextureRenderTarget2D> RT_ShadowDepth;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	EVrmShadowLightSelection ShadowLightSelection = EVrmShadowLightSelection::AutoDirectional;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow", meta=(EditCondition="ShadowLightSelection == EVrmShadowLightSelection::Component", EditConditionHides))
	TObjectPtr<ULightComponent> TargetLightComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow", meta=(EditCondition="ShadowLightSelection == EVrmShadowLightSelection::ComponentTag", EditConditionHides))
	FName ShadowLightTag;

	/** Optional world-space bounds for directional VSM extraction. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	TObjectPtr<UPrimitiveComponent> ShadowBoundsComponent;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow", meta=(ClampMin="1", Units="cm"))
	float ShadowCaptureDistance = 3000.f;

	/** Game-thread result of resolving the component/tag. GPU availability is encoded in ShadowProjectionData. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category="Capture Settings|Shadow")
	FString ShadowLightSelectionError;

	/** Optional projection table for this capture. Initialized to 10 x 64 linear RGBA32f. Use a separate target per capture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Capture Settings|Shadow")
	TObjectPtr<UTextureRenderTarget2D> RT_ShadowProjectionData;

	/** Projection table used by the last shadow capture: the assigned target or a component-owned transient target. */
	UPROPERTY(Transient, DuplicateTransient, BlueprintReadOnly, Category="Capture Settings|Shadow")
	TObjectPtr<UTextureRenderTarget2D> ShadowProjectionData;

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	virtual void UpdateSceneCaptureContents(FSceneInterface* Scene, ISceneRenderBuilder& SceneRenderBuilder) override;
#endif

	virtual void OnComponentCreated() override;
	virtual void OnRegister() override;
	virtual void OnUnregister() override;

	virtual void TickComponent(float DeltaTime, enum ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	UPROPERTY(Transient, DuplicateTransient)
	TObjectPtr<UTextureRenderTarget2D> AutoShadowProjectionData;

	void EnsureTextureTargetCreated();
	FIntPoint UnscaledViewSize = FIntPoint::ZeroValue;

	FDelegateHandle handle;

#if WITH_EDITOR
	void OnCameraTransformChanged(const FVector&, const FRotator&, ELevelViewportType, int32);
#endif
	void OnCameraTransformChanged();

	void ResizeRenderTargets(FIntPoint size);

private:
	/** This scene view extension is used to get ahold of views during the setup process. */
	TSharedPtr<FVrmSceneCaptureSceneViewExtension, ESPMode::ThreadSafe> SceneViewExtension;
	//TSharedPtr<class FVrmSceneViewExtension, ESPMode::ThreadSafe> SceneViewExtension;

};
