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

	static UMaterialInstanceDynamic* PrepareInstance(UMaterialInterface* Template, UObject* Outer,
		UMaterialInstanceDynamic* Existing, bool bReloadParameters)
	{
		// A MID cannot be the parent of another MID. Keep the supplied instance untouched.
		auto* Dynamic = Cast<UMaterialInstanceDynamic>(Template);
		UMaterialInterface* Parent = Dynamic ? Dynamic->Parent.Get() : Template;
		if (!Parent) return nullptr;
		if (Existing && Existing != Dynamic && Existing->Parent == Parent)
		{
			if (!bReloadParameters) return Existing;
			// Reset before reapplying additive depth offsets or reverting imported styles.
			if (Dynamic) Existing->CopyParameterOverrides(Dynamic);
			else Existing->ClearParameterValues();
			return Existing;
		}
		auto* Instance = UMaterialInstanceDynamic::Create(Parent, Outer);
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

UMaterialInterface* UVrmMeshOutlineComponent::GetSlotDefault(int32 Slot, UMaterialInterface* SourceMaterial) const
{
	return OutlineInstances.IsValidIndex(Slot) ? OutlineInstances[Slot].Get() : nullptr;
}

void UVrmMeshOutlineComponent::SetMaterial(int32 ElementIndex, UMaterialInterface* Material)
{
	// A new assignment can follow EmptyOverrideMaterials before the end-of-frame sync.
	const bool bBulkCleared = bSkippedOverrides && GetNumOverrideMaterials() == 0;
	const bool bRemoved = !Material && UMeshComponent::GetMaterial(ElementIndex);
	Super::SetMaterial(ElementIndex, Material);
	if (bBulkCleared || bRemoved)
	{
		UpdateOutlineInstances();
	}
	else if (Material && OutlineInstances.IsValidIndex(ElementIndex))
	{
		OutlineInstances[ElementIndex] = nullptr;
		bSkippedOverrides = true;
	}
}

void UVrmMeshOutlineComponent::SyncSource(UWorld* World)
{
	Super::SyncSource(World);
	// UMeshComponent::EmptyOverrideMaterials clears all entries without calling SetMaterial.
	if (bSkippedOverrides && World == GetWorld() && IsRegistered() && GetNumOverrideMaterials() == 0)
	{
		RefreshSlotFilter();
	}
}

void UVrmMeshOutlineComponent::RefreshRedraw()
{
	UpdateOutlineInstances(/*bReloadParameters=*/true);
	Super::RefreshRedraw();
}

void UVrmMeshOutlineComponent::RefreshSlotFilter()
{
	UpdateOutlineInstances();
	Super::RefreshSlotFilter();
}

void UVrmMeshOutlineComponent::UpdateOutlineInstances(bool bReloadParameters)
{
	bSkippedOverrides = false;
	USkinnedMeshComponent* Source = IsRegistered() ? GetReadySourceMesh() : nullptr;
	USkeletalMesh* Mesh = Source ? Cast<USkeletalMesh>(Source->GetSkinnedAsset()) : nullptr;
	if (!Mesh || MaterialMode == EVrmMeshRedrawMaterialMode::OverridesOnly)
	{
		OutlineInstances.Reset();
		return;
	}

	const bool bCommon = MaterialMode == EVrmMeshRedrawMaterialMode::Common;
	const auto& Slots = Mesh->GetMaterials();
	const UVrmAssetListObject* List = nullptr;
	if (!bCommon)
	{
		List = VrmAssetList ? VrmAssetList.Get() : VRMUtil::GetAssetListObject(Mesh);
		// A partial import can shift slot indices. Never apply an outline to the wrong section.
		if (!List || List->OutlineMaterials.Num() != Slots.Num())
		{
			OutlineInstances.Reset();
			return;
		}
	}

	const bool bShare = bCommon && bUseSameMaterial;
	if (bShare != bInstancesShared)
	{
		OutlineInstances.Reset();
		bInstancesShared = bShare;
	}
	OutlineInstances.SetNum(Slots.Num());
	UMaterialInstanceDynamic* PreviousShared = nullptr;
	if (bShare)
	{
		// The first enabled slot may have changed since the previous filter.
		for (UMaterialInstanceDynamic* Instance : OutlineInstances)
		{
			if (Instance)
			{
				PreviousShared = Instance;
				break;
			}
		}
	}
	UMaterialInstanceDynamic* Shared = nullptr;
	for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
	{
		auto& Instance = OutlineInstances[Slot];
		if (UMeshComponent::GetMaterial(Slot))
		{
			Instance = nullptr;
			bSkippedOverrides = true;
			continue;
		}
		UMaterialInterface* Template = bCommon ? CommonMaterial.Get() : List->OutlineMaterials[Slot];
		UMaterialInterface* SourceMaterial = Source->GetMaterial(Slot);
		if (!ShouldDrawSlot(Slot, Slots[Slot].MaterialSlotName, SourceMaterial, Template))
		{
			Instance = nullptr;
			continue;
		}
		if (Shared)
		{
			Instance = Shared;
			continue;
		}
		UMaterialInstanceDynamic* Previous = bShare ? PreviousShared : Instance.Get();
		Instance = VrmMeshOutline::PrepareInstance(Template, this, Previous, bReloadParameters);
		if (!Instance) continue;
		if (bShare) Shared = Instance.Get();
		if (!bReloadParameters && Instance == Previous) continue;
		if (!bShare) VrmMeshOutline::ApplyDepthOffset(*Instance, SourceMaterial);
		ApplyStyle(*Instance);
	}
}

void UVrmMeshOutlineComponent::ApplyStyle(UMaterialInstanceDynamic& Instance) const
{
	if (MaterialMode != EVrmMeshRedrawMaterialMode::Common && !bOverrideOutlineStyle) return;
	Instance.SetScalarParameterValue(VrmMeshOutline::Width, OutlineWidth);
	Instance.SetVectorParameterValue(VrmMeshOutline::Color, OutlineColor);
	Instance.SetScalarParameterValue(VrmMeshOutline::Fade, OutlineFadeDistance);
}

void UVrmMeshOutlineComponent::UpdateStyle()
{
	for (UMaterialInstanceDynamic* Instance : OutlineInstances)
	{
		if (!Instance) continue;
		ApplyStyle(*Instance);
		if (MaterialMode == EVrmMeshRedrawMaterialMode::Common && bUseSameMaterial) break;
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
	RefreshSlotFilter();
}
