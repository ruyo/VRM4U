#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmSceneCaptureComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SpotLight.h"
#include "Engine/PointLight.h"
#include "Engine/RectLight.h"
#include "AssetCompilingManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Tests/AutomationEditorCommon.h"
#include "TextureResource.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmShadowAtlasTest, "VRM4U.Render.ShadowAtlas",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmShadowAtlasTest::RunTest(const FString&)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!World || !Mesh || GUsingNullRHI) { AddError(TEXT("Requires an editor world and a rendering RHI")); return false; }
	IConsoleVariable* ShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
	const int32 SavedQuality = ShadowQuality->GetInt();
	ON_SCOPE_EXIT { ShadowQuality->SetWithCurrentPriority(SavedQuality); };
	ShadowQuality->SetWithCurrentPriority(5);
	AStaticMeshActor* Cube = World->SpawnActor<AStaticMeshActor>(FVector(400,0,0), FRotator::ZeroRotator);
	Cube->GetStaticMeshComponent()->SetStaticMesh(Mesh);
	auto* Floor = World->SpawnActor<AStaticMeshActor>(FVector(400,0,-75), FRotator::ZeroRotator);
	Floor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
	Floor->SetActorScale3D(FVector(6,6,0.25));
	FAssetCompilingManager::Get().FinishAllCompilation();
	ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-60,25,0));
	auto* SunComponent = CastChecked<UDirectionalLightComponent>(Sun->GetLightComponent());
	SunComponent->SetMobility(EComponentMobility::Movable);
	SunComponent->SetDynamicShadowDistanceMovableLight(2000);
	SunComponent->ComponentTags.Add(TEXT("AtlasSun"));
	auto* Spot = World->SpawnActor<ASpotLight>(FVector(0,0,150), FRotator::ZeroRotator);
	Spot->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	Spot->SetActorLocationAndRotation(Spot->GetActorLocation(), (Cube->GetActorLocation() - Spot->GetActorLocation()).Rotation());

	auto* Point = World->SpawnActor<APointLight>(FVector(370,-100,150), FRotator::ZeroRotator);
	Point->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	auto* RectLight = World->SpawnActor<ARectLight>(FVector(0,0,150), FRotator(-18,0,0));
	RectLight->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	AActor* Owner = World->SpawnActor<AActor>();
	auto* Capture = NewObject<UVrmSceneCaptureComponent2D>(Owner);
	TestTrue(TEXT("Default red channel selects the directional light"), Capture->ShadowMaskR.Source == EVrmShadowMaskSource::AutoDirectional);
	TestTrue(TEXT("Default green channel selects all local lights"), Capture->ShadowMaskG.Source == EVrmShadowMaskSource::AllLocalLights);
	Owner->SetRootComponent(Capture);
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->bAlwaysPersistRenderingState = true;
	Capture->ShadowBoundsComponent = Cube->GetStaticMeshComponent();
	auto MakeRT = [&](EPixelFormat Format)
	{
		auto* RT = NewObject<UTextureRenderTarget2D>(Capture);
		RT->InitCustomFormat(256,256,Format,true);
		RT->UpdateResourceImmediate(true);
		return RT;
	};
	Capture->TextureTarget = MakeRT(PF_B8G8R8A8);
	Capture->RT_ShadowDepth = MakeRT(PF_R32_FLOAT);
	Capture->RegisterComponent();
	Capture->SetWorldLocationAndRotation(FVector(0,0,50), FRotator(-7,0,0));
	World->SendAllEndOfFrameUpdates();
	auto Read = [&](UTextureRenderTarget2D* RT)
	{
		TArray<FLinearColor> Pixels;
		auto* Resource = RT->GameThread_GetRenderTargetResource();
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		Resource->ReadLinearColorPixels(Pixels, Flags);
		return Pixels;
	};
	auto Verify = [&](const TCHAR* Name, bool bExpected, bool bCheckDepth)
	{
		Capture->CaptureScene();
		FlushRenderingCommands();
		const auto Rows = Read(Capture->ShadowProjectionData);
		const int32 Count = Rows.IsEmpty() ? -1 : FMath::RoundToInt(Rows[0].R);
		AddInfo(FString::Printf(TEXT("%s: %d tiles, mode %.0f"), Name, Count, Rows.IsEmpty() ? 0 : Rows[0].G));
		TestTrue(Name, bExpected ? Count > 0 : Count == 0);
		if (bCheckDepth && Count > 0)
		{
			const auto Pixels = Read(Capture->RT_ShadowDepth);
			int32 Negative = 0, Zero = 0, One = 0;
			for (const FLinearColor& Pixel : Pixels)
			{
				Negative += Pixel.R < 0;
				Zero += Pixel.R == 0;
				One += Pixel.R == 1;
			}
			AddInfo(FString::Printf(TEXT("Readback %d pixels: missing=%d zero=%d one=%d"), Pixels.Num(), Negative, Zero, One));
			TestTrue(TEXT("Atlas contains caster depth"), Pixels.ContainsByPredicate([](const FLinearColor& P){return P.R > 0 && P.R < 1;}));
		}
	};
	Verify(TEXT("Auto directional"), true, true);
	Capture->ShadowLightSelection = EVrmShadowLightSelection::Component;
	Capture->TargetLightComponent = SunComponent;
	Verify(TEXT("Explicit directional"), true, true);
	Capture->TargetLightComponent = Spot->GetLightComponent();
	Verify(TEXT("Explicit spot"), true, true);
	Capture->TargetLightComponent = Point->GetLightComponent();
	Verify(TEXT("Explicit point"), true, true);
	Capture->TargetLightComponent = RectLight->GetLightComponent();
	Verify(TEXT("Explicit rect"), true, true);
	Capture->ShadowLightSelection = EVrmShadowLightSelection::ComponentTag;
	Capture->ShadowLightTag = TEXT("AtlasSun");
	Verify(TEXT("Unique tag"), true, false);
	Spot->GetLightComponent()->ComponentTags.Add(TEXT("AtlasSun"));
	Verify(TEXT("Duplicate tag clears atlas"), false, false);
	Capture->ShadowLightTag = TEXT("Missing");
	Verify(TEXT("Missing tag clears atlas"), false, false);
	// Sample the exported textures from a real Opaque material in a subsequent view.
	// Red probes the center of the cube. Green probes a point above the floor, away from it.
	auto* Material = NewObject<UMaterial>(GetTransientPackage());
	auto* Sample = NewObject<UMaterialExpressionCustom>(Material);
	Material->GetExpressionCollection().AddExpression(Sample);
	Sample->IncludeFilePaths.Add(TEXT("/VRM4UShaders/Private/VrmShadowAtlas.ush"));
	Sample->OutputType = CMOT_Float3;
	Sample->Code = TEXT("float3 n = float3(0,0,1); FDFVector3 center = DFPromote(float3(400,0,0)); ")
		TEXT("if (Parameters.SvPosition.y < 1) n = -n; ")
		TEXT("return float3(VrmSampleShadowMap(DepthAtlas, Projections, center, n, 0.05, true, 0), ")
		TEXT("VrmSampleShadowMap(DepthAtlas, Projections, DFPromote(float3(400,220,0)), n, 0.05, true, 0), ")
		TEXT("VrmSampleShadowMap(DepthAtlas, Projections, DFPromote(float3(400,(Parameters.SvPosition.x-128)*2+60,0)), n, 0.05, true, 0));");
	Sample->Inputs.Reset();
	for (FName Name : { FName(TEXT("DepthAtlas")), FName(TEXT("Projections")) })
	{
		auto* Texture = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Texture->ParameterName = Name;
		Texture->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Material->GetExpressionCollection().AddExpression(Texture);
		FCustomInput& Input = Sample->Inputs.AddDefaulted_GetRef();
		Input.InputName = Name;
		Input.Input.Connect(0, Texture);
	}
	Material->SetShadingModel(MSM_Unlit);
	Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Sample);
	Material->PostEditChange();
	Material->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
	TestFalse(TEXT("Opaque probe material compiled"), Material->IsCompilingOrHadCompileError(GMaxRHIShaderPlatform));
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Instance = UMaterialInstanceDynamic::Create(Material, Owner);
	Instance->SetTextureParameterValue(TEXT("DepthAtlas"), Capture->RT_ShadowDepth);
	Instance->SetTextureParameterValue(TEXT("Projections"), Capture->ShadowProjectionData);
	auto* Screen = World->SpawnActor<AStaticMeshActor>(FVector(-2000,0,0), FRotator::ZeroRotator);
	Screen->GetStaticMeshComponent()->SetStaticMesh(Mesh);
	Screen->GetStaticMeshComponent()->SetMaterial(0, Instance);
	auto* Reader = NewObject<USceneCaptureComponent2D>(Owner);
	Reader->TextureTarget = MakeRT(PF_FloatRGBA);
	Reader->CaptureSource = SCS_SceneColorHDR;
	Reader->PostProcessSettings.bOverride_AutoExposureMethod = true;
	Reader->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	Reader->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Reader->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	Reader->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	Reader->ShowOnlyActors.Add(Screen);
	Reader->bCaptureEveryFrame = false;
	Reader->bCaptureOnMovement = false;
	Reader->RegisterComponent();
	Reader->SetWorldLocationAndRotation(FVector(-2100,0,0), FRotator::ZeroRotator);
	Capture->ShadowLightSelection = EVrmShadowLightSelection::AutoDirectional;
	Capture->ShadowBoundsComponent = Floor->GetStaticMeshComponent();
	int32 PartialPixels = 0;
	auto SampleViews = [&]()
	{
		World->SendAllEndOfFrameUpdates();
		Capture->CaptureScene();
		Reader->CaptureScene();
		FlushRenderingCommands();
		const auto Pixels = Read(Reader->TextureTarget);
		PartialPixels = 0;
		if (Pixels.Num() == 256*256)
		{
			TestTrue(TEXT("Back-facing atlas receiver stays lit"), Pixels[128].R > 0.99f);
			for (int32 X = 80; X < 176; ++X)
			{
				const float Sample = Pixels[128*256 + X].B;
				if (Sample > 0.005f && Sample < 0.995f) ++PartialPixels;
			}
		}
		return Pixels.Num() == 256*256 ? Pixels[128*256+128] : FLinearColor::Black;
	};
	for (int32 Quality : {0, 1, 2, 3, 5})
	{
		ShadowQuality->SetWithCurrentPriority(Quality);
		const FLinearColor Probe = SampleViews();
		const auto Rows = Read(Capture->ShadowProjectionData);
		AddInfo(FString::Printf(TEXT("ShadowQuality=%d: edge samples=%d, probe=%s"), Quality, PartialPixels, *Probe.ToString()));
		if (Quality == 0)
		{
			TestTrue(TEXT("Disabled shadows clear the table and return full visibility"), !Rows.IsEmpty() && Rows[0].R == 0 && Probe.R > 0.99f);
		}
		else
		{
			TestTrue(TEXT("Capture stores the current quality"), Rows.Num() >= 8 && Rows[0].R > 0 && Rows[7].A == float(Quality));
			if (Quality >= 2) TestTrue(TEXT("PCF produces partial visibility across the caster edge"), PartialPixels > 0);
		}
	}
	// Test the light ray reconstructed at the receiver for perspective and cube projections.
	Capture->ShadowLightSelection = EVrmShadowLightSelection::Component;
	Capture->TargetLightComponent = Spot->GetLightComponent();
	const auto SpotProbe = SampleViews();
	TestTrue(TEXT("Front-facing receiver sees spot shadow"), SpotProbe.R < 0.1f);
	Capture->TargetLightComponent = Point->GetLightComponent();
	TestTrue(TEXT("Front-facing receiver sees point shadow"), SampleViews().R < 0.1f);
	Capture->ShadowLightSelection = EVrmShadowLightSelection::AutoDirectional;
	const FLinearColor Before = SampleViews();
	auto* AutoProjection = Capture->ShadowProjectionData.Get();
	auto* AssignedProjection = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
	AssignedProjection->InitCustomFormat(32, 32, PF_B8G8R8A8, false);
	Capture->RT_ShadowProjectionData = AssignedProjection;
	Instance->SetTextureParameterValue(TEXT("Projections"), AssignedProjection);
	const FLinearColor Assigned = SampleViews();
	TestTrue(TEXT("Capture uses the assigned projection target"), Capture->ShadowProjectionData == AssignedProjection);
	TestTrue(TEXT("Assigned target has the projection table layout"),
		AssignedProjection->SizeX == 10 && AssignedProjection->SizeY == 64 &&
		AssignedProjection->GetFormat() == PF_A32B32G32R32F && !AssignedProjection->IsSRGB());
	TestTrue(TEXT("Opaque material reads shadow and light from the assigned target"), Assigned.R < 0.1f && Assigned.G > 0.8f);
	Cube->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
	Cube->SetActorLocation(FVector(400,-250,0));
	const FLinearColor After = SampleViews();
	AddInfo(FString::Printf(TEXT("Opaque probe: %s -> %s"), *Before.ToString(), *After.ToString()));
	TestTrue(TEXT("Opaque material sees the current cast shadow"), Before.R < 0.1f && Before.G > 0.8f);
	TestTrue(TEXT("Next view sees the updated caster without a frame delay"), After.R > 0.8f && After.G > 0.8f);
	Capture->RT_ShadowProjectionData = nullptr;
	Instance->SetTextureParameterValue(TEXT("Projections"), AutoProjection);
	const FLinearColor Restored = SampleViews();
	TestTrue(TEXT("Clearing the override restores the original transient target"), Capture->ShadowProjectionData == AutoProjection);
	TestTrue(TEXT("Restored target receives the current shadow data"), Restored.R > 0.8f && Restored.G > 0.8f);
	// Mask-only capture: compare one shadowed point light with two co-located lights of equal intensity.
	Cube->SetActorLocation(FVector(400,0,0));
	Point->GetLightComponent()->ComponentTags.Add(TEXT("MaskPair"));
	auto* Fill = World->SpawnActor<APointLight>(Point->GetActorLocation(),Point->GetActorRotation());
	Fill->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	Fill->GetLightComponent()->SetCastShadows(false);
	Fill->GetLightComponent()->ComponentTags.Add(TEXT("MaskPair"));
	Capture->RT_ShadowDepth = nullptr;
	Capture->RT_ShadowMask = MakeRT(PF_FloatRGBA);
	Capture->ShadowMaskR.Source = EVrmShadowMaskSource::Component;
	Capture->ShadowMaskR.Component = Point->GetLightComponent();
	Capture->ShadowMaskG.Source = EVrmShadowMaskSource::AllWithComponentTag;
	Capture->ShadowMaskG.ComponentTag = TEXT("MaskPair");
	Capture->ShadowMaskB.Source = EVrmShadowMaskSource::ComponentTag;
	Capture->ShadowMaskB.ComponentTag = TEXT("MaskPair");
	auto ReadMask = [&]()
	{
		World->SendAllEndOfFrameUpdates();
		Capture->CaptureScene();
		FlushRenderingCommands();
		return Read(Capture->RT_ShadowMask);
	};
	const auto Mask = ReadMask();
	int32 Shadowed = 0, Wrong = 0;
	for (const auto& Value : Mask)
	{
		if (Value.R < 0.4f) ++Shadowed;
		if (FMath::Abs(Value.G - (1.f + Value.R)*0.5f) > 0.015f || Value.B < 0.99f) ++Wrong;
	}
	AddInfo(FString::Printf(TEXT("Mask-only point shadow pixels=%d, incorrect RGB=%d"), Shadowed, Wrong));
	TestTrue(TEXT("Selected point light casts a screen-space shadow"), Shadowed > 0);
	TestEqual(TEXT("Tag group weights both lights while ambiguous single-tag channel stays white"), Wrong, 0);
	Fill->GetLightComponent()->ComponentTags.Remove(TEXT("MaskPair"));
	const auto Updated = ReadMask();
	TestTrue(TEXT("All three channels track the remaining tag match"), !Updated.IsEmpty() &&
		!Updated.ContainsByPredicate([](const FLinearColor& V){ return FMath::Abs(V.R-V.G)>0.01f || FMath::Abs(V.R-V.B)>0.01f; }));
	Capture->ShadowMaskR.Source = EVrmShadowMaskSource::AutoDirectional;
	Capture->ShadowMaskG.Source = EVrmShadowMaskSource::Component;
	Capture->ShadowMaskG.Component = Spot->GetLightComponent();
	Capture->ShadowMaskB.Source = EVrmShadowMaskSource::Component;
	Capture->ShadowMaskB.Component = RectLight->GetLightComponent();
	const FVector SideLight(400,-220,180);
	const FRotator AimAtCube = (Cube->GetActorLocation()-SideLight).Rotation();
	Spot->SetActorLocationAndRotation(SideLight,AimAtCube);
	RectLight->SetActorLocationAndRotation(SideLight,AimAtCube);
	const auto OtherLights = ReadMask();
	TestTrue(TEXT("Native directional mask has a cast shadow"), OtherLights.ContainsByPredicate([](const FLinearColor& V){return V.R < 0.9f;}));
	TestTrue(TEXT("Native spot mask has a cast shadow"), OtherLights.ContainsByPredicate([](const FLinearColor& V){return V.G < 0.9f;}));
	TestTrue(TEXT("Native rect mask has a cast shadow"), OtherLights.ContainsByPredicate([](const FLinearColor& V){return V.B < 0.9f;}));
	Capture->RT_ShadowDepth = MakeRT(PF_R32_FLOAT);
	Capture->ShadowMaskR.Source = EVrmShadowMaskSource::CapturedAtlas;
	const auto AtlasMask = ReadMask();
	TestTrue(TEXT("Mask can read the existing captured atlas"), AtlasMask.ContainsByPredicate([](const FLinearColor& V){return V.R < 0.9f;}));
	auto CheckFilterChannels = [&](const TCHAR* Name, FVrmShadowMaskChannel Selection)
	{
		Capture->ShadowMaskR = Capture->ShadowMaskG = Capture->ShadowMaskB = Selection;
		Capture->ShadowMaskR.bPCF = true;
		Capture->ShadowMaskG.bPCF = false;
		Capture->ShadowMaskB.bPCF = true;
		const auto Pixels = ReadMask();
		int32 FilteredEdges = 0, Mismatches = 0;
		for (const auto& Pixel : Pixels)
		{
			if (Pixel.R > 0.005f && Pixel.R < 0.995f && FMath::Abs(Pixel.R-Pixel.G)>0.005f) ++FilteredEdges;
			if (FMath::Abs(Pixel.R-Pixel.B)>0.002f) ++Mismatches;
		}
		AddInfo(FString::Printf(TEXT("%s: %d PCF edge pixels"),Name,FilteredEdges));
		TestTrue(Name, FilteredEdges > 0 && Mismatches == 0);

		Capture->ShadowMaskR.bPCF = false;
		Capture->ShadowMaskG.bPCF = true;
		const auto Swapped = ReadMask();
		if (!TestEqual(TEXT("Swapped mask size"), Swapped.Num(), Pixels.Num())) return;
		int32 SwappedDifferences = 0;
		for (int32 I = 0; I < Pixels.Num(); ++I)
		{
			if (FMath::Abs(Swapped[I].R-Pixels[I].G)>0.005f || FMath::Abs(Swapped[I].G-Pixels[I].R)>0.005f) ++SwappedDifferences;
		}
		TestEqual(TEXT("Changing the switches exchanges the hard and filtered masks"),SwappedDifferences,0);
	};
	const auto AtlasChannel = Capture->ShadowMaskR;
	const auto SpotChannel = Capture->ShadowMaskG;
	const auto RectChannel = Capture->ShadowMaskB;
	CheckFilterChannels(TEXT("Independent captured atlas PCF"), AtlasChannel);
	CheckFilterChannels(TEXT("Independent spot PCF"), SpotChannel);
	CheckFilterChannels(TEXT("Independent rect PCF"), RectChannel);
	FVrmShadowMaskChannel Tagged;
	Tagged.Source = EVrmShadowMaskSource::AllWithComponentTag;
	Tagged.ComponentTag = TEXT("MaskPair");
	CheckFilterChannels(TEXT("Independent tagged point light PCF"), Tagged);
	// Compare the untagged scene-wide source with the same set selected explicitly by tag.
	const FName LocalGroup(TEXT("MaskTestLocalLights"));
	for (auto* LocalLight : {Point->GetLightComponent(), Spot->GetLightComponent(), RectLight->GetLightComponent(), Fill->GetLightComponent()})
		LocalLight->ComponentTags.Add(LocalGroup);
	Capture->ShadowMaskR.Source = EVrmShadowMaskSource::AllLocalLights;
	Capture->ShadowMaskG.Source = EVrmShadowMaskSource::AllWithComponentTag;
	Capture->ShadowMaskG.ComponentTag = LocalGroup;
	Capture->ShadowMaskB.Source = EVrmShadowMaskSource::AutoDirectional;
	Capture->ShadowMaskR.bPCF = Capture->ShadowMaskG.bPCF = true;
	Capture->ShadowMaskResolutionDivisorX = 2.f;
	Capture->ShadowMaskResolutionDivisorY = 4.f;
	const auto LocalPixels = ReadMask();
	TestEqual(TEXT("Independent mask width"), Capture->RT_ShadowMask->SizeX, 128);
	TestEqual(TEXT("Independent mask height"), Capture->RT_ShadowMask->SizeY, 64);
	TestEqual(TEXT("Capture resolution stays at full width"), Capture->TextureTarget->SizeX, 256);
	TestEqual(TEXT("Atlas resolution stays at full height"), Capture->RT_ShadowDepth->SizeY, 256);
	TestEqual(TEXT("Mask readback extent"), LocalPixels.Num(), 128*64);
	TestTrue(TEXT("All local lights match the tagged Point, Spot and Rect set"),
		!LocalPixels.ContainsByPredicate([](const FLinearColor& P){ return FMath::Abs(P.R-P.G)>0.005f; }));
	TestTrue(TEXT("Local mask contains shadows distinct from the directional mask"),
		LocalPixels.ContainsByPredicate([](const FLinearColor& P){ return P.R < 0.95f && FMath::Abs(P.R-P.B)>0.05f; }));
	for (auto* LocalLight : {Point->GetLightComponent(), Spot->GetLightComponent(), RectLight->GetLightComponent(), Fill->GetLightComponent()})
		LocalLight->ComponentTags.Remove(LocalGroup);
	Capture->ShadowMaskG.Source = Capture->ShadowMaskB.Source = EVrmShadowMaskSource::None;
	const auto UntaggedPixels = ReadMask();
	if (TestEqual(TEXT("Stable mask extent across captures"), UntaggedPixels.Num(), LocalPixels.Num()))
	{
		int32 Mismatched = 0;
		for (int32 I=0; I<LocalPixels.Num(); ++I)
			if (FMath::Abs(LocalPixels[I].R-UntaggedPixels[I].R)>0.005f || UntaggedPixels[I].G<0.99f || UntaggedPixels[I].B<0.99f) ++Mismatched;
		TestEqual(TEXT("All Local Lights works alone and ignores tags"), Mismatched, 0);
	}
	Capture->ShadowMaskResolutionDivisorX = 1.f;
	Capture->ShadowMaskResolutionDivisorY = 1000.f;
	ReadMask();
	TestEqual(TEXT("Changing divisor uses the original width"), Capture->RT_ShadowMask->SizeX, 256);
	TestEqual(TEXT("Mask height is at least one pixel"), Capture->RT_ShadowMask->SizeY, 1);

	// Only the top of the floor fills the view. A low point light lights the whole plane,
	// even where adjacent shadow texels have substantially different receiver depths.
	Capture->RT_ShadowDepth = nullptr;
	Capture->ShadowMaskResolutionDivisorY = 1.f;
	Capture->ShadowMaskR.Source = EVrmShadowMaskSource::Component;
	Capture->ShadowMaskR.Component = Point->GetLightComponent();
	Capture->ShadowMaskR.bPCF = true;
	Capture->ShadowMaskG = Capture->ShadowMaskR;
	Capture->ShadowMaskG.bPCF = false;
	Capture->SetWorldLocationAndRotation(FVector(400,0,150), FRotator(-90,0,0));
	Point->SetActorLocation(FVector(400,-280,-32));
	Cube->SetActorLocation(FVector(2000,0,0));
	const auto FloorMask = ReadMask();
	if (!TestEqual(TEXT("Point PCF plane readback"), FloorMask.Num(), 256*256)) return false;
	int32 FalseShadowPixels = 0, DarkPlanePixels = 0;
	for (int32 Y = 4; Y < 252; ++Y)
	{
		for (int32 X = 4; X < 252; ++X)
		{
			const FLinearColor& Pixel = FloorMask[Y*256+X];
			if (Pixel.R < 0.98f) ++DarkPlanePixels;
			if (Pixel.G > 0.99f && Pixel.R < 0.98f) ++FalseShadowPixels;
		}
	}
	AddInfo(FString::Printf(TEXT("Unoccluded plane: %d pixels darkened by point PCF"), FalseShadowPixels));
	TestEqual(TEXT("Point PCF keeps the unoccluded plane lit"), DarkPlanePixels, 0);

	// Raise the light and seat the caster on the floor. Sample beyond its screen silhouette.
	Point->SetActorLocation(FVector(400,-280,100));
	Cube->SetActorLocation(FVector(400,0,-12.5));
	const auto CastMask = ReadMask();
	if (!TestEqual(TEXT("Point PCF caster readback"), CastMask.Num(), FloorMask.Num())) return false;
	int32 UmbraPixels = 0, FilteredEdgePixels = 0;
	for (int32 Y = 4; Y < 252; ++Y)
	{
		for (int32 X = 196; X < 252; ++X)
		{
			const FLinearColor& Pixel = CastMask[Y*256+X];
			if (Pixel.R < 0.02f && Pixel.G < 0.02f) ++UmbraPixels;
			if (Pixel.R > 0.02f && Pixel.R < 0.98f) ++FilteredEdgePixels;
		}
	}
	AddInfo(FString::Printf(TEXT("Point caster on floor: %d umbra, %d PCF edge pixels"), UmbraPixels, FilteredEdgePixels));
	TestTrue(TEXT("Point light still casts a shadow on the floor"), UmbraPixels > 0);
	TestTrue(TEXT("Point PCF still filters the cast shadow edge"), FilteredEdgePixels > 0);
	return true;
}
#endif
