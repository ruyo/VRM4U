// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "VrmLightDirectionComponent.generated.h"

class FVrmLightDirectionExtension;
struct FVrmLightDirectionSample;

UENUM(BlueprintType)
enum class EVrmLightDirectionSource : uint8
{
	/** Sample the existing translucency lighting volume after lighting. */
	TLV UMETA(DisplayName="TLV"),
	/** Estimate unoccluded incident light from this frame's GPUScene before MeshShadow draws. */
	DirectLights UMETA(DisplayName="Direct Lights")
};

UENUM(BlueprintType)
enum class EVrmLightOutOfRangeMode : uint8
{
	/** Keep the shadow at the nearest allowed direction. */
	Clamp UMETA(DisplayName="Clamp"),
	/** Fade outside the limits and hide direction reversals. Turn Fade Recovery controls the return. */
	ClampAndFade UMETA(DisplayName="Clamp and Fade")
};

/** Optionally rotates local +X along incoming light at this component's location (UE 5.6-5.9).
 * Attach to a bone and place the shadow projector behind it on local -X. */
UCLASS(BlueprintType, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmLightDirectionComponent : public USceneComponent
{
	GENERATED_BODY()
public:
	UVrmLightDirectionComponent();

	/** Direct Lights can drive GPU MeshShadow in the same frame. It ignores occlusion and sky lighting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction")
	EVrmLightDirectionSource LightSource = EVrmLightDirectionSource::DirectLights;

	/** Skip applying the light rotation to this component on the CPU.
	 * MeshShadow still rotates on the GPU when Use GPU Light Direction is enabled. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(DisplayName="Skip CPU Rotation"))
	bool bSkipCPURotation = false;

	/** Multiplier on the directional part of the Sky Light. Zero uses only local TLV lighting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(ClampMin="0", EditCondition="LightSource == EVrmLightDirectionSource::TLV"))
	float SkyLightWeight = 1.f;

	/** Exponential response rate per second. Zero snaps to clear signals. Cancellation and darkness still use stabilization. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(ClampMin="0"))
	float RotationSpeed = 10.f;

	/** Limit the light ray (+X) relative to the attached bone or socket, before Rotation Offset. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits")
	bool bLimitRelativeLightDirection = false;

	/** Local correction for the bone's axes. Without a parent, the reference is world space. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(EditCondition="bLimitRelativeLightDirection"))
	FRotator ReferenceRotationOffset = FRotator::ZeroRotator;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(ClampMin="-180", ClampMax="180", Units="deg", EditCondition="bLimitRelativeLightDirection"))
	float MinYaw = -90.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(ClampMin="-180", ClampMax="180", Units="deg", EditCondition="bLimitRelativeLightDirection"))
	float MaxYaw = 90.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(ClampMin="-90", ClampMax="90", Units="deg", EditCondition="bLimitRelativeLightDirection"))
	float MinPitch = -90.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(ClampMin="-90", ClampMax="90", Units="deg", EditCondition="bLimitRelativeLightDirection"))
	float MaxPitch = 90.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(EditCondition="bLimitRelativeLightDirection"))
	EVrmLightOutOfRangeMode OutOfRangeMode = EVrmLightOutOfRangeMode::ClampAndFade;

	/** Angle beyond the limits for a full fade. The shadow always disappears before the rear yaw boundary switches sides. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Relative Limits", meta=(ClampMin="0.1", ClampMax="180", Units="deg", EditCondition="bLimitRelativeLightDirection && OutOfRangeMode == EVrmLightOutOfRangeMode::ClampAndFade"))
	float OutOfRangeFadeAngle = 30.f;

	/** Hold the last reliable orientation when lights cancel, and slow down near cancellation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Stabilization")
	bool bStabilizeLightDirection = true;

	/** Hold when the resultant length divided by total light strength is at or below this ratio. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Stabilization", meta=(ClampMin="0", ClampMax="1", EditCondition="bStabilizeLightDirection"))
	float HoldThreshold = 0.05f;

	/** After a hold, wait until the ratio exceeds this value. Set at or below Hold Threshold to disable hysteresis. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Stabilization", meta=(ClampMin="0", ClampMax="1", EditCondition="bStabilizeLightDirection"))
	float HoldReleaseThreshold = 0.08f;

	/** Resume full tracking at this ratio. Set equal to Hold Threshold to skip gradual slowdown. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Stabilization", meta=(ClampMin="0", ClampMax="1", EditCondition="bStabilizeLightDirection"))
	float SlowdownThreshold = 0.30f;

	/** Response rate per second when light disappears. Zero snaps to Fallback Rotation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|Stabilization", meta=(ClampMin="0"))
	float FallbackSpeed = 12.f;

	/** Fraction of MeshShadow removed when opposing lights cancel. Zero disables this fade. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Cancellation Fade", meta=(ClampMin="0", ClampMax="1"))
	float CancellationFadeStrength = 0.8f;

	/** Start fading as the resultant-to-total light ratio falls below this value. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Cancellation Fade", meta=(ClampMin="0", ClampMax="1", EditCondition="CancellationFadeStrength > 0"))
	float CancellationFadeStart = 0.25f;

	/** Maximum fade at or below this ratio. At or above Start, the transition becomes a hard cutoff. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Cancellation Fade", meta=(ClampMin="0", ClampMax="1", EditCondition="CancellationFadeStrength > 0"))
	float CancellationFadeEnd = 0.05f;

	/** Maximum fraction removed from the MeshShadow intensity during rapid turns. Zero disables fading. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Turn Fade", meta=(ClampMin="0", ClampMax="1"))
	float TurnFadeStrength = 0.75f;

	/** Start fading above this angular speed in degrees per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Turn Fade", meta=(ClampMin="0", EditCondition="TurnFadeStrength > 0"))
	float TurnFadeStart = 180.f;

	/** Reach maximum fade at this angular speed in degrees per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Turn Fade", meta=(ClampMin="0", EditCondition="TurnFadeStrength > 0"))
	float TurnFadeEnd = 720.f;

	/** Seconds to restore full shadow intensity after a maximum fade. Zero restores immediately. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction|MeshShadow Turn Fade", meta=(ClampMin="0", Units="s", EditCondition="TurnFadeStrength > 0 || (bLimitRelativeLightDirection && OutOfRangeMode == EVrmLightOutOfRangeMode::ClampAndFade)"))
	float TurnFadeRecovery = 0.2f;

	/** Minimum light-source elevation above the horizon. Use -90 to allow light from below. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(ClampMin="-90", ClampMax="90", Units="deg"))
	float MinElevation = -90.f;

	/** Local correction applied after choosing the light or fallback orientation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction")
	FRotator RotationOffset = FRotator::ZeroRotator;

	/** World-space ray orientation when there is no usable directional signal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction")
	FRotator FallbackRotation = FRotator(-45, 0, 0);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction")
	bool bDrawDebug = false;

	/** Measured world-space direction of light travel before corrections. Zero when unavailable. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, DuplicateTransient, Category="Light Direction")
	FVector LightDirection = FVector::ZeroVector;

	/** Magnitude of the directional signal. Relative units, not illuminance. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, DuplicateTransient, Category="Light Direction")
	float LightStrength = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, DuplicateTransient, Category="Light Direction")
	bool bHasLightDirection = false;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void OnRegister() override;
	virtual void OnUnregister() override;

private:
	friend class FVrmLightDirectionExtension;
	friend class FVrmMeshShadowCaptureExtension;
	TSharedPtr<FVrmLightDirectionExtension, ESPMode::ThreadSafe> Extension;
	TSharedPtr<FVrmLightDirectionSample, ESPMode::ThreadSafe> Sample;
	// Keep local correction out of the transported orientation.
	FQuat TrackedAim = FQuat::Identity;
	bool bReceivedSample = false;
	float TurnFade = 0.f;
	float CancellationFade = 0.f;
	float OutOfRangeFade = 0.f;
};
