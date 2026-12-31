// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "IDetailsView.h"
#include "PropertyEditorModule.h"
#include "PropertyPath.h"
#include "VrmFurComponent.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmFurDetailsTest, "VRM4U.Render.FurDetails",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmFurDetailsTest::RunTest(const FString&)
{
	auto& Editor = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	auto View = Editor.CreateDetailView(FDetailsViewArgs());
	auto* Fur = NewObject<UVrmFurComponent>();
	View->SetObject(Fur);
	TSet<FString> Fields;
	for (const auto& Path : View->GetPropertiesInOrderDisplayed())
	{
		Fields.Add(Path.ToString());
	}
	for (const TCHAR* Name : { TEXT("FurPreset"), TEXT("MaterialSlots"), TEXT("Length"), TEXT("Density"),
		TEXT("FurThickness"), TEXT("Variation"), TEXT("Clumping"), TEXT("Undercoat"), TEXT("RootSoftness"),
		TEXT("FuzzStrength"), TEXT("TipColor"), TEXT("Softness"), TEXT("Gravity"), TEXT("Inertia"), TEXT("Wind"),
		TEXT("FurMask"), TEXT("StrandDensity"), TEXT("ExcludeSlots") })
	{
		TestTrue(FString::Printf(TEXT("Details includes %s"), Name), Fields.Contains(Name));
	}
	for (const TCHAR* Name : { TEXT("MaterialMode"), TEXT("CommonMaterial"), TEXT("bEnableFin"), TEXT("Segments"),
		TEXT("UndercoatWidth"), TEXT("Thickness"), TEXT("Stiffness"), TEXT("Damping"), TEXT("WindFrequency") })
	{
		TestFalse(FString::Printf(TEXT("Details hides %s"), Name), Fields.Contains(Name));
	}
	Fur->bEnableFin = false;
	View->SetObject(Fur, true);
	Fields.Reset();
	for (const auto& Path : View->GetPropertiesInOrderDisplayed())
	{
		Fields.Add(Path.ToString());
	}
	TestTrue(TEXT("Previously disabled fins can be restored"), Fields.Contains(TEXT("bEnableFin")));
	View->SetObject(NewObject<UVrmMeshRedrawComponent>());
	Fields.Reset();
	for (const auto& Path : View->GetPropertiesInOrderDisplayed())
	{
		Fields.Add(Path.ToString());
	}
	TestTrue(TEXT("Redraw retains material selection"), Fields.Contains(TEXT("MaterialMode")) && Fields.Contains(TEXT("CommonMaterial")));
	View->SetObject(nullptr);
	return true;
}
#endif
