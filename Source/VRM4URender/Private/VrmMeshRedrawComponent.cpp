// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshRedrawComponent.h"

#include "Components/SkinnedMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/World.h"
#include "Materials/Material.h"
#include "UObject/Package.h"

UVrmMeshRedrawComponent::UVrmMeshRedrawComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	SetCastShadow(false);
	SetRenderInDepthPass(false);
	SetVisibleInRayTracing(false);
	bUseAsOccluder = false;
	bUseAttachParentBound = true;
	// Derive local bounds from the final world bounds, including the empty-pivot fallback.
	bComputeFastLocalBounds = true;
}

USkinnedMeshComponent* UVrmMeshRedrawComponent::GetSourceMesh() const
{
	for (USceneComponent* Node = GetAttachParent(); IsValid(Node); Node = Node->GetAttachParent())
	{
		if (USkinnedMeshComponent* Source = Cast<USkinnedMeshComponent>(Node))
		{
			return Source;
		}
	}
	return nullptr;
}

USkinnedMeshComponent* UVrmMeshRedrawComponent::GetReadySourceMesh() const
{
	USkinnedMeshComponent* Source = GetSourceMesh();
	const USkinnedAsset* Asset = Source ? Source->GetSkinnedAsset() : nullptr;
	return Asset && !Asset->IsCompiling() ? Source : nullptr;
}

void UVrmMeshRedrawComponent::OnRegister()
{
	Super::OnRegister();
	SyncSource(GetWorld());
	FWorldDelegates::OnWorldPreSendAllEndOfFrameUpdates.AddUObject(this, &ThisClass::SyncSource);
}

void UVrmMeshRedrawComponent::OnUnregister()
{
	FWorldDelegates::OnWorldPreSendAllEndOfFrameUpdates.RemoveAll(this);
	LastSource.Reset();
	LastAsset.Reset();
	Super::OnUnregister();
}

void UVrmMeshRedrawComponent::OnAttachmentChanged()
{
	Super::OnAttachmentChanged();
	RefreshRedraw();
}

void UVrmMeshRedrawComponent::SyncSource(UWorld* World)
{
	if (World != GetWorld() || !IsRegistered()) return;

	// Mesh swaps can recreate the source immediately or defer the change until end of frame.
	USkinnedMeshComponent* Source = GetSourceMesh();
	USkinnedAsset* Asset = Source ? Source->GetSkinnedAsset() : nullptr;
	const bool bCompiling = Asset && Asset->IsCompiling();
	if (LastSource != Source || LastAsset != Asset || bCompiling != bWaitingForAsset)
	{
		LastSource = Source;
		LastAsset = Asset;
		bWaitingForAsset = bCompiling;
		RefreshRedraw();
	}
	else if (Source && Source->IsRenderStateDirty())
	{
		// Preserve generated materials when only the parent's rendering state changes.
		MarkRenderStateDirty();
	}
	// Bone motion can change bounds without a transform update. UE calls UpdateBounds
	// when sending the render transform, so only request an update when needed.
	const USceneComponent* Parent = GetAttachParent();
	const USceneComponent* BoundsSource = bUseAttachParentBound && Parent && Parent->GetBounds().SphereRadius > 0
		? Parent : Source;
	if (BoundsSource && AdjustRedrawBounds(BoundsSource->GetBounds()) != GetBounds())
	{
		MarkRenderTransformDirty();
	}
}

void UVrmMeshRedrawComponent::RefreshRedraw()
{
	MarkRenderStateDirty();
}

void UVrmMeshRedrawComponent::SetMaterialMode(EVrmMeshRedrawMaterialMode Mode)
{
	if (MaterialMode == Mode) return;
	MaterialMode = Mode;
	RefreshRedraw();
}

void UVrmMeshRedrawComponent::SetCommonMaterial(UMaterialInterface* Material)
{
	if (CommonMaterial == Material) return;
	CommonMaterial = Material;
	RefreshRedraw();
}

void UVrmMeshRedrawComponent::SetSlotFilter(const TArray<FName>& Included, const TArray<FName>& Excluded)
{
	if (MaterialSlots == Included && ExcludeSlots == Excluded) return;
	MaterialSlots = Included;
	ExcludeSlots = Excluded;
	RefreshSlotFilter();
}

void UVrmMeshRedrawComponent::RefreshSlotFilter()
{
	MarkRenderStateDirty();
}

bool UVrmMeshRedrawComponent::IsVrmNone(const UMaterialInterface* Material)
{
	if (!Material) return false;
	static const FName NonePackage(TEXT("/VRM4U/MaterialUtil/MToonUtil/M_VrmNone"));
	const UMaterial* Base = Material->GetMaterial_Concurrent();
	return Base && Base->GetOutermost()->GetFName() == NonePackage;
}

bool UVrmMeshRedrawComponent::IsSlotEnabled(int32 Slot, FName Name) const
{
	return (MaterialSlots.IsEmpty() || MaterialSlots.Contains(Name)) && !ExcludeSlots.Contains(Name);
}

bool UVrmMeshRedrawComponent::ShouldDrawSlot(int32 Slot, FName Name, UMaterialInterface* SourceMaterial, UMaterialInterface* Material) const
{
	return Material && IsSlotEnabled(Slot, Name) && !IsVrmNone(Material) &&
		(SourceMaterial == Material || !IsVrmNone(SourceMaterial));
}

int32 UVrmMeshRedrawComponent::GetNumMaterials() const
{
	const USkinnedMeshComponent* Source = GetReadySourceMesh();
	return Source ? Source->GetNumMaterials() : 0;
}

UMaterialInterface* UVrmMeshRedrawComponent::GetMaterial(int32 ElementIndex) const
{
	const USkinnedMeshComponent* Source = GetReadySourceMesh();
	if (!Source || ElementIndex < 0 || ElementIndex >= Source->GetNumMaterials()) return nullptr;
	return ResolveMaterial(ElementIndex, MaterialMode == EVrmMeshRedrawMaterialMode::Parent ? Source->GetMaterial(ElementIndex) : nullptr);
}

UMaterialInterface* UVrmMeshRedrawComponent::ResolveMaterial(int32 Slot, UMaterialInterface* SourceMaterial) const
{
	if (UMaterialInterface* Override = Super::GetMaterial(Slot)) return Override;
	return GetSlotDefault(Slot, SourceMaterial);
}

UMaterialInterface* UVrmMeshRedrawComponent::GetSlotDefault(int32 Slot, UMaterialInterface* SourceMaterial) const
{
	switch (MaterialMode)
	{
	case EVrmMeshRedrawMaterialMode::Parent:
		return SourceMaterial;
	case EVrmMeshRedrawMaterialMode::Common:
		return CommonMaterial;
	default:
		return nullptr;
	}
}

int32 UVrmMeshRedrawComponent::GetMaterialIndex(FName MaterialSlotName) const
{
	const USkinnedMeshComponent* Source = GetReadySourceMesh();
	return Source ? Source->GetMaterialIndex(MaterialSlotName) : INDEX_NONE;
}

TArray<FName> UVrmMeshRedrawComponent::GetMaterialSlotNames() const
{
	const USkinnedMeshComponent* Source = GetReadySourceMesh();
	return Source ? Source->GetMaterialSlotNames() : TArray<FName>();
}

bool UVrmMeshRedrawComponent::IsMaterialSlotNameValid(FName MaterialSlotName) const
{
	return GetMaterialIndex(MaterialSlotName) != INDEX_NONE;
}

FMatrix UVrmMeshRedrawComponent::GetRenderMatrix() const
{
	const USkinnedMeshComponent* Source = GetSourceMesh();
	return Source ? Source->GetRenderMatrix() : Super::GetRenderMatrix();
}

void UVrmMeshRedrawComponent::UpdateBounds()
{
	Super::UpdateBounds();
	// UE copies the attach parent's world bounds directly, bypassing CalcBounds.
	if (bUseAttachParentBound && GetAttachParent())
	{
		// A plain scene component used as a grouping pivot has no spatial extent.
		if (GetBounds().SphereRadius == 0)
		{
			if (const USkinnedMeshComponent* Source = GetSourceMesh())
			{
				Bounds = Source->GetBounds();
			}
		}
		Bounds = AdjustRedrawBounds(GetBounds());
	}
}

FBoxSphereBounds UVrmMeshRedrawComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	const USkinnedMeshComponent* Source = GetSourceMesh();
	if (!Source) return Super::CalcBounds(LocalToWorld);
	const FBoxSphereBounds WorldBounds = AdjustRedrawBounds(Source->GetBounds());
	if (LocalToWorld.Equals(GetComponentTransform())) return WorldBounds;
	return WorldBounds.TransformBy(GetComponentTransform().ToInverseMatrixWithScale() * LocalToWorld.ToMatrixWithScale());
}
