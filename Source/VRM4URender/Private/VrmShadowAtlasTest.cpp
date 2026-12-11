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
	auto* Spot = World->SpawnActor<ASpotLight>(FVector(0,0,150), FRotator(-18,0,0));
	Spot->GetLightComponent()->SetMobility(EComponentMobility::Movable);

	auto* Point = World->SpawnActor<APointLight>(FVector(370,-100,150), FRotator::ZeroRotator);
	Point->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	auto* RectLight = World->SpawnActor<ARectLight>(FVector(0,0,150), FRotator(-18,0,0));
	RectLight->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	AActor* Owner = World->SpawnActor<AActor>();
	auto* Capture = NewObject<UVrmSceneCaptureComponent2D>(Owner);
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
	Sample->Code = TEXT("return float3(VrmSampleShadowAtlas(DepthAtlas, Projections, float3(400,0,0), 0.05), VrmSampleShadowAtlas(DepthAtlas, Projections, float3(400,220,0), 0.05), VrmSampleShadowAtlas(DepthAtlas, Projections, float3(400,(Parameters.SvPosition.x-128)*2+60,0), 0.05));");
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
	return true;
}
#endif
