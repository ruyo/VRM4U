
#include "VRM4UEditor.h"
#include "CoreMinimal.h"
#include "VRM4UEditorLog.h"
#include "Modules/ModuleManager.h"
#include "Internationalization/Internationalization.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "IDetailCustomization.h"
#include "PropertyEditorModule.h"
#include "VrmFurComponent.h"

#define LOCTEXT_NAMESPACE "VRM4UEditor"

DEFINE_LOG_CATEGORY(LogVRM4UEditor);

//////////////////////////////////////////////////////////////////////////
// Only Fur replaces the Redraw material resolver. Keep Redraw's own Details intact.
class FVrmFurDetails final : public IDetailCustomization
{
public:
	static TSharedRef<IDetailCustomization> MakeInstance()
	{
		return MakeShared<FVrmFurDetails>();
	}

	virtual void CustomizeDetails(IDetailLayoutBuilder& Layout) override
	{
		Layout.HideProperty(GET_MEMBER_NAME_CHECKED(UVrmMeshRedrawComponent, MaterialMode), UVrmMeshRedrawComponent::StaticClass());
		Layout.HideProperty(GET_MEMBER_NAME_CHECKED(UVrmMeshRedrawComponent, CommonMaterial), UVrmMeshRedrawComponent::StaticClass());

		auto& Main = Layout.EditCategory("Fur", LOCTEXT("Fur", "Fur"), ECategoryPriority::Important);
		Main.AddProperty(GET_MEMBER_NAME_CHECKED(UVrmFurComponent, FurPreset));
		Main.AddProperty(GET_MEMBER_NAME_CHECKED(UVrmMeshRedrawComponent, MaterialSlots), UVrmMeshRedrawComponent::StaticClass());
		Layout.EditCategory("FurMotion", LOCTEXT("Motion", "Motion"), ECategoryPriority::Important);
		Layout.EditCategory("FurTextures", LOCTEXT("Textures", "Textures"), ECategoryPriority::Important).InitiallyCollapsed(true);
		auto& Advanced = Layout.EditCategory("FurAdvanced", LOCTEXT("Advanced", "Fur Advanced"), ECategoryPriority::Important);
		Advanced.InitiallyCollapsed(true);
		Advanced.AddProperty(GET_MEMBER_NAME_CHECKED(UVrmMeshRedrawComponent, ExcludeSlots), UVrmMeshRedrawComponent::StaticClass());

		// Older assets can have independent gates or zero reference values. Allow
		// those controls to be restored without changing the asset on load.
		TArray<TWeakObjectPtr<UObject>> Objects;
		Layout.GetObjectsBeingCustomized(Objects);
		for (const auto& Object : Objects)
		{
			const auto* Fur = Cast<UVrmFurComponent>(Object.Get());
			if (Fur && (!Fur->bEnableFin || !Fur->bEnableFuzz || !Fur->bEnableUndercoat ||
				Fur->UndercoatDensity == 0.f || Fur->UndercoatLength == 0.f ||
				Fur->WindStrength == 0.f || Fur->SceneWindScale == 0.f))
			{
				Layout.EditCategory("FurTuning", LOCTEXT("Legacy", "Legacy Fur Overrides")).InitiallyCollapsed(true);
				return;
			}
		}
		Layout.HideCategory("FurTuning");
	}
};

class FVRM4UEditorModule : public FDefaultModuleImpl
{
public:
	virtual void StartupModule() override
	{
		auto& Editor = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
		Editor.RegisterCustomClassLayout(UVrmFurComponent::StaticClass()->GetFName(),
			FOnGetDetailCustomizationInstance::CreateStatic(&FVrmFurDetails::MakeInstance));
	}

	virtual void ShutdownModule() override
	{
		if (auto* Editor = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
		{
			Editor->UnregisterCustomClassLayout(TEXT("VrmFurComponent"));
		}
	}
};

//////////////////////////////////////////////////////////////////////////

IMPLEMENT_MODULE(FVRM4UEditorModule, VRM4UEditor);

//////////////////////////////////////////////////////////////////////////

#undef LOCTEXT_NAMESPACE
