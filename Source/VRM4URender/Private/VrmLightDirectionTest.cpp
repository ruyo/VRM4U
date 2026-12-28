// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
#include "VrmLightDirectionComponent.h"
#include "VrmMeshShadowCaptureComponent.h"
#include "AssetCompilingManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "ShaderCompiler.h"
#include "CanvasTypes.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/RectLightComponent.h"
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
		Sensor->LightSource = EVrmLightDirectionSource::TLV;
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
	auto Draw = [&](bool bMain = true, bool bCut = false)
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
		Options.bInCameraCut = bCut;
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
	const FQuat BeforeFade = A->GetComponentQuat();
	const FQuat FallbackAim = A->FallbackRotation.Quaternion();
	TestFalse(TEXT("Darkness does not snap"), BeforeFade.Equals(FallbackAim, .01));
	for (int32 I = 0; I < 48; ++I) Tick(A);
	TestTrue(TEXT("Darkness restores fallback"), A->GetComponentQuat().Equals(FallbackAim, .001));

	// Equal lights at right angles should give a diagonal. Opposed lights should cancel.
	Light->SetWorldLocation(FVector(200, 0, 0));
	Light->SetIntensity(100);
	auto* Second = MakeLight(FVector(0, -200, 0));
	const FVector Diagonal = FVector(-1, 1, 0).GetSafeNormal();
	TestTrue(TEXT("Equal lights bisect the angle"), DrawUntil([&] { return A->LightDirection.Equals(Diagonal, .02); }));
	Second->SetWorldLocation(FVector(-200, 0, 0));
	TestTrue(TEXT("Opposite lights cancel"), DrawUntil([&] { return !A->bHasLightDirection; }));
	TestTrue(TEXT("TLV cancellation holds the prior ray"), A->GetForwardVector().Equals(Diagonal, .05));

	// Keep this sensor unticked. Its CPU transform stays at +X while GPU-driven captures rotate.
	Second->SetIntensity(0);
	Light->SetCastShadows(false);
	auto* Asset = LoadObject<USkeletalMesh>(nullptr, TEXT("/VRM4U/Util/BaseCharacter/Mesh/SK_VRoidSimple.SK_VRoidSimple"));
	if (!TestNotNull(TEXT("MeshShadow test asset"), Asset)) return false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* MeshActor = World->SpawnActor<AActor>();
	auto* Mesh = NewObject<USkeletalMeshComponent>(MeshActor);
	MeshActor->SetRootComponent(Mesh);
	Mesh->SetSkinnedAssetAndUpdate(Asset);
	Mesh->SetCastShadow(false);
	Mesh->RegisterComponent();
	Mesh->SetWorldLocation(-Asset->GetBounds().Origin);
	auto* Sensor = NewObject<UVrmLightDirectionComponent>(MeshActor);
	TestFalse(TEXT("Attachment limits default to off"), Sensor->bLimitRelativeLightDirection);
	TestFalse(TEXT("Skip CPU Rotation defaults to off"), Sensor->bSkipCPURotation);
	TestTrue(TEXT("Direct Lights is the default"), Sensor->LightSource == EVrmLightDirectionSource::DirectLights);
	Sensor->LightSource = EVrmLightDirectionSource::TLV;
	Sensor->SetupAttachment(Mesh);
	Sensor->SetRelativeLocation(Asset->GetBounds().Origin);
	Sensor->RotationSpeed = 0;
	Sensor->SkyLightWeight = 0;
	Sensor->RegisterComponent();

	auto MakeShadow = [&](EVrmMeshShadowCaptureMaterialMode Mode)
	{
		auto* C = NewObject<UVrmMeshShadowCaptureComponent>(MeshActor);
		C->SetupAttachment(Sensor);
		C->SetRelativeLocation(FVector(-300, 0, 0));
		C->OrthoWidth = Asset->GetBounds().SphereRadius * 2;
		C->FarPlane = 600;
		C->Resolution = 256;
		C->MaterialMode = Mode;
		C->RegisterComponent();
		return C;
	};
	auto* Original = MakeShadow(EVrmMeshShadowCaptureMaterialMode::ParentMaterials);
	auto* BuiltIn = MakeShadow(EVrmMeshShadowCaptureMaterialMode::Dedicated);
	TestTrue(TEXT("GPU tracking is the default"), Original->bUseGPULightDirection);
	auto Capture = [&](bool bCut = false)
	{
		// All simulated frames run inside one automation tick.
		Original->CaptureShadow();
		BuiltIn->CaptureShadow();
		Draw(true, bCut);
	};
	auto Read = [](UTextureRenderTarget2D* Target)
	{
		TArray<FLinearColor> Pixels;
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		Target->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(Pixels, Flags);
		return Pixels;
	};
	auto Check = [&](UVrmMeshShadowCaptureComponent* C, FVector Expected)
	{
		const auto Rows = Read(C->ShadowProjectionData);
		if (!TestTrue(TEXT("Projection is populated"), Rows.Num() >= 10 && Rows[0].R == 1)) return 0;
		const FVector Ray(Rows[9].R, Rows[9].G, Rows[9].B);
		const FVector Origin(Rows[7].R + Rows[8].R, Rows[7].G + Rows[8].G, Rows[7].B + Rows[8].B);
		TestTrue(FString::Printf(TEXT("Shadow direction %s matches %s"), *Ray.ToString(), *Expected.ToString()), Ray.Equals(Expected, .025));
		TestTrue(TEXT("Projector rotates around its sensor"), Origin.Equals(Sensor->GetComponentLocation() - Ray * 300, .01));
		int32 Area = 0;
		for (const auto& Pixel : Read(C->ShadowDepth))
			if (Pixel.R > 0 && Pixel.R < 1) ++Area;
		TestTrue(TEXT("Nonempty shadow depth"), Area > 0);
		return Area;
	};

	for (int32 I = 0; I < 3; ++I)
	{
		Capture();
		if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	}
	const FVector X(-1, 0, 0), Y(0, -1, 0);
	const int32 MeshX = Check(Original, X);
	const int32 SimpleX = Check(BuiltIn, X);
	Sensor->RotationSpeed = A->RotationSpeed = .1f;
	Light->SetWorldLocation(FVector(0, 200, 0));
	Capture(true);
	Check(Original, X);
	Check(BuiltIn, X);
	Capture();
	TestTrue(TEXT("Mesh materials change on first post-cut sample"), Check(Original, Y) != MeshX);
	TestTrue(TEXT("Built-in changes on first post-cut sample"), Check(BuiltIn, Y) != SimpleX);
	TestTrue(TEXT("CPU cut resets interpolation too"), DrawUntil([&] { return A->GetForwardVector().Y < -.98; }));
	Original->bUseGPULightDirection = false;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Capture();
	Capture();
	Check(Original, FVector::ForwardVector);
	Check(BuiltIn, Y); // Slow interpolation resumes after the first sample.
	Original->bUseGPULightDirection = true;
	Sensor->RotationSpeed = 0;
	Sensor->MinElevation = 30;
	Capture();
	Capture();
	Check(Original, FVector(-FMath::Sqrt(.75), 0, -.5));
	TestTrue(TEXT("GPU projection leaves transform alone"), Sensor->GetForwardVector().Equals(FVector::ForwardVector));

	// Keep the scene hierarchy stationary while the GPU projector tracks the light.
	Sensor->bSkipCPURotation = true;
	const FQuat FixedRotation = Sensor->GetComponentQuat();
	const FVector FixedLocation = Original->GetComponentLocation();
	Sensor->LightSource = EVrmLightDirectionSource::DirectLights;
	Sensor->MinElevation = -90;
	auto Probe = [&](FVector Expected, bool bCut = false)
	{
		Capture(bCut);
		Check(Original, Expected);
		Check(BuiltIn, Expected);
	};
	auto CheckFade = [&](float Expected)
	{
		for (auto* C : { Original, BuiltIn })
		{
			const auto Rows = Read(C->ShadowProjectionData);
			if (TestTrue(TEXT("Turn fade metadata available"), Rows.Num() >= 10))
				TestEqual(TEXT("Turn fade matches requested strength"), Rows[8].A, Expected, .003f);
		}
	};
	Probe(X);
	CheckFade(0);
	Light->SetWorldLocation(FVector(0, 200, 0));
	Probe(Y);
	CheckFade(.75f);
	for (int32 I = 0; I < 6; ++I) Capture();
	CheckFade(.375f);
	for (int32 I = 0; I < 6; ++I)
	{
		Capture();
		Tick(Sensor);
	}
	CheckFade(0);
	TestTrue(TEXT("Readback still tracks the light"), Sensor->LightDirection.Equals(Y, .025));
	TestTrue(TEXT("Disabled rotation preserves the component"), Sensor->GetComponentQuat().Equals(FixedRotation, 1.e-6));
	TestTrue(TEXT("Disabled rotation preserves the child"), Original->GetComponentLocation().Equals(FixedLocation, .01));
	Check(Original, Y);
	Check(BuiltIn, Y);
	Sensor->bSkipCPURotation = false;
	Tick(Sensor);
	TestTrue(TEXT("Re-enabling rotation follows the current light"), Sensor->GetForwardVector().Equals(Y, .025));
	Sensor->TurnFadeStrength = .4f;
	Sensor->TurnFadeStart = 3600;
	Sensor->TurnFadeEnd = 7200;
	Sensor->TurnFadeRecovery = 0;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Probe(X);
	CheckFade(.2f); // 90 degrees over 1/60 s is midway between the two speeds.
	Capture();
	CheckFade(0);
	Sensor->TurnFadeStrength = 0;
	Sensor->SetWorldLocation(FVector(0, 50, 0));
	Capture();
	CheckFade(0);
	Sensor->TurnFadeStrength = .75f;
	Sensor->TurnFadeStart = 180;
	Sensor->TurnFadeEnd = 720;
	Sensor->TurnFadeRecovery = .2f;
	Probe(FVector(-200, 50, 0).GetSafeNormal());
	Sensor->SetWorldLocation(FVector::ZeroVector);
	Light->SetWorldLocation(FVector(0, 200, 0));
	Original->CaptureShadow();
	BuiltIn->CaptureShadow();
	Draw(false);
	Draw();
	Check(Original, Y);
	Check(BuiltIn, Y);

	Sensor->RotationSpeed = .1f;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Probe(X, true);
	CheckFade(0);
	Light->SetWorldLocation(FVector(0, 200, 0));
	Probe(X); // Smoothing resumes.
	Sensor->RotationSpeed = 0;
	Probe(Y);
	A->LightSource = EVrmLightDirectionSource::DirectLights;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Probe(X);
	TestTrue(TEXT("Direct readback reaches the component"), DrawUntil([&] { return A->LightDirection.X < -.98; }));
	Second->SetWorldLocation(FVector(0, 200, 0));
	Second->SetIntensity(100);
	Probe((X + Y).GetSafeNormal());
	Second->SetIntensity(300);
	Probe((X + Y * 3).GetSafeNormal());
	Second->SetLightingChannels(false, true, false);
	Probe(X);
	Mesh->SetLightingChannels(false, true, false);
	Probe(Y);
	Mesh->SetLightingChannels(true, false, false);
	Second->UnregisterComponent();
	Probe(X);

	auto MakeAreaLight = [](ULocalLightComponent* Source)
	{
		Source->SetMobility(EComponentMobility::Movable);
		Source->SetIntensityUnits(ELightUnits::Candelas);
		Source->SetIntensity(100);
		Source->SetAttenuationRadius(1000);
		Source->SetCastShadows(false);
		Source->SetWorldLocationAndRotation(FVector(0, 200, 0), FRotator(0, -90, 0));
		Source->RegisterComponent();
	};
	auto* Spot = NewObject<USpotLightComponent>(World->SpawnActor<AActor>());
	MakeAreaLight(Spot);
	Probe((X + Y).GetSafeNormal());
	Spot->SetWorldRotation(FRotator(0, 90, 0));
	Probe(X);
	auto* Rect = NewObject<URectLightComponent>(World->SpawnActor<AActor>());
	MakeAreaLight(Rect);
	Spot->SetWorldLocationAndRotation(FVector(0, 0, 200), FRotator(-90, 0, 0));
	Probe(FVector(-1, -1, -1).GetSafeNormal());
	Spot->UnregisterComponent();
	Rect->SetWorldRotation(FRotator(0, 90, 0));
	Probe(X);
	Rect->UnregisterComponent();

	// At 200 cm the 100 cd point contributes about 24.92. A lateral sweep
	// through an opposing directional light used to flip the shadow by ~180 degrees.
	auto* Sun = NewObject<UDirectionalLightComponent>(World->SpawnActor<AActor>());
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetIntensity(24.92f);
	Sun->SetCastShadows(false);
	Sun->SetWorldRotation(FRotator::ZeroRotator);
	Sun->RegisterComponent();
	Sensor->TurnFadeStrength = 0;
	for (int32 Lateral : { -10, -1, 0, 1, 10 })
	{
		Light->SetWorldLocation(FVector(200, Lateral, 0));
		Probe(X);
		CheckFade(.8f);
	}
	// At ~6.3% a held sensor must wait for release. A tracking sensor stays free.
	Sensor->SlowdownThreshold = Sensor->HoldThreshold;
	Light->SetWorldLocation(FVector(200, 25, 0));
	Probe(X);
	Light->SetWorldLocation(FVector(200, 40, 0));
	Probe(FVector(.2913, -.9566, 0));
	Light->SetWorldLocation(FVector(200, -25, 0));
	Probe(FVector(.1859, .9826, 0));
	Light->SetWorldLocation(FVector(200, 0, 0));
	Probe(FVector(.1859, .9826, 0));
	Sensor->HoldReleaseThreshold = .2f;
	Light->SetWorldLocation(FVector(200, 40, 0));
	Probe(FVector(.1859, .9826, 0));
	Sensor->HoldReleaseThreshold = Sensor->HoldThreshold;
	Light->SetWorldLocation(FVector(200, 25, 0));
	Probe(FVector(.1859, -.9826, 0));

	// Exercise the fade curve at its midpoint, then verify multiplicative composition.
	Light->SetWorldLocation(FVector(200, 59.45, 0));
	Capture();
	CheckFade(.4f);
	Sensor->TurnFadeStrength = .75f;
	Light->SetWorldLocation(FVector(200, -59.45, 0));
	Capture();
	CheckFade(.85f); // 60% remaining after cancellation times 25% remaining after the turn.
	Sensor->TurnFadeStrength = 0;
	Sensor->CancellationFadeEnd = .16f;
	Sensor->CancellationFadeStart = .4f;
	Sensor->CancellationFadeStrength = .6f;
	Capture();
	CheckFade(.6f);
	Sensor->CancellationFadeStrength = 0;
	Capture();
	CheckFade(0);
	Sensor->CancellationFadeEnd = .05f;
	Sensor->CancellationFadeStart = .25f;
	Sensor->CancellationFadeStrength = .8f;
	Sensor->HoldReleaseThreshold = .08f;
	Sensor->SlowdownThreshold = .3f;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Sun->SetIntensity(0);
	Probe(X);
	CheckFade(0);
	Sun->SetIntensity(24.92f);
	Probe(X);
	CheckFade(.8f);
	auto ProjectedRay = [&]()
	{
		const auto Rows = Read(Original->ShadowProjectionData);
		return Rows.Num() >= 10 ? FVector(Rows[9].R, Rows[9].G, Rows[9].B) : FVector::ZeroVector;
	};
	Light->SetWorldLocation(FVector(200, 50, 0));
	Capture();
	const FVector Weak = ProjectedRay();
	TestTrue(TEXT("Weak resultant starts turning gradually even at speed zero"), Weak.X < -.9 && Weak.Y < -.005);
	Sensor->HoldThreshold = .2f;
	Light->SetWorldLocation(FVector(200, -50, 0));
	Probe(Weak);
	Sensor->HoldThreshold = Sensor->SlowdownThreshold = 0;
	Capture();
	TestTrue(TEXT("Equal zero thresholds remove slowdown"), ProjectedRay().Y > .8);
	Sensor->bStabilizeLightDirection = false;
	Light->SetWorldLocation(FVector(200, 1, 0));
	Capture();
	TestTrue(TEXT("Disabled stabilization tracks an almost cancelled ray"), ProjectedRay().Y < -.98);
	Sensor->bStabilizeLightDirection = true;
	Sensor->HoldThreshold = .05f;
	Sensor->SlowdownThreshold = .3f;
	Light->SetWorldLocation(FVector(200, 50, 0));
	Sun->UnregisterComponent();
	Probe(FVector(-200, -50, 0).GetSafeNormal());

	CheckFade(0);
	Sensor->TurnFadeStrength = .75f;
	// A local offset exposes any roll flip as the point moves across the zenith.
	Sensor->RotationOffset = FRotator(0, 20, 0);
	Light->SetWorldLocation(FVector(5, 0, 200));
	Capture();
	const FVector BeforePole = ProjectedRay();
	Light->SetWorldLocation(FVector(-5, 0, 200));
	Capture();
	TestTrue(TEXT("Zenith crossing preserves the offset basis"), FVector::DotProduct(BeforePole, ProjectedRay()) > .995);
	Sensor->RotationOffset = FRotator::ZeroRotator;
	Light->SetWorldLocation(FVector(200, 0, 0));
	Probe(X);
	Light->SetIntensity(0);
	Capture();
	const FVector Fading = ProjectedRay();
	TestTrue(TEXT("Darkness starts a gradual transition"), Fading.X < -.7 && Fading.X > -.9999);
	for (int32 I = 0; I < 30; ++I) Capture();
	Probe(Sensor->FallbackRotation.Vector());
	Sensor->FallbackSpeed = 0;
	Light->SetIntensity(100);
	Probe(X);
	Light->SetIntensity(0);
	Probe(Sensor->FallbackRotation.Vector());
	Sensor->FallbackSpeed = 12;
	Sensor->LightSource = A->LightSource = EVrmLightDirectionSource::TLV;

	// A moving pivot and the lagging CPU rotation must not move the GPU rig twice.
	Light->SetIntensity(0);
	Sensor->RotationOffset = FRotator(0, 15, 0);
	Sensor->FallbackRotation = FRotator(-25, 30, 5);
	Sensor->SetWorldRotation(FRotator(-15, 120, 0));
	Original->SetRelativeLocationAndRotation(FVector(-300, 8, 2), FRotator(5, 0, 0));
	Capture();
	Sensor->SetWorldLocation(FVector(10, -12, 4));
	Capture();
	const auto Rows = Read(Original->ShadowProjectionData);
	if (!TestTrue(TEXT("Fallback projection"), Rows.Num() >= 10 && Rows[0].R == 1)) return false;
	const FQuat Fallback = Sensor->FallbackRotation.Quaternion() * Sensor->RotationOffset.Quaternion();
	const FVector ExpectedOrigin = Sensor->GetComponentLocation() + Fallback.RotateVector(Original->GetRelativeLocation());
	const FVector ExpectedRay = (Fallback * Original->GetRelativeRotation().Quaternion()).GetForwardVector();
	TestTrue(TEXT("Current pivot and child offset"), ExpectedOrigin.Equals(
		FVector(Rows[7].R + Rows[8].R, Rows[7].G + Rows[8].G, Rows[7].B + Rows[8].B), .01));
	TestTrue(TEXT("Fallback and child rotation"), ExpectedRay.Equals(FVector(Rows[9].R, Rows[9].G, Rows[9].B), .001));
	// CPU tracking consumes the same cancellation result via the asynchronous readback.
	Original->bUseGPULightDirection = false;
	Sensor->LightSource = EVrmLightDirectionSource::DirectLights;
	Sensor->TurnFadeStrength = 0;
	Sensor->SetWorldLocation(FVector::ZeroVector);
	Sun->RegisterComponent();
	Light->SetIntensity(100);
	bool bCpuFaded = false;
	for (int32 I = 0; I < 16 && !bCpuFaded; ++I)
	{
		Capture();
		Tick(Sensor);
		const auto CpuRows = Read(Original->ShadowProjectionData);
		bCpuFaded = CpuRows.Num() >= 10 && FMath::IsNearlyEqual(CpuRows[8].A, .8f, .003f);
	}
	TestTrue(TEXT("CPU-tracked capture receives cancellation fade"), bCpuFaded);

	// Cancel the actual bone basis and add 30 degrees in world yaw. Absolute sensor rotation must not feed back.
	Sun->UnregisterComponent();
	const FName Bone = Mesh->GetBoneName(Mesh->GetNumBones() / 2);
	if (!TestTrue(TEXT("Attach sensor to bone"), !Bone.IsNone() &&
		Sensor->AttachToComponent(Mesh, FAttachmentTransformRules::KeepWorldTransform, Bone))) return false;
	Sensor->SetWorldLocation(FVector::ZeroVector);
	Sensor->RotationOffset = FRotator::ZeroRotator;
	Original->SetRelativeLocationAndRotation(FVector(-300, 0, 0), FRotator::ZeroRotator);
	Original->bUseGPULightDirection = true;
	Sensor->bSkipCPURotation = true;
	TestTrue(TEXT("Default range mode hides reversals"), Sensor->OutOfRangeMode == EVrmLightOutOfRangeMode::ClampAndFade);
	Sensor->OutOfRangeMode = EVrmLightOutOfRangeMode::Clamp;
	Sensor->TurnFadeRecovery = 0;
	Sensor->bLimitRelativeLightDirection = true;
	Sensor->MinYaw = -35;
	Sensor->MaxYaw = 45;
	Sensor->MinPitch = -20;
	Sensor->MaxPitch = 25;
	Sensor->ReferenceRotationOffset = (Mesh->GetSocketQuaternion(Bone).Inverse() * FRotator(0, 30, 0).Quaternion()).Rotator();
	auto SetRay = [&](double Pitch, double Yaw)
	{
		Light->SetWorldLocation(Sensor->GetComponentLocation() - 200 * FRotator(Pitch, Yaw, 0).Vector());
	};
	SetRay(0, 90);
	const FVector LimitedYaw = FRotator(0, 75, 0).Vector();
	Probe(LimitedYaw, true);
	CheckFade(0);
	Sensor->OutOfRangeMode = EVrmLightOutOfRangeMode::ClampAndFade;
	Probe(LimitedYaw);
	CheckFade(.5f);
	Sensor->bSkipCPURotation = false;
	for (int32 I = 0; I < 12; ++I)
	{
		Capture();
		Tick(Sensor);
		if (Sensor->LightDirection.Y > .999) break;
	}
	TestTrue(TEXT("Raw ray remains available"), Sensor->LightDirection.Y > .999);
	TestTrue(TEXT("CPU uses bone-space yaw"), Sensor->GetForwardVector().Equals(LimitedYaw, .002));
	Original->bUseGPULightDirection = false;
	Probe(LimitedYaw);
	CheckFade(.5f);
	Original->bUseGPULightDirection = true;
	SetRay(40, 30);
	Probe(FRotator(25, 30, 0).Vector());
	CheckFade(.5f);
	SetRay(-55, 30);
	Probe(FRotator(-20, 30, 0).Vector());
	CheckFade(1);
	SetRay(0, -15);
	Probe(FRotator(0, -5, 0).Vector());
	Sensor->OutOfRangeFadeAngle = 20;
	Capture();
	CheckFade(.5f);
	SetRay(0, 30);
	Probe(FRotator(0, 30, 0).Vector());
	CheckFade(0);

	// Even at low speed the moving reference must bound the interpolated result.
	Sensor->RotationSpeed = .1f;
	Mesh->SetWorldRotation(FRotator(0, 60, 0));
	Sensor->SetWorldLocation(FVector::ZeroVector);
	Probe(FRotator(0, 55, 0).Vector());
	CheckFade(1);
	// The short arc from +120 to -120 goes through the excluded rear sector.
	Sensor->MinYaw = -120;
	Sensor->MaxYaw = 120;
	Sensor->OutOfRangeMode = EVrmLightOutOfRangeMode::Clamp;
	Sensor->RotationSpeed = 10;
	SetRay(0, -150);
	Probe(FRotator(0, -150, 0).Vector(), true);
	SetRay(0, -30);
	for (int32 I = 0; I < 6; ++I) Capture();
	const FVector Crossing = ProjectedRay();
	TestTrue(FString::Printf(TEXT("Yaw interpolation travels through the allowed sector %s"), *Crossing.ToString()), Crossing.Y > .5);

	// The bone reference now faces world +Y. Cross the rear seam, then jump straight across it.
	Sensor->OutOfRangeMode = EVrmLightOutOfRangeMode::ClampAndFade;
	Sensor->OutOfRangeFadeAngle = 30;
	Sensor->TurnFadeRecovery = .2f;
	Sensor->RotationSpeed = 0;
	Sensor->MinYaw = -90;
	Sensor->MaxYaw = 90;
	SetRay(0, 180);
	Probe(X, true);
	CheckFade(0);
	SetRay(0, -165);
	Probe(X);
	CheckFade(.5f);
	SetRay(0, -91);
	Probe(X);
	CheckFade(1);
	SetRay(0, -89);
	Probe(FVector::ForwardVector);
	CheckFade(1);
	SetRay(0, 0);
	for (int32 I = 0; I < 6; ++I) Capture();
	CheckFade(.5f);
	for (int32 I = 0; I < 6; ++I) Capture();
	CheckFade(0);
	SetRay(0, 180);
	Probe(X);
	CheckFade(1);
	SetRay(0, 0);
	Probe(FVector::ForwardVector, true);
	CheckFade(0);

	// A 30-degree fade must finish before the seam even with only 10 degrees of headroom.
	Sensor->MinYaw = -170;
	Sensor->MaxYaw = 170;
	SetRay(0, -91);
	Probe(FRotator(0, -100, 0).Vector(), true);
	CheckFade(1);
	SetRay(0, -89);
	Probe(FRotator(0, -80, 0).Vector());
	CheckFade(1);

	// TLV uses the same relative limits on the next draw, including when the bounds collapse to one ray.
	Sensor->LightSource = EVrmLightDirectionSource::TLV;
	Sensor->MinYaw = Sensor->MaxYaw = 10;
	Sensor->MinPitch = Sensor->MaxPitch = -10;
	Capture(true);
	Probe(FRotator(-10, 100, 0).Vector());
	Sensor->LightSource = EVrmLightDirectionSource::DirectLights;
	SetRay(0, 30);
	Sensor->bLimitRelativeLightDirection = false;
	Probe(FRotator(0, 30, 0).Vector(), true);
	CheckFade(0);
	return true;
}
#endif
