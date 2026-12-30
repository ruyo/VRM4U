// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshOutlineComponent.h"

#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "VrmAssetListObject.h"
#include "VrmUtil.h"

namespace VrmMeshOutline
{
	static const FName Width(TEXT("mtoon_OutlineWidth"));
	static const FName Color(TEXT("mtoon_OutlineColor"));
	static const FName Fade(TEXT("OutlineFadeDistance"));

	static UMaterialInstanceDynamic* MakeInstance(UMaterialInterface* Template, UObject* Outer)
	{
		// A MID cannot be the parent of another MID. Keep the supplied instance untouched.
		auto* Dynamic = Cast<UMaterialInstanceDynamic>(Template);
		if (Dynamic && !Dynamic->Parent) return nullptr;
		auto* Instance = UMaterialInstanceDynamic::Create(Dynamic ? Dynamic->Parent.Get() : Template, Outer);
		if (Instance && Dynamic) Instance->CopyParameterOverrides(Dynamic);
		return Instance;
	}

	static void ApplyDepthOffset(UMaterialInstanceDynamic& Instance, UMaterialInterface* Source)
	{
		if (!Source) return;
		static const FName Offset(TEXT("ZOffset"));
		static const FName Scale(TEXT("ZOffsetScale_Depth"));
		static const FName Mask(TEXT("ZOffsetMaskTexture"));
		float SourceOffset = 0.f;
		float DepthScale = 0.f;
		float OutlineOffset = 0.f;
		if (Source->GetScalarParameterValue(Offset, SourceOffset) &&
			Source->GetScalarParameterValue(Scale, DepthScale) &&
			Instance.GetScalarParameterValue(Offset, OutlineOffset))
		{
			Instance.SetScalarParameterValue(Offset, OutlineOffset + SourceOffset * DepthScale);
		}
		UTexture* Texture = nullptr;
		if (Source->GetTextureParameterValue(Mask, Texture) && Texture)
		{
			Instance.SetTextureParameterValue(Mask, Texture);
		}
	}
}

void UVrmMeshOutlineComponent::UseBuiltinOutline()
{
	if (UMaterialInterface* Material = BuiltinOutline.LoadSynchronous())
	{
		Modify();
		CommonMaterial = Material;
		MaterialMode = EVrmMeshRedrawMaterialMode::Common;
		RefreshRedraw();
	}
}

void UVrmMeshOutlineComponent::OnUnregister()
{
	Super::OnUnregister();
	OutlineInstances.Reset();
}

bool UVrmMeshOutlineComponent::IsSlotEnabled(int32 Slot, FName Name) const
{
	return Super::IsSlotEnabled(Slot, Name) && !NoOutlineList.Contains(Slot);
}

UMaterialInterface* UVrmMeshOutlineComponent::GetMaterial(int32 ElementIndex) const
{
	if (ElementIndex < 0 || ElementIndex >= GetNumMaterials()) return nullptr;
	// Explicit SetMaterial assignments are final and remain separate from transient outline MIDs.
	if (UMaterialInterface* Override = UMeshComponent::GetMaterial(ElementIndex)) return Override;
	return OutlineInstances.IsValidIndex(ElementIndex) ? OutlineInstances[ElementIndex].Get() : nullptr;
}

void UVrmMeshOutlineComponent::RefreshRedraw()
{
	Super::RefreshRedraw();
	OutlineInstances.Reset();
	if (!IsRegistered() || !GetNumMaterials() || MaterialMode == EVrmMeshRedrawMaterialMode::OverridesOnly) return;

	USkinnedMeshComponent* Source = GetSourceMesh();
	USkeletalMesh* Mesh = Cast<USkeletalMesh>(Source->GetSkinnedAsset());
	if (!Mesh) return;

	const bool bCommon = MaterialMode == EVrmMeshRedrawMaterialMode::Common;
	const auto& Slots = Mesh->GetMaterials();
	const UVrmAssetListObject* List = nullptr;
	if (!bCommon)
	{
		List = VrmAssetList ? VrmAssetList.Get() : VRMUtil::GetAssetListObject(Mesh);
		// A partial import can shift slot indices. Never apply an outline to the wrong section.
		if (!List || List->OutlineMaterials.Num() != Slots.Num()) return;
	}

	const bool bShare = bCommon && bUseSameMaterial;
	UMaterialInstanceDynamic* Shared = nullptr;
	OutlineInstances.SetNum(Slots.Num());
	for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
	{
		if (!IsSlotEnabled(Slot, Slots[Slot].MaterialSlotName)) continue;
		UMaterialInterface* Template = bCommon ? CommonMaterial.Get() : List->OutlineMaterials[Slot];
		UMaterialInterface* SourceMaterial = Source->GetMaterial(Slot);
		if (!Template || IsVrmNone(Template) || IsVrmNone(SourceMaterial)) continue;

		auto* Instance = Shared ? Shared : VrmMeshOutline::MakeInstance(Template, this);
		if (!Instance) continue;
		if (bShare) Shared = Instance;
		else VrmMeshOutline::ApplyDepthOffset(*Instance, SourceMaterial);
		OutlineInstances[Slot] = Instance;
	}
	UpdateStyle();
}

void UVrmMeshOutlineComponent::UpdateStyle()
{
	const bool bCommon = MaterialMode == EVrmMeshRedrawMaterialMode::Common;
	if (!bCommon && !bOverrideOutlineStyle) return;
	for (UMaterialInstanceDynamic* Instance : OutlineInstances)
	{
		if (!Instance) continue;
		Instance->SetScalarParameterValue(VrmMeshOutline::Width, OutlineWidth);
		Instance->SetVectorParameterValue(VrmMeshOutline::Color, OutlineColor);
		Instance->SetScalarParameterValue(VrmMeshOutline::Fade, OutlineFadeDistance);
		if (bCommon && bUseSameMaterial) break;
	}
}

void UVrmMeshOutlineComponent::SetOutlineAssetList(UVrmAssetListObject* AssetList)
{
	if (VrmAssetList == AssetList) return;
	VrmAssetList = AssetList;
	RefreshRedraw();
}

void UVrmMeshOutlineComponent::SetOverrideOutlineStyle(bool bOverride)
{
	if (bOverrideOutlineStyle == bOverride) return;
	bOverrideOutlineStyle = bOverride;
	RefreshRedraw();
}

void UVrmMeshOutlineComponent::SetOutlineWidth(float Width)
{
	OutlineWidth = FMath::Max(0.f, Width);
	UpdateStyle();
}

void UVrmMeshOutlineComponent::SetOutlineColor(FLinearColor Color)
{
	OutlineColor = Color;
	UpdateStyle();
}

void UVrmMeshOutlineComponent::SetOutlineFadeDistance(float Distance)
{
	OutlineFadeDistance = FMath::Max(0.f, Distance);
	UpdateStyle();
}

void UVrmMeshOutlineComponent::SetUseSameMaterial(bool bSame)
{
	if (bUseSameMaterial == bSame) return;
	bUseSameMaterial = bSame;
	RefreshRedraw();
}

void UVrmMeshOutlineComponent::SetNoOutlineList(const TArray<int32>& Indices)
{
	if (NoOutlineList == Indices) return;
	NoOutlineList = Indices;
	RefreshRedraw();
}
