// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshShadowCaptureComponent.h"
#include "VrmMeshShadowCaptureRenderer.h"
#include "VrmShadowAtlas.h"
#include "Components/SkinnedMeshComponent.h"
#include "Debug/DebugDrawService.h"
#include "DrawDebugHelpers.h"
#include "Engine/Canvas.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "SceneViewExtension.h"
#include "SceneInterface.h"
#include "TextureResource.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "Engine/SkeletalMesh.h"
#include "RHITextureReference.h"

class FVrmMeshShadowCaptureExtension final : public FWorldSceneViewExtension
{
	struct FEntry
	{
		TWeakObjectPtr<UVrmMeshShadowCaptureComponent> Component;
		TWeakObjectPtr<USkinnedMeshComponent> LastMesh;
		TSharedPtr<TAtomic<bool>, ESPMode::ThreadSafe> Retry = MakeShared<TAtomic<bool>, ESPMode::ThreadSafe>(false);
	};
	TArray<FEntry> Entries;
	// Only touched by render commands. Never hold a component, scene proxy or vertex buffer across frames.
	TMap<uint32, VrmMeshShadowCapture::FRequest> Pending;

	static auto& Registry()
	{
		static TMap<TWeakObjectPtr<UWorld>, TWeakPtr<FVrmMeshShadowCaptureExtension, ESPMode::ThreadSafe>> Extensions;
		return Extensions;
	}

	static USkinnedMeshComponent* FindMeshAncestor(const USceneComponent& Component)
	{
		for (auto* Parent = Component.GetAttachParent(); IsValid(Parent); Parent = Parent->GetAttachParent())
		{
			if (auto* Mesh = Cast<USkinnedMeshComponent>(Parent))
				return Mesh;
		}
		return nullptr;
	}

	static void GatherSlots(USkinnedMeshComponent* Parent, const UVrmMeshShadowCaptureComponent& Component, VrmMeshShadowCapture::FRequest& Request)
	{
		USkinnedAsset* Asset = Parent->GetSkinnedAsset();
		if (!Asset) return;
		if (Asset->IsCompiling())
		{
			Request.Retry->Store(true);
			return;
		}
		Request.bMaterialPass = Component.MaterialMode == EVrmMeshShadowCaptureMaterialMode::ParentMaterials || Component.ShadowMaterial != nullptr;
		const int32 Count = Parent->GetNumMaterials();
		const TArray<FName> Names = Parent->GetMaterialSlotNames();
		for (int32 Slot = 0; Slot < Count; ++Slot)
		{
			if (!Component.MaterialSlots.IsEmpty() && (!Names.IsValidIndex(Slot) || !Component.MaterialSlots.Contains(Names[Slot])))
				continue;

			auto& Mask = Request.Slots.Add(Slot);
			UMaterialInterface* Material = Parent->GetMaterial(Slot);
			if (Request.bMaterialPass)
			{
				if (Component.MaterialMode == EVrmMeshShadowCaptureMaterialMode::Dedicated)
					Material = Component.ShadowMaterial;
				if (Material)
					Request.Materials.Add(Slot, Material->GetRenderProxy());
				continue;
			}
			if (Component.bUseOpacityMask && Material && !Component.MaskTextureParameter.IsNone())
			{
				UTexture* Texture = nullptr;
				Material->GetTextureParameterValue(Component.MaskTextureParameter, Texture);
				if (UTexture2D* Image = Cast<UTexture2D>(Texture))
					Mask = Image->TextureReference.TextureReferenceRHI;
			}
		}
		Request.Remap.SetNum(Asset->GetLODNum());
		for (int32 LOD = 0; LOD < Request.Remap.Num(); ++LOD)
		{
			if (const FSkeletalMeshLODInfo* Info = Asset->GetLODInfo(LOD))
			{
				for (int32 Slot : Info->LODMaterialMap)
					Request.Remap[LOD].Add(Asset->IsValidMaterialIndex(Slot) ? Slot : INDEX_NONE);
			}
		}
	}

public:
	FVrmMeshShadowCaptureExtension(const FAutoRegister& AutoReg, UWorld* World) : FWorldSceneViewExtension(AutoReg, World) {}

	static TSharedPtr<FVrmMeshShadowCaptureExtension, ESPMode::ThreadSafe> Add(UVrmMeshShadowCaptureComponent* Component)
	{
		auto& Weak = Registry().FindOrAdd(Component->GetWorld());
		auto Shared = Weak.Pin();
		if (!Shared)
		{
			Shared = FSceneViewExtensions::NewExtension<FVrmMeshShadowCaptureExtension>(Component->GetWorld());
			Weak = Shared;
		}
		Shared->Entries.AddDefaulted_GetRef().Component = Component;
		return Shared;
	}

	void Remove(UVrmMeshShadowCaptureComponent* Component)
	{
		Entries.RemoveAll([Component](const FEntry& Entry){ return !Entry.Component.IsValid() || Entry.Component == Component; });
		if (Entries.IsEmpty()) Registry().Remove(Component->GetWorld());
		ENQUEUE_RENDER_COMMAND(VrmRemoveMeshShadowCapture)([Self = Component->Extension, Id = Component->GetUniqueID()](FRHICommandListImmediate&)
		{
			Self->Pending.Remove(Id);
		});
	}

	virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override
	{
		if (!Family.Scene || Family.Views.IsEmpty() || Family.EngineShowFlags.HitProxies) return;
		for (FEntry& Entry : Entries)
		{
			auto* C = Entry.Component.Get();
			if (!C || !C->IsRegistered() || !C->EnsureTargets()) continue;
			auto* Parent = FindMeshAncestor(*C);
			const bool bValid = C->bEnabled && C->IsVisible() && IsValid(Parent) && Parent->IsRegistered() &&
				Parent->IsVisible() && C->FarPlane > C->NearPlane && C->OrthoWidth > 0;
			const bool bRetry = Entry.Retry->Exchange(false);
			// Reparenting an intermediate component does not notify the capture itself.
			const bool bForce = C->bRequested || Entry.LastMesh.Get() != Parent || (bRetry && !C->bCaptureEveryFrame);
			if (!bForce)
			{
				if (!bValid && !C->bHasCapture) continue;
				if (bValid && C->bHasCapture && (!C->bCaptureEveryFrame || C->LastFrame == GFrameCounter)) continue;
				if (bValid && C->bHasCapture && !C->bUpdateWhenNotRendered && !Parent->WasRecentlyRendered()) continue;
			}

			VrmMeshShadowCapture::FRequest Request;
			if (bValid)
			{
				Request.Parent = Parent->GetPrimitiveSceneId();
				Request.Projector = C->GetComponentTransform();
				Request.Width = C->OrthoWidth;
				Request.Near = C->NearPlane;
				Request.Far = C->FarPlane;
				Request.Threshold = FMath::Clamp(C->MaskThreshold, 0.f, 1.f);
				Request.Quality = FMath::Clamp(C->PCFQuality, 1, 4);
				Request.Retry = Entry.Retry;
				GatherSlots(Parent, *C, Request);
			}
			auto* Depth = C->ShadowDepth->GameThread_GetRenderTargetResource();
			auto* Meta = C->ShadowProjectionData->GameThread_GetRenderTargetResource();
			if (!Depth || !Meta) continue;
			Entry.LastMesh = Parent;
			C->bHasCapture = bValid;
			C->bRequested = false;
			C->LastFrame = GFrameCounter;
			ENQUEUE_RENDER_COMMAND(VrmQueueMeshShadowCapture)([Self = C->Extension, Id = C->GetUniqueID(), Depth, Meta, Request = MoveTemp(Request)](FRHICommandListImmediate&) mutable
			{
				Request.Depth = Depth->GetRenderTargetTexture();
				Request.Metadata = Meta->GetRenderTargetTexture();
				Self->Pending.Add(Id, MoveTemp(Request));
			});
		}
	}

	virtual void PreRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family) override
	{
		View = Family.Views.IsEmpty() ? nullptr : Family.Views[0];
	}

	virtual void PreRenderBasePass_RenderThread(FRDGBuilder& Graph, bool) override
	{
		if (!View) return;
		for (const auto& Pair : Pending)
			VrmMeshShadowCapture::Render(Graph, *View, Pair.Value);
		Pending.Reset();
	}

	virtual void PostRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family) override
	{
		// A depth-only family may have skipped the base pass. Never retain its material proxies.
		for (const auto& Pair : Pending)
			if (Pair.Value.Retry) Pair.Value.Retry->Store(true);
		Pending.Reset();
		View = nullptr;
	}

private:
	const FSceneView* View = nullptr;
};
#endif

UVrmMeshShadowCaptureComponent::UVrmMeshShadowCaptureComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	bTickInEditor = true;
}

void UVrmMeshShadowCaptureComponent::OnRegister()
{
	Super::OnRegister();
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	if (!FApp::CanEverRender() || GUsingNullRHI || !GetWorld() || !GetWorld()->Scene ||
		GetWorld()->Scene->GetFeatureLevel() < ERHIFeatureLevel::SM5) return;
	bRequested = true;
	EnsureTargets();
	Extension = FVrmMeshShadowCaptureExtension::Add(this);
#if ENABLE_DRAW_DEBUG
	PreviewHandle = UDebugDrawService::Register(TEXT("Game"), FDebugDrawDelegate::CreateUObject(this, &UVrmMeshShadowCaptureComponent::DrawPreview));
#endif
#endif
}

void UVrmMeshShadowCaptureComponent::OnUnregister()
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	if (Extension)
	{
		Extension->Remove(this);
		Extension.Reset();
	}
#if ENABLE_DRAW_DEBUG
	if (PreviewHandle.IsValid())
	{
		UDebugDrawService::Unregister(PreviewHandle);
		PreviewHandle.Reset();
	}
#endif
#endif
	Super::OnUnregister();
}

void UVrmMeshShadowCaptureComponent::OnAttachmentChanged()
{
	Super::OnAttachmentChanged();
	bRequested = true;
}

void UVrmMeshShadowCaptureComponent::CaptureShadow()
{
	bRequested = true;
}

bool UVrmMeshShadowCaptureComponent::EnsureTargets()
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	if (RT_ShadowDepth && RT_ShadowDepth == RT_ShadowProjectionData) return false;
	auto Prepare = [this](UTextureRenderTarget2D* Assigned, TObjectPtr<UTextureRenderTarget2D>& Owned,
		TObjectPtr<UTextureRenderTarget2D>& Output, int32 X, int32 Y, EPixelFormat Format)
	{
		if (!Assigned && !Owned)
			Owned = NewObject<UTextureRenderTarget2D>(this, NAME_None, RF_Transient);
		auto* Target = Assigned ? Assigned : Owned.Get();
		if (Output != Target) bRequested = true;
		Output = Target;
		if (Target->SizeX != X || Target->SizeY != Y || Target->GetFormat() != Format || Target->IsSRGB() || !Target->GetResource())
		{
			Target->ClearColor = FLinearColor::Black;
			Target->InitCustomFormat(X, Y, Format, true);
			Target->UpdateResourceImmediate(true);
			bRequested = true;
		}
	};
	const int32 Size = FMath::Clamp(Resolution, 16, 4096);
	Prepare(RT_ShadowDepth, AutoDepth, ShadowDepth, Size, Size, PF_R32_FLOAT);
	Prepare(RT_ShadowProjectionData, AutoProjection, ShadowProjectionData, VrmShadowAtlas::Columns, VrmShadowAtlas::MaxTiles, PF_A32B32G32R32F);
	return true;
#else
	return false;
#endif
}

bool UVrmMeshShadowCaptureComponent::ApplyToMaterial(UMaterialInstanceDynamic* Material, FName DepthParameter, FName ProjectionParameter)
{
	if (!Material || !Extension || DepthParameter.IsNone() || ProjectionParameter.IsNone() || DepthParameter == ProjectionParameter || !EnsureTargets())
		return false;
	Material->SetTextureParameterValue(DepthParameter, ShadowDepth);
	Material->SetTextureParameterValue(ProjectionParameter, ShadowProjectionData);
	return true;
}

void UVrmMeshShadowCaptureComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
	Super::TickComponent(DeltaTime, TickType, TickFunction);
#if ENABLE_DRAW_DEBUG
	if (bEnabled && bDrawFrustum)
	{
		const FVector Center = GetComponentLocation() + GetForwardVector() * ((NearPlane + FarPlane) * 0.5);
		const FVector Extent(FMath::Abs(FarPlane - NearPlane) * 0.5, OrthoWidth * 0.5, OrthoWidth * 0.5);
		DrawDebugBox(GetWorld(), Center, Extent, GetComponentQuat(), FColor::Cyan);
		DrawDebugDirectionalArrow(GetWorld(), Center - GetForwardVector() * Extent.X, Center + GetForwardVector() * Extent.X, 4.f, FColor::Yellow);
	}
#endif
}

void UVrmMeshShadowCaptureComponent::DrawPreview(UCanvas* Canvas, APlayerController* Controller)
{
#if ENABLE_DRAW_DEBUG
	if (bPreviewShadowDepth && bEnabled && ShadowDepth && Canvas && Canvas->SceneView &&
		Canvas->SceneView->Family && Canvas->SceneView->Family->Scene == GetWorld()->Scene)
		Canvas->K2_DrawTexture(ShadowDepth, FVector2D(16,16), FVector2D(192,192), FVector2D::ZeroVector,
			FVector2D(1,1), FLinearColor::White, BLEND_Opaque);
#endif
}
