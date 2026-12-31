// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "GameFramework/Actor.h"
#include "VrmFurPreviewActor.generated.h"

/** Optional side-by-side preview. Production characters only need the Fur component. */
UCLASS()
class VRM4URENDER_API AVrmFurPreviewActor : public AActor
{
	GENERATED_BODY()
public:
	AVrmFurPreviewActor();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Preview")
	TObjectPtr<class USkeletalMeshComponent> Model;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Preview")
	TObjectPtr<class UVrmFurComponent> Fur;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Preview")
	float Travel = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Preview")
	float Frequency = 0.55f;

	virtual void BeginPlay() override;
	virtual void Tick(float Seconds) override;
private:
	FVector Origin;
	float Elapsed = 0;
};
