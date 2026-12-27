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

/** Rotates local +X along incoming light at this component's location (UE 5.6-5.9).
 * Attach to a bone and place the shadow projector behind it on local -X. */
UCLASS(BlueprintType, ClassGroup=VRM4U, meta=(BlueprintSpawnableComponent))
class VRM4URENDER_API UVrmLightDirectionComponent : public USceneComponent
{
	GENERATED_BODY()
public:
	UVrmLightDirectionComponent();

	/** Direct Lights can drive GPU MeshShadow in the same frame. It ignores occlusion and sky lighting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction")
	EVrmLightDirectionSource LightSource = EVrmLightDirectionSource::TLV;

	/** Multiplier on the directional part of the Sky Light. Zero uses only local TLV lighting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(ClampMin="0", EditCondition="LightSource == EVrmLightDirectionSource::TLV"))
	float SkyLightWeight = 1.f;

	/** Exponential response rate per second. Zero snaps to the latest available sample. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Light Direction", meta=(ClampMin="0"))
	float RotationSpeed = 10.f;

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
	double LastAzimuth = 0;
	bool bReceivedSample = false;
};
