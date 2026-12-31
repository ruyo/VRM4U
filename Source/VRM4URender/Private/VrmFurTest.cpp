// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmFurComponent.h"
#include "VrmFurLayout.h"
#include "VrmFurSettings.h"
#include "VrmFurPreviewActor.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "VrmFurWind.h"
#include "AssetCompilingManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Engine/SubsurfaceProfile.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/Material.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmFurWindTest, "VRM4U.Render.FurWind",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmFurWindTest::RunTest(const FString&)
{
	const FVector Manual(0, 1, 0);
	const FVector X(1, 0, 0);
	FVrmFurWind Wind;
	Wind.Add(FWindSourceSceneProxy(X, 1.f, 1.f, 0.f, 0.f, 100.f));
	TestTrue(TEXT("Point wind leaves manual wind intact"), Wind.Resolve(Manual, 2.f, 0.f).Equals(Manual));
	Wind.Add(FWindSourceSceneProxy(X, 1.f, 0.f, 0.f, 0.f));
	TestTrue(TEXT("Stopped source suppresses fallback"), Wind.Resolve(Manual, 1.f, 0.f).IsNearlyZero());
	Wind.Add(FWindSourceSceneProxy(X, 0.5f, 0.4f, 0.f, 0.5f));
	TestTrue(TEXT("Strength, speed and component scale"), Wind.Resolve(Manual, 2.f, -HALF_PI).Equals(X * 0.4, 1.e-5));
	TestTrue(TEXT("Maximum gust"), Wind.Resolve(Manual, 2.f, HALF_PI).Equals(X * 0.6, 1.e-5));
	Wind.Add(FWindSourceSceneProxy(-X, 0.5f, 0.4f, 0.f, 0.5f));
	TestTrue(TEXT("Opposing sources cancel"), Wind.Resolve(Manual, 2.f, 0.f).IsNearlyZero());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmFurControlsTest, "VRM4U.Render.FurControls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmFurControlsTest::RunTest(const FString&)
{
	auto* Fur = NewObject<UVrmFurComponent>();
	Fur->Density = 0.78f;
	Fur->Width = 1.8f;
	Fur->UndercoatDensity = 1.2f;
	Fur->UndercoatLength = 0.36f;
	Fur->Stiffness = 240.f;
	Fur->Damping = 19.f;
	Fur->RootAO = 0.3f;
	Fur->Segments = 4;

	const FVrmFurSettings Base(*Fur);
	TestTrue(TEXT("Neutral values preserve custom shape"), Base.Width == Fur->Width && Base.Thickness == Fur->Thickness &&
		Base.UndercoatDensity == Fur->UndercoatDensity && Base.UndercoatLength == Fur->UndercoatLength &&
		Base.RootAO == Fur->RootAO && Base.RootSpread == Fur->RootSpread && Base.RootBlend == Fur->RootBlend);
	TestTrue(TEXT("Neutral values preserve custom motion"), Base.Stiffness == Fur->Stiffness && Base.Damping == Fur->Damping &&
		Base.MaxBend == Fur->MaxBend && Base.WindStrength == Fur->WindStrength && Base.SceneWindScale == Fur->SceneWindScale);
	TestTrue(TEXT("No implicit preset on refresh"), Fur->Segments == 4 && Fur->Density == 0.78f);

	Fur->FurThickness = 0.5f;
	Fur->RootSoftness = 0.8f;
	Fur->Softness = 1.f;
	Fur->Wind = 0.f;
	Fur->Undercoat = 0.75f;
	const FVrmFurSettings Soft(*Fur);
	TestTrue(TEXT("Ribbon and strand scale together"), Soft.Width < Base.Width && Soft.Thickness < Base.Thickness);
	TestTrue(TEXT("Root controls"), Soft.RootAO < Base.RootAO && Soft.RootSpread > Base.RootSpread && Soft.RootBlend > Base.RootBlend);
	TestTrue(TEXT("Shorter, sparser undercoat"), Soft.UndercoatLength < Base.UndercoatLength && Soft.UndercoatDensity < Base.UndercoatDensity);
	TestTrue(TEXT("Soft spring"), Soft.Stiffness == 60.f && Soft.Damping == 9.5f && Soft.MaxBend > Base.MaxBend);
	TestTrue(TEXT("Both wind paths stop"), Soft.WindStrength == 0.f && Soft.SceneWindScale == 0.f);
	Fur->Undercoat = 0.f;
	TestEqual(TEXT("No short fins at zero"), FVrmFurSettings(*Fur).UndercoatDensity, 0.f);
	Fur->Softness = 0.5f;
	Fur->RootSoftness = 0.5f;
	Fur->FurThickness = 1.f;
	const FVrmFurSettings Reset(*Fur);
	TestTrue(TEXT("No accumulation on slider return"), Reset.Stiffness == Base.Stiffness && Reset.RootAO == Base.RootAO && Reset.Width == Base.Width);

	Fur->ApplyFurPreset(EVrmFurPreset::Short);
	TestTrue(TEXT("Short length and divisions"), Fur->Length == 0.5f && Fur->Segments == 1);
	Fur->SetFurLength(2.f);
	TestTrue(TEXT("Length selects custom and medium divisions"), Fur->FurPreset == EVrmFurPreset::Custom && Fur->Segments == 2);
	Fur->SetFurLength(6.f);
	TestEqual(TEXT("Long divisions"), Fur->Segments, 3);
	Fur->SetFurLength(15.f);
	TestEqual(TEXT("Maximum divisions"), Fur->Segments, 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmFurTest, "VRM4U.Render.Fur",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmFurTest::RunTest(const FString&)
{
	// The second range always uses one segment, even on the Long preset.
	for (int32 Steps = 1; Steps <= 4; ++Steps)
	{
		const FVrmFurLayout Plain(20, 2.f, Steps, 0.f);
		const FVrmFurLayout DoubleCoat(20, 2.f, Steps, 1.5f);
		TArray<uint32> Guards, Both;
		Plain.BuildIndices(Guards);
		TestEqual(TEXT("Unknown shadow length preserves all rows"), DoubleCoat.ShadowSteps(-1.f), uint32(Steps));
		TestEqual(TEXT("Full shadow"), DoubleCoat.ShadowSteps(1.f), uint32(Steps));
		TestEqual(TEXT("Stock shadow"), DoubleCoat.ShadowSteps(.32f), Steps == 4 ? 2u : 1u);
		if (Steps > 1) TestEqual(TEXT("Keep boundary row"), DoubleCoat.ShadowSteps(1.f / Steps), 2u);
		for (int32 Prefix = 1; Prefix <= Steps; ++Prefix)
		{
			TArray<uint32> Shadow;
			DoubleCoat.BuildIndices(Shadow, Prefix);
			TestEqual(TEXT("Only guard prefixes"), Shadow.Num(), 40 * 6 * Prefix);
			for (int32 I = 0; I < 40; ++I)
			{
				TestTrue(TEXT("Shadow uses unmodified vertex indices"), FMemory::Memcmp(
					&Shadow[I * 6 * Prefix], &Guards[I * 6 * Steps], 6 * Prefix * sizeof(uint32)) == 0);
			}
		}
		DoubleCoat.BuildIndices(Both);
		TestEqual(TEXT("Undercoat disabled"), Plain.Total(), 40u);
		TestEqual(TEXT("FP32 spring history"), DoubleCoat.HistoryElements() * 16u, 100u * 48u);
		TestEqual(TEXT("Current and previous do not overlap"), DoubleCoat.StateOffset(1), DoubleCoat.StateStride());
		TestEqual(TEXT("Side and one center per vertex pair"), DoubleCoat.StateStride(), 260u + 40u * Steps);
		TestEqual(TEXT("Two positions, one basis and header"), DoubleCoat.StateElements(), 1u + 3u * DoubleCoat.StateStride());
		TestEqual(TEXT("Reuse frame zero"), DoubleCoat.StateOffset(2), 0u);
		TestEqual(TEXT("Independent undercoat count"), DoubleCoat.Undercoat, 60u);
		TestEqual(TEXT("One quad per undercoat ribbon"), Both.Num() - Guards.Num(), 60 * 6);
		TestTrue(TEXT("Guard indices preserved"), FMemory::Memcmp(Guards.GetData(), Both.GetData(), Guards.Num() * sizeof(uint32)) == 0);
		TestEqual(TEXT("First undercoat vertex"), Both[Guards.Num()], Plain.Vertices());
		TestEqual(TEXT("Last undercoat vertex"), Both.Last() + 1, DoubleCoat.Vertices());
	}
	const FVrmFurLayout Capped(100000, 4.f, 4, 2.f);
	TestEqual(TEXT("Undercoat does not displace capped guards"), Capped.Guards, 131072u);
	TestEqual(TEXT("Additional undercoat budget"), Capped.Undercoat, 262144u);
	TestTrue(TEXT("Packed row keys remain exact in FP32"), ((Capped.Total() - 1) << 3 | Capped.Segments) < (1u << 24));
	TestTrue(TEXT("Ribbon IDs and stream offsets remain exact in FP32"), Capped.StateElements() < (1u << 24));
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	auto* Asset = LoadObject<USkeletalMesh>(nullptr, TEXT("/VRM4U/Util/BaseCharacter/Mesh/SK_VRoidSimple.SK_VRoidSimple"));
	if (!World || !TestNotNull(TEXT("Sample mesh"), Asset)) return false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Actor = World->SpawnActor<AActor>();
	auto* Mesh = NewObject<USkeletalMeshComponent>(Actor);
	Actor->SetRootComponent(Mesh);
	Mesh->SetSkinnedAssetAndUpdate(Asset);
	Mesh->RegisterComponent();
	const auto Slots = Mesh->GetMaterialSlotNames();
	if (!TestTrue(TEXT("Test slots"), Slots.Num() >= 2)) return false;

	UMaterialInterface* Original = Mesh->GetMaterial(0);
	UMaterialInterface* Other = Mesh->GetMaterial(1);
	auto* Fur = NewObject<UVrmFurComponent>(Actor);
	Fur->SetupAttachment(Mesh);
	Fur->MaterialSlots.Add(Slots[0]);
	Fur->RegisterComponent();
	FAssetCompilingManager::Get().FinishAllCompilation();
	TestNotNull(TEXT("Fin material"), Fur->GetMaterial(0));
	TestTrue(TEXT("Fuzz on selected slot"), Mesh->GetMaterial(0) != Original);
	TestTrue(TEXT("Other slots unchanged"), Mesh->GetMaterial(1) == Other);
	// The compact controls must work through the Details edit path as well.
	auto Edit = [Fur](FName Field, auto Assign)
	{
		auto* Property = FindFProperty<FProperty>(UVrmFurComponent::StaticClass(), Field);
		Fur->PreEditChange(Property);
		Assign();
		FPropertyChangedEvent Event(Property, EPropertyChangeType::ValueSet);
		Fur->PostEditChangeProperty(Event);
	};
	Edit(GET_MEMBER_NAME_CHECKED(UVrmFurComponent, FurPreset), [Fur]() { Fur->FurPreset = EVrmFurPreset::Long; });
	TestTrue(TEXT("Details preset applied"), Fur->Length == 6.f && Fur->Segments == 3 && Fur->Density == 3.f);
	Edit(GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Length), [Fur]() { Fur->Length = 0.5f; });
	TestTrue(TEXT("Details length selects divisions"), Fur->Segments == 1 && Fur->FurPreset == EVrmFurPreset::Custom);
	Edit(GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Density), [Fur]() { Fur->Density = 0.f; });
	TestNull(TEXT("Zero density disables fins"), Fur->GetMaterial(0));
	Edit(GET_MEMBER_NAME_CHECKED(UVrmFurComponent, FuzzStrength), [Fur]() { Fur->FuzzStrength = 0.f; });
	TestTrue(TEXT("Zero fuzz restores skin"), Mesh->GetMaterial(0) == Original);
	Fur->ApplyFurPreset(EVrmFurPreset::Plush);
	Fur->SetSlotFilter({}, { Slots[0] });
	TestTrue(TEXT("Filter restores original"), Mesh->GetMaterial(0) == Original);
	Fur->SetSlotFilter({ Slots[0] }, {});
	Fur->bEnableFuzz = false;
	Fur->ApplyFurPreset(EVrmFurPreset::Long);
	TestTrue(TEXT("Fin-only preserves base"), Mesh->GetMaterial(0) == Original);
	TestTrue(TEXT("Long preset"), Fur->Segments == 3 && Fur->Length == 6);
	Fur->bEnableFin = false;
	Fur->bEnableFuzz = true;
	Fur->ApplyFurPreset(EVrmFurPreset::Short);
	TestNull(TEXT("Fuzz-only has no fins"), Fur->GetMaterial(0));
	TestTrue(TEXT("Short preset"), Fur->Segments == 1 && Fur->Length == .5f);
	Fur->UnregisterComponent();
	TestTrue(TEXT("Detach restores base"), Mesh->GetMaterial(0) == Original);
	auto* Override = UMaterialInstanceDynamic::Create(Original, Mesh);
	Mesh->SetMaterial(0, Override);
	Fur->RegisterComponent();
	Fur->ApplyFurPreset(EVrmFurPreset::Plush);
	TestTrue(TEXT("Plush preset"), Fur->Segments == 2 && Fur->Length == 2);
	Fur->UnregisterComponent();
	TestTrue(TEXT("Existing override restored"), Mesh->GetMaterial(0) == Override);
	// A slot override can supply a profile that neither the mesh nor the fin master owns.
	auto* Stock = LoadObject<UMaterialInterface>(nullptr, TEXT("/VRM4U/MaterialUtil/UE5/Material/MI_VrmMToonOptSSSProfile.MI_VrmMToonOptSSSProfile"));
	if (!TestNotNull(TEXT("VRM4U SSS profile material"), Stock)) return false;
	auto* ProfileSlot = UMaterialInstanceDynamic::Create(Stock, Mesh);
	auto* Profile = NewObject<USubsurfaceProfile>(Mesh);
	ProfileSlot->bOverrideSubsurfaceProfile = true;
	ProfileSlot->SubsurfaceProfile = Profile;
	Mesh->SetMaterial(0, ProfileSlot);
	Fur->bEnableFin = true;
	Fur->RegisterComponent();
	FAssetCompilingManager::Get().FinishAllCompilation();
	UMaterialInterface* Skin = Mesh->GetMaterial(0);
	UMaterialInterface* Fin = Fur->GetMaterial(0);
	if (TestNotNull(TEXT("Profile fin"), Fin) && TestNotNull(TEXT("Profile skin"), Skin))
	{
		TestTrue(TEXT("VRM4U SSS model on skin"), Skin->GetShadingModels().HasShadingModel(MSM_SubsurfaceProfile));
		TestTrue(TEXT("VRM4U SSS model on fin"), Fin->GetShadingModels().HasShadingModel(MSM_SubsurfaceProfile));
		TestTrue(TEXT("Skin inherits slot profile"), Skin->GetSubsurfaceProfile_Internal() == Profile);
		TestTrue(TEXT("Fin inherits slot profile"), Fin->GetSubsurfaceProfile_Internal() == Profile);
		TestTrue(TEXT("Profile fin is masked and two-sided"), Fin->GetBlendMode() == BLEND_Masked && Fin->IsTwoSided());
		TestTrue(TEXT("Skin keeps VRM4U blend mode"), Skin->GetBlendMode() == ProfileSlot->GetBlendMode());
	}
	// Both fin masters apply the same optional view-facing correction.
	// Check the final MID too, after copying the slot's SSSProfile parameters.
	for (UMaterialInterface* Mat : { Fin, Fur->FinMaterial.LoadSynchronous() })
	{
		if (!TestNotNull(TEXT("Fin normal material"), Mat)) return false;
		TestFalse(TEXT("Fin normal output is in world space"), Mat->GetMaterial()->bTangentSpaceNormal);
		bool bCorrectViewNormal = false;
		FGuid ExpressionGuid;
		TestTrue(TEXT("View normal correction is exposed"),
			Mat->GetStaticSwitchParameterValue(FMaterialParameterInfo(TEXT("FurViewNormalCorrection")), bCorrectViewNormal, ExpressionGuid));
		TestTrue(TEXT("View normal correction defaults to enabled"), bCorrectViewNormal);
	}
	// Simulate the Details slider's paired pre/post notifications. Material
	// identity must remain stable while changed uniforms still reach the renderer.
	for (FName Field : { GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Length), GET_MEMBER_NAME_CHECKED(UVrmFurComponent, RootAO) })
	{
		FProperty* Property = FindFProperty<FProperty>(UVrmFurComponent::StaticClass(), Field);
		if (!TestNotNull(TEXT("Slider property"), Property)) return false;
		for (int32 Step = 1; Step <= 4; ++Step)
		{
			Fur->PreEditChange(Property);
			const float Value = Step * .125f;
			CastFieldChecked<FFloatProperty>(Property)->SetPropertyValue_InContainer(Fur, Value);
			FPropertyChangedEvent Event(Property, EPropertyChangeType::Interactive);
			Fur->PostEditChangeProperty(Event);
			TestTrue(TEXT("Dragging preserves skin and fin rows"), Mesh->GetMaterial(0) == Skin && Fur->GetMaterial(0) == Fin);
			if (Field == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, RootAO))
			{
				float ReadBack = 0.f;
				TestTrue(TEXT("Dragging updates RootAO"), Fin && Fin->GetScalarParameterValue(FMaterialParameterInfo(TEXT("RootAO")), ReadBack) && ReadBack == Value);
			}
		}
	}
	Fur->bEnableFuzz = false;
	Fur->RefreshRedraw();
	TestTrue(TEXT("Profile slot preserved without Fuzz"), Mesh->GetMaterial(0) == ProfileSlot);
	Fur->UnregisterComponent();
	TestTrue(TEXT("Profile override restored"), Mesh->GetMaterial(0) == ProfileSlot);
	Actor->Destroy();
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmFurSimulateTest, "VRM4U.Render.FurSimulate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmFurSimulateTest::RunTest(const FString&)
{
	// Use a real component override distinct from the mesh's own material.
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	auto* Mesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/VRM4U/Util/BaseCharacter/Mesh/SK_VRoidSimple.SK_VRoidSimple"));
	auto* Stock = LoadObject<UMaterialInterface>(nullptr, TEXT("/VRM4U/MaterialUtil/UE5/Material/MI_VrmMToonOptSSSProfile.MI_VrmMToonOptSSSProfile"));
	if (!World || !TestNotNull(TEXT("Sample mesh"), Mesh) || !TestNotNull(TEXT("SSS profile override"), Stock)) return false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Preview = World->SpawnActor<AVrmFurPreviewActor>();
	if (!TestNotNull(TEXT("Fur preview"), Preview)) return false;
	Preview->Model->SetSkinnedAssetAndUpdate(Mesh);
	TestTrue(TEXT("Fixture requires a distinct override"), Preview->Model->GetMaterial(0) != Stock);
	Preview->Model->SetMaterial(0, Stock);
	Preview->Fur->RefreshRedraw();
	TestTrue(TEXT("Editor surface replaced"), Preview->Model->GetMaterial(0) != Stock);
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(true));
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Stock, Frames = 0]() mutable
	{
		if (!GEditor->PlayWorld && ++Frames < 300) return false;
		if (!TestNotNull(TEXT("Simulate world"), GEditor->PlayWorld.Get())) return true;
		TActorIterator<AVrmFurPreviewActor> It(GEditor->PlayWorld.Get());
		if (!TestTrue(TEXT("Simulated preview"), !!It)) return true;
		TestNotNull(TEXT("Simulated fin"), It->Fur->GetMaterial(0));
		It->Fur->UnregisterComponent();
		TestTrue(TEXT("Simulate retained the original override"), It->Model->GetMaterial(0) == Stock);
		return true;
	}));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Stock, WeakPreview = TWeakObjectPtr<AVrmFurPreviewActor>(Preview)]()
	{
		if (GEditor->PlayWorld) return false;
		if (auto* EditorPreview = WeakPreview.Get())
		{
			TestTrue(TEXT("Editor preview resumed"), EditorPreview->Model->GetMaterial(0) != Stock);
			EditorPreview->Fur->UnregisterComponent();
			TestTrue(TEXT("Editor override restored"), EditorPreview->Model->GetMaterial(0) == Stock);
			EditorPreview->Destroy();
		}
		else AddError(TEXT("Editor preview was lost during simulation"));
		return true;
	}));
	return true;
}
#endif
