#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "AssetCompilingManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Materials/Material.h"
#include "RenderUtils.h"
#include "Tests/AutomationEditorCommon.h"
#include "TextureResource.h"
#include "VrmSceneCaptureComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmCaptureGBufferTest, "VRM4U.Render.CaptureGBuffer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmCaptureGBufferTest::RunTest(const FString&)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	if (!World || GUsingNullRHI) { AddError(TEXT("Requires an editor world and a rendering RHI")); return false; }
	const bool bAdaptive = Substrate::IsSubstrateEnabled() && !Substrate::IsSubstrateBlendableGBufferEnabled(GMaxRHIShaderPlatform);
	AddInfo(FString::Printf(TEXT("Substrate=%d Adaptive=%d"), Substrate::IsSubstrateEnabled(), bAdaptive));

	auto* Cube = World->SpawnActor<AStaticMeshActor>(FVector(200,0,0), FRotator::ZeroRotator);
	Cube->GetStaticMeshComponent()->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
	auto* Material = NewObject<UMaterial>();
	auto* Data = Material->GetEditorOnlyData();
	const FLinearColor Base(0.21f, 0.5f, 0.8f);
	Data->BaseColor.UseConstant = true;
	Data->BaseColor.Constant = Base.ToFColorSRGB();
	Data->Metallic.UseConstant = true;
	Data->Metallic.Constant = 0;
	Data->Roughness.UseConstant = true;
	Data->Roughness.Constant = 0.67f;
	Data->Specular.UseConstant = true;
	Data->Specular.Constant = 0.4f;
	Material->PostEditChange();
	Material->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
	Cube->GetStaticMeshComponent()->SetMaterial(0, Material);
	FAssetCompilingManager::Get().FinishAllCompilation();

	auto* Actor = World->SpawnActor<AActor>();
	auto* Capture = NewObject<UVrmSceneCaptureComponent2D>(Actor);
	Actor->SetRootComponent(Capture);
	Capture->bCaptureOnMovement = Capture->bCaptureEveryFrame = false;
	auto MakeRT = [&](int32 Size, EPixelFormat Format, bool bLinear)
	{
		auto* RT = NewObject<UTextureRenderTarget2D>(Capture);
		RT->InitCustomFormat(Size, Size, Format, bLinear);
		RT->UpdateResourceImmediate(true);
		return RT;
	};
	Capture->TextureTarget = MakeRT(128, PF_FloatRGBA, true);
	Capture->RT_BaseColor = MakeRT(128, PF_B8G8R8A8, false);
	Capture->RT_Normal = MakeRT(64, PF_FloatRGBA, true);
	Capture->RT_MRS = MakeRT(128, PF_B8G8R8A8, true);
	Capture->RegisterComponent();
	Capture->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	World->SendAllEndOfFrameUpdates();
	Capture->CaptureScene();
	FlushRenderingCommands();

	auto CheckRGB = [&](const TCHAR* Name, UTextureRenderTarget2D* RT, FLinearColor Expected)
	{
		TArray<FLinearColor> Pixels;
		const int32 Mid = RT->SizeX / 2;
		auto* Resource = RT->GameThread_GetRenderTargetResource();
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		const FIntRect Rect(Mid,Mid,Mid+1,Mid+1);
		FLinearColor Actual;
		if (RT->GetFormat() == PF_B8G8R8A8)
		{
			// ReadLinearColorPixels applies sRGB decoding to all BGRA8 surfaces, including linear MRS.
			TArray<FColor> Bytes;
			if (!Resource->ReadPixels(Bytes, Flags, Rect) || Bytes.Num() != 1)
			{
				AddError(FString::Printf(TEXT("Cannot read %s"), Name));
				return;
			}
			Actual = RT->bForceLinearGamma ? Bytes[0].ReinterpretAsLinear() : FLinearColor(Bytes[0]);
		}
		else
		{
			if (!Resource->ReadLinearColorPixels(Pixels, Flags, Rect) || Pixels.Num() != 1)
			{
				AddError(FString::Printf(TEXT("Cannot read %s"), Name));
				return;
			}
			Actual = Pixels[0];
		}
		Actual.A = Expected.A;
		AddInfo(FString::Printf(TEXT("%s: %s"), Name, *Actual.ToString()));
		TestTrue(Name, Actual.Equals(Expected, 0.035f));
	};
	CheckRGB(TEXT("BaseColor"), Capture->RT_BaseColor, Base);
	CheckRGB(TEXT("Encoded normal"), Capture->RT_Normal, FLinearColor(0,0.5f,0.5f));
	CheckRGB(TEXT("MRS"), Capture->RT_MRS, FLinearColor(0,0.4f,0.67f));

	// A second camera looks down +Y at a different color and face normal.
	const FLinearColor OtherBase(0.85f, 0.15f, 0.1f);
	auto* OtherCube = World->SpawnActor<AStaticMeshActor>(FVector(0,200,0), FRotator::ZeroRotator);
	OtherCube->GetStaticMeshComponent()->SetStaticMesh(Cube->GetStaticMeshComponent()->GetStaticMesh());
	auto* OtherMaterial = NewObject<UMaterial>();
	OtherMaterial->GetEditorOnlyData()->BaseColor.UseConstant = true;
	OtherMaterial->GetEditorOnlyData()->BaseColor.Constant = OtherBase.ToFColorSRGB();
	OtherMaterial->PostEditChange();
	OtherMaterial->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
	OtherCube->GetStaticMeshComponent()->SetMaterial(0, OtherMaterial);
	FAssetCompilingManager::Get().FinishAllCompilation();

	auto* OtherActor = World->SpawnActor<AActor>();
	auto* Other = NewObject<UVrmSceneCaptureComponent2D>(OtherActor);
	OtherActor->SetRootComponent(Other);
	Other->bCaptureOnMovement = Other->bCaptureEveryFrame = false;
	Other->TextureTarget = MakeRT(128, PF_FloatRGBA, true);
	Other->RT_BaseColor = MakeRT(128, PF_B8G8R8A8, false);
	Other->RT_ShadowDepth = MakeRT(128, PF_R32_FLOAT, true);
	Other->RegisterComponent();
	Other->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator(0,90,0));
	World->SendAllEndOfFrameUpdates();

	Capture->CaptureScene();
	Other->CaptureScene();
	FlushRenderingCommands();
	CheckRGB(TEXT("A after B with shadow capture"), Capture->RT_BaseColor, Base);
	CheckRGB(TEXT("Normal A after B"), Capture->RT_Normal, FLinearColor(0,0.5f,0.5f));
	CheckRGB(TEXT("MRS A after B"), Capture->RT_MRS, FLinearColor(0,0.4f,0.67f));
	CheckRGB(TEXT("BaseColor B"), Other->RT_BaseColor, OtherBase);

	Capture->CaptureScene();
	FlushRenderingCommands();
	CheckRGB(TEXT("B after A"), Other->RT_BaseColor, OtherBase);

	auto* Stock = NewObject<USceneCaptureComponent2D>(World->SpawnActor<AActor>());
	Stock->bCaptureOnMovement = Stock->bCaptureEveryFrame = false;
	Stock->TextureTarget = MakeRT(128, PF_FloatRGBA, true);
	Stock->RegisterComponent();
	Stock->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator(0,90,0));
	World->SendAllEndOfFrameUpdates();
	Stock->CaptureScene();
	FlushRenderingCommands();
	CheckRGB(TEXT("A after stock SceneCapture2D"), Capture->RT_BaseColor, Base);
	return true;
}
#endif
