// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#include "VrmFurPreviewActor.h"
#include "VrmFurComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkinnedAssetCommon.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"

AVrmFurPreviewActor::AVrmFurPreviewActor()
{
	PrimaryActorTick.bCanEverTick = true;
	Model = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Model"));
	SetRootComponent(Model);
	Model->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Model->SkinCacheUsage.Add(ESkinCacheUsage::Enabled);
	Fur = CreateDefaultSubobject<UVrmFurComponent>(TEXT("Fur"));
	Fur->SetupAttachment(Model);
	Fur->bMatchPreviewSurface = true;
}

void AVrmFurPreviewActor::BeginPlay()
{
	Super::BeginPlay();
	Origin = GetActorLocation();
#if WITH_DEV_AUTOMATION_TESTS
	if (FParse::Param(FCommandLine::Get(), TEXT("VrmFurStillAir")))
	{
		Fur->Gravity = 0;
		Fur->bUseSceneWind = false;
		Fur->WindStrength = 0;
		Fur->RefreshRedraw();
	}
#endif
}

void AVrmFurPreviewActor::Tick(float Seconds)
{
	Super::Tick(Seconds);
	Elapsed += Seconds;
	if (Travel > 0)
	{
		// Move left and right, then pause to show spring settling.
		float Phase = FMath::Fmod(Elapsed * Frequency, 1.5f);
		const float Offset = Travel * FMath::Sin(2 * PI * FMath::Min(Phase, 1.f));
		SetActorLocation(Origin + FVector(Offset, 0, 0));
	}
	// The labeled preset rows should keep their individual lengths.
	if (!GetWorld()->GetMapName().EndsWith(TEXT("L_FurComparison"))) return;
	if (auto* PC = GetWorld()->GetFirstPlayerController())
	{
		if (PC->WasInputKeyJustPressed(FKey(TEXT("One")))) Fur->ApplyFurPreset(EVrmFurPreset::Short);
		if (PC->WasInputKeyJustPressed(FKey(TEXT("Two")))) Fur->ApplyFurPreset(EVrmFurPreset::Plush);
		if (PC->WasInputKeyJustPressed(FKey(TEXT("Three")))) Fur->ApplyFurPreset(EVrmFurPreset::Long);
	}
}
