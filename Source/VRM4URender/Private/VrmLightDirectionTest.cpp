// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
#include "VrmLightDirectionComponent.h"
#include "CanvasTypes.h"
#include "Components/PointLightComponent.h"
#include "Engine/Engine.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineModule.h"
#include "GameTime.h"
#include "LegacyScreenPercentageDriver.h"
#include "SceneViewExtension.h"
#include "Tests/AutomationEditorCommon.h"
#include "TextureResource.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmLightDirectionTest, "VRM4U.Render.LightDirection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmLightDirectionTest::RunTest(const FString&)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	if (!World || GUsingNullRHI) { AddError(TEXT("Requires an editor world and a rendering RHI")); return false; }

	auto* Actor = World->SpawnActor<AActor>();
	auto* Root = NewObject<USceneComponent>(Actor);
	Actor->SetRootComponent(Root);
	Root->RegisterComponent();
	auto MakeSensor = [&](FVector Position)
	{
		auto* Sensor = NewObject<UVrmLightDirectionComponent>(Actor);
		Sensor->SetupAttachment(Root);
		Sensor->SkyLightWeight = 0;
		Sensor->RotationSpeed = 0;
		TestEqual(TEXT("Default elevation is unrestricted"), Sensor->MinElevation, -90.f);
		Sensor->RegisterComponent();
		Sensor->SetWorldLocation(Position);
		return Sensor;
	};
	auto* A = MakeSensor(FVector::ZeroVector);
	auto* B = MakeSensor(FVector(400, 0, 0));
	auto* Child = NewObject<USceneComponent>(Actor);
	Child->SetupAttachment(A);
	Child->SetRelativeLocation(FVector(-30, 0, 0));
	Child->RegisterComponent();
	A->FallbackRotation = FRotator(-30, 45, 0);
	auto MakeLight = [World](FVector Position)
	{
		auto* Point = NewObject<UPointLightComponent>(World->SpawnActor<AActor>());
		Point->SetMobility(EComponentMobility::Movable);
		Point->SetIntensityUnits(ELightUnits::Candelas);
		Point->SetIntensity(100);
		Point->SetAttenuationRadius(1000);
		Point->SetWorldLocation(Position);
		Point->RegisterComponent();
		return Point;
	};
	auto* Light = MakeLight(FVector(200, 0, 0));

	// Use a real primary view. Auxiliary captures must not drive an attached component.
	auto* RT = NewObject<UTextureRenderTarget2D>();
	RT->InitCustomFormat(256, 256, PF_FloatRGBA, true);
	RT->UpdateResourceImmediate(true);
	FSceneViewStateReference State;
	State.Allocate(World->GetFeatureLevel());
	const FVector Camera(-320, -180, 90);
	int32 Frame = 60;
	auto Tick = [](UVrmLightDirectionComponent* Sensor)
	{
		Sensor->TickComponent(1.f / 60.f, LEVELTICK_All, &Sensor->PrimaryComponentTick);
	};
	auto Draw = [&](bool bMain = true)
	{
		World->SendAllEndOfFrameUpdates();
		auto* Target = RT->GameThread_GetRenderTargetResource();
		FCanvas Canvas(Target, nullptr, World, World->GetFeatureLevel());
		FEngineShowFlags Flags(ESFIM_Game);
		FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(Target, World->Scene, Flags)
			.SetTime(FGameTime::CreateUndilated(++Frame / 60.0, 1.f / 60.f)).SetRealtimeUpdate(true));
		Family.bIsMainViewFamily = bMain;
		Family.ViewExtensions = GEngine->ViewExtensions->GatherActiveExtensions(FSceneViewExtensionContext(World->Scene));
		Family.SetScreenPercentageInterface(new FLegacyScreenPercentageDriver(Family, 1.f));
		FSceneViewInitOptions Options;
		Options.ViewFamily = &Family;
		Options.SetViewRectangle(FIntRect(0, 0, 256, 256));
		Options.SceneViewStateInterface = State.GetReference();
		Options.ViewOrigin = Camera;
		Options.ViewRotationMatrix = FInverseRotationMatrix((-Camera).Rotation()) *
			FMatrix(FPlane(0,0,1,0), FPlane(1,0,0,0), FPlane(0,1,0,0), FPlane(0,0,0,1));
		Options.ProjectionMatrix = FReversedZPerspectiveMatrix(PI / 4.0, PI / 4.0, 1.0, 1.0, 10.0, 10.0);
		Options.FOV = Options.DesiredFOV = 90;
		auto* View = new FSceneView(Options);
		Family.Views.Add(View);
		View->StartFinalPostprocessSettings(Camera);
		View->EndFinalPostprocessSettings(Options);
		GetRendererModule().BeginRenderingViewFamily(&Canvas, &Family);
		FlushRenderingCommands();
		Tick(A);
		if (B->IsRegistered()) Tick(B);
	};
	auto DrawUntil = [&](auto Condition)
	{
		for (int32 Attempt = 0; Attempt < 16 && !Condition(); ++Attempt) Draw();
		AddInfo(FString::Printf(TEXT("Frame %d: A=%s (%.4f) B=%s (%.4f)"), Frame, *A->LightDirection.ToString(),
			A->LightStrength, *B->LightDirection.ToString(), B->LightStrength));
		return Condition();
	};

	Tick(A);
	TestTrue(TEXT("Fallback before the first sample"), A->GetComponentQuat().Equals(A->FallbackRotation.Quaternion(), .001));
	TestTrue(TEXT("Opposite ray directions in one batch"), DrawUntil([&] { return A->LightDirection.X < -.98 && B->LightDirection.X > .98; }));
	TestTrue(TEXT("The child is upstream"), Child->GetComponentLocation().Equals(FVector(30, 0, 0), 1.0));
	A->MinElevation = 30;
	Tick(A);
	TestTrue(TEXT("Elevation clamps rotation only"), FMath::IsNearlyEqual(A->GetForwardVector().Z, -.5, .01) && FMath::Abs(A->LightDirection.Z) < .01);
	A->MinElevation = -90;
	Light->SetWorldLocation(FVector(0, 200, 0));
	Draw(false);
	TestTrue(TEXT("Auxiliary view ignored"), A->LightDirection.X < -.98);
	B->UnregisterComponent();
	TestTrue(TEXT("Light motion with an in-flight removal"), DrawUntil([&] { return A->LightDirection.Y < -.98; }));
	TestTrue(TEXT("Unregistered sensor has no signal"), !B->bHasLightDirection && B->LightStrength == 0);
	A->RotationOffset = FRotator(0, 90, 0);
	Tick(A);
	TestTrue(TEXT("Local correction"), A->GetForwardVector().X > .98);
	A->RotationOffset = FRotator::ZeroRotator;
	Light->SetIntensity(0);
	TestTrue(TEXT("Darkness clears the sample"), DrawUntil([&] { return !A->bHasLightDirection; }));
	TestTrue(TEXT("Darkness restores fallback"), A->GetComponentQuat().Equals(A->FallbackRotation.Quaternion(), .001));

	// Equal lights at right angles should give a diagonal. Opposed lights should cancel.
	Light->SetWorldLocation(FVector(200, 0, 0));
	Light->SetIntensity(100);
	auto* Second = MakeLight(FVector(0, -200, 0));
	const FVector Diagonal = FVector(-1, 1, 0).GetSafeNormal();
	TestTrue(TEXT("Equal lights bisect the angle"), DrawUntil([&] { return A->LightDirection.Equals(Diagonal, .02); }));
	Second->SetWorldLocation(FVector(-200, 0, 0));
	TestTrue(TEXT("Opposite lights cancel"), DrawUntil([&] { return !A->bHasLightDirection; }));
	return true;
}
#endif
