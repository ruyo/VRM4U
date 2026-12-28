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
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "SceneInterface.h"
#include "TextureResource.h"

#if !UE_VERSION_OLDER_THAN(5, 4, 0)
#include "VrmLightDirectionComponent.h"
#if VRM_MESH_SHADOW_GPU_LIGHT
#include "VrmLightDirectionSample.h"
#endif
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "RHITextureReference.h"

namespace VrmMeshShadowCapture
{
#if WITH_DEV_AUTOMATION_TESTS
static int32 LayoutBuildCount = 0;
int32 GetLayoutBuildCount() { return LayoutBuildCount; }
#endif

// Keep only structural data between frames. Slot names and remaps can change
// in-place on reimport, even when the asset and the counts stay the same.
struct FSlotCache
{
	TWeakObjectPtr<USkinnedAsset> Asset;
	TArray<FName> Filter;
	TArray<FName> Names;
	TSharedPtr<const FSlotLayout, ESPMode::ThreadSafe> Layout;

	bool Matches(const USkinnedAsset& Mesh, const TArray<FName>& Slots) const
	{
		if (!Layout || Asset.Get() != &Mesh || Filter != Slots ||
			Layout->Remap.Num() != Mesh.GetLODNum()) return false;
		const auto& Materials = Mesh.GetMaterials();
		if (Layout->BindingBySlot.Num() != Materials.Num()) return false;
		if (!Filter.IsEmpty())
		{
			for (int32 Index = 0; Index < Materials.Num(); ++Index)
				if (Names[Index] != Materials[Index].MaterialSlotName) return false;
		}
		for (int32 LOD = 0; LOD < Layout->Remap.Num(); ++LOD)
		{
			const auto* Info = Mesh.GetLODInfo(LOD);
			if (Info ? Layout->Remap[LOD] != Info->LODMaterialMap : !Layout->Remap[LOD].IsEmpty())
				return false;
		}
		return true;
	}

	void Refresh(USkinnedAsset& Mesh, const TArray<FName>& Slots)
	{
		if (Matches(Mesh, Slots)) return;
#if WITH_DEV_AUTOMATION_TESTS
		++LayoutBuildCount;
#endif
		Asset = &Mesh;
		Filter = Slots;
		Names.Reset();
		auto NewLayout = MakeShared<FSlotLayout, ESPMode::ThreadSafe>();
		const auto& Materials = Mesh.GetMaterials();
		NewLayout->BindingBySlot.Init(INDEX_NONE, Materials.Num());
		for (int32 Slot = 0; Slot < Materials.Num(); ++Slot)
		{
			if (!Filter.IsEmpty())
			{
				const FName Name = Materials[Slot].MaterialSlotName;
				Names.Add(Name);
				if (!Filter.Contains(Name)) continue;
			}
			NewLayout->BindingBySlot[Slot] = NewLayout->SelectedSlots.Add(Slot);
		}
		NewLayout->Remap.SetNum(Mesh.GetLODNum());
		for (int32 LOD = 0; LOD < NewLayout->Remap.Num(); ++LOD)
			if (const auto* Info = Mesh.GetLODInfo(LOD))
				NewLayout->Remap[LOD] = Info->LODMaterialMap;
		Layout = MoveTemp(NewLayout);
	}
};

static void BuildRequest(USkinnedMeshComponent& Parent, const UVrmMeshShadowCaptureComponent& Component,
	FSlotCache& Cache, FRequest& Request)
{
	USkinnedAsset* Asset = Parent.GetSkinnedAsset();
	if (!Asset) return;
	if (Asset->IsCompiling())
	{
		Request.Retry->Store(true);
		return;
	}
	Cache.Refresh(*Asset, Component.MaterialSlots);
	Request.Layout = Cache.Layout;
	Request.Parent = Parent.GetPrimitiveSceneId();
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	Request.ParentProxy = Parent.GetSceneProxy();
	Request.MeshObject = Parent.MeshObject;
#endif
	Request.Projector = Component.GetComponentTransform();
	Request.Width = Component.OrthoWidth;
	Request.Near = Component.NearPlane;
	Request.Far = Component.FarPlane;
	Request.Threshold = FMath::Clamp(Component.MaskThreshold, 0.f, 1.f);
	Request.Quality = FMath::Clamp(Component.PCFQuality, 1, 4);
	const bool bParentMaterials = Component.MaterialMode == EVrmMeshShadowCaptureMaterialMode::ParentMaterials;
	Request.bMaterialPass = bParentMaterials || Component.ShadowMaterial != nullptr;
	const bool bReadMask = !Request.bMaterialPass && Component.bUseOpacityMask && !Component.MaskTextureParameter.IsNone();
	Request.Bindings.Reserve(Cache.Layout->SelectedSlots.Num());
	for (int32 Slot : Cache.Layout->SelectedSlots)
	{
		auto& Binding = Request.Bindings.AddDefaulted_GetRef();
		if (Request.bMaterialPass)
		{
			auto* Material = bParentMaterials ? Parent.GetMaterial(Slot) : Component.ShadowMaterial.Get();
			if (Material) Binding.Material = Material->GetRenderProxy();
		}
		else if (bReadMask)
		{
			if (auto* Material = Parent.GetMaterial(Slot))
			{
				UTexture* Texture = nullptr;
				Material->GetTextureParameterValue(Component.MaskTextureParameter, Texture);
				if (auto* Image = Cast<UTexture2D>(Texture))
					Binding.Mask = Image->TextureReference.TextureReferenceRHI;
			}
		}
	}
}
}

class FVrmMeshShadowCaptureExtension final : public FWorldSceneViewExtension
{
	struct FEntry
	{
		TWeakObjectPtr<UVrmMeshShadowCaptureComponent> Component;
		TWeakObjectPtr<USkinnedMeshComponent> LastMesh;
		VrmMeshShadowCapture::FSlotCache Slots;
		bool bAwaitingDirectLights = false;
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

#if VRM_MESH_SHADOW_GPU_LIGHT
	static const UVrmLightDirectionComponent* FindLight(const UVrmMeshShadowCaptureComponent& Capture, const USkinnedMeshComponent& Mesh)
	{
		for (const USceneComponent* Node = &Capture; Node && Node != &Mesh; Node = Node->GetAttachParent())
		{
			if (const auto* Light = Cast<UVrmLightDirectionComponent>(Node))
				return Light->IsComponentTickEnabled() ? Light : nullptr;
			// Replacing the ancestor rotation is valid only for a rigid chain.
			if (Node->IsUsingAbsoluteRotation() || Node->IsUsingAbsoluteLocation()) break;
		}
		return nullptr;
	}

	static bool BindLight(const UVrmMeshShadowCaptureComponent& Capture, const USkinnedMeshComponent& Mesh,
		VrmMeshShadowCapture::FRequest& Request)
	{
		const auto* Light = FindLight(Capture, Mesh);
		if (!Light) return false;
		const float Turn = Light->TurnFade * FMath::Clamp(Light->TurnFadeStrength, 0.f, 1.f);
		Request.ShadowFade = 1.f - (1.f - Turn) * (1.f - Light->CancellationFade) * (1.f - Light->OutOfRangeFade);
		if (!Capture.bUseGPULightDirection) return false;
		Request.Light = Light->Sample;
		Request.Pivot = Light->GetComponentLocation();
		Request.PivotRotation = Light->GetComponentQuat();
		return Request.Light && Light->LightSource == EVrmLightDirectionSource::DirectLights;
	}
#endif

public:
#if ENABLE_DRAW_DEBUG && VRM_MESH_SHADOW_GPU_LIGHT
	static void AdjustDebugProjector(const UVrmMeshShadowCaptureComponent& Capture, FVector& Origin, FQuat& Rotation)
	{
		if (!Capture.bUseGPULightDirection) return;
		const auto* Mesh = FindMeshAncestor(Capture);
		const auto* Light = Mesh ? FindLight(Capture, *Mesh) : nullptr;
		if (!Light || !Light->bSkipCPURotation || !Light->Sample) return;

		// Mirror the shader's pivot correction using the latest CPU sample, without moving the hierarchy.
		const FQuat Aim = Light->TrackedAim * Light->RotationOffset.Quaternion();
		const FQuat Delta = Aim * Light->GetComponentQuat().Inverse();
		const FVector Pivot = Light->GetComponentLocation();
		Origin = Pivot + Delta.RotateVector(Origin - Pivot);
		Rotation = Delta * Rotation;
	}
#endif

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

#if UE_VERSION_OLDER_THAN(5, 6, 0)
	virtual void SetupViewFamily(FSceneViewFamily&) override {}
	virtual void SetupView(FSceneViewFamily&, FSceneView&) override {}
#endif
	virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override
	{
		if (!Family.Scene || Family.Views.IsEmpty() || Family.EngineShowFlags.HitProxies) return;
#if VRM_MESH_SHADOW_GPU_LIGHT
		const bool bHasDirectLights = FVrmLightDirectionSample::HasDirectMeasurement(Family);
#else
		const bool bHasDirectLights = false;
#endif
		for (FEntry& Entry : Entries)
		{
			auto* C = Entry.Component.Get();
			if (!C || !C->IsRegistered() || !C->EnsureTargets()) continue;
#if ENABLE_DRAW_DEBUG
			const bool bNeedsTick = C->bEnabled && C->bDrawFrustum;
			if (C->IsComponentTickEnabled() != bNeedsTick) C->SetComponentTickEnabled(bNeedsTick);
#endif
			auto* Parent = FindMeshAncestor(*C);
			const bool bValid = C->bEnabled && C->IsVisible() && IsValid(Parent) && Parent->IsRegistered() &&
				Parent->IsVisible() && C->FarPlane > C->NearPlane && C->OrthoWidth > 0;
			const bool bRetry = Entry.Retry->Exchange(false);
			// Reparenting an intermediate component does not notify the capture itself.
			const bool bForce = C->bRequested || Entry.LastMesh.Get() != Parent || bRetry ||
				(Entry.bAwaitingDirectLights && bHasDirectLights);
			if (!bForce)
			{
				if (!bValid && !C->bHasCapture) continue;
				// Share a successful capture across views of the same frame, including MRQ tiles.
				if (bValid && C->bHasCapture && C->LastFrame == GFrameCounter) continue;
			}

			VrmMeshShadowCapture::FRequest Request;
			// A clear request also needs a retry if this family skips its base pass.
			Request.Retry = Entry.Retry;
			Entry.bAwaitingDirectLights = false;
			if (bValid)
			{
				VrmMeshShadowCapture::BuildRequest(*Parent, *C, Entry.Slots, Request);
#if VRM_MESH_SHADOW_GPU_LIGHT
				// An auxiliary capture can run before the primary view has sampled this frame's lights.
				Entry.bAwaitingDirectLights = BindLight(*C, *Parent, Request) && !bHasDirectLights;
#endif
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
		if (!View || Pending.IsEmpty()) return;
		VrmMeshShadowCapture::Render(Graph, *View, Pending);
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
	PrimaryComponentTick.bCanEverTick = ENABLE_DRAW_DEBUG;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	bTickInEditor = true;
}

void UVrmMeshShadowCaptureComponent::OnRegister()
{
	Super::OnRegister();
#if !UE_VERSION_OLDER_THAN(5, 4, 0)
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
#if !UE_VERSION_OLDER_THAN(5, 4, 0)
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
#if !UE_VERSION_OLDER_THAN(5, 4, 0)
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
		FVector Origin = GetComponentLocation();
		FQuat Rotation = GetComponentQuat();
#if VRM_MESH_SHADOW_GPU_LIGHT
		FVrmMeshShadowCaptureExtension::AdjustDebugProjector(*this, Origin, Rotation);
#endif
		const FVector Forward = Rotation.GetForwardVector();
		const FVector Center = Origin + Forward * ((NearPlane + FarPlane) * 0.5);
		const FVector Extent(FMath::Abs(FarPlane - NearPlane) * 0.5, OrthoWidth * 0.5, OrthoWidth * 0.5);
		DrawDebugBox(GetWorld(), Center, Extent, Rotation, FColor::Cyan);
		DrawDebugDirectionalArrow(GetWorld(), Center - Forward * Extent.X, Center + Forward * Extent.X, 4.f, FColor::Yellow);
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
