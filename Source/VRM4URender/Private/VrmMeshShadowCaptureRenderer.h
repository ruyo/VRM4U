#pragma once
#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 4, 0)
#define VRM_MESH_SHADOW_GPU_LIGHT (!UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0))

#include "PrimitiveComponentId.h"
#include "RenderGraphFwd.h"
#include "RHIResources.h"

class FSceneView;
class FPrimitiveSceneProxy;
class FSkeletalMeshObject;
class FMaterialRenderProxy;
struct FVrmLightDirectionSample;

namespace VrmMeshShadowCapture
{
	// Immutable while referenced by a queued request. Only bindings change per capture.
	struct FSlotLayout
	{
		TArray<int32> SelectedSlots;
		TArray<int32> BindingBySlot;
		TArray<TArray<int32>> Remap;
	};

	struct FSlotBinding
	{
		FTextureReferenceRHIRef Mask;
		const FMaterialRenderProxy* Material = nullptr;
	};

	struct FRequest
	{
		FPrimitiveComponentId Parent;
#if UE_VERSION_OLDER_THAN(5, 5, 0)
		const FPrimitiveSceneProxy* ParentProxy = nullptr;
		const FSkeletalMeshObject* MeshObject = nullptr;
#endif
		FTransform Projector;
#if VRM_MESH_SHADOW_GPU_LIGHT
		TSharedPtr<FVrmLightDirectionSample, ESPMode::ThreadSafe> Light;
		FVector Pivot = FVector::ZeroVector;
		FQuat PivotRotation = FQuat::Identity;
#endif
		float ShadowFade = 0.f;
		float Width = 35;
		float Near = 0;
		float Far = 60;
		float Threshold = 0.5f;
		int32 Quality = 2;
		TSharedPtr<const FSlotLayout, ESPMode::ThreadSafe> Layout;
		TArray<FSlotBinding, TInlineAllocator<2>> Bindings;
		bool bMaterialPass = false;
		FTextureRHIRef Depth;
		FTextureRHIRef Metadata;
		TSharedPtr<TAtomic<bool>, ESPMode::ThreadSafe> Retry;
	};

	void Render(FRDGBuilder& Graph, const FSceneView& View, const TMap<uint32, FRequest>& Requests);

#if WITH_DEV_AUTOMATION_TESTS
	int32 GetParentResolveCount();
	const TCHAR* GetLastVertexFactoryName();
	int32 GetLayoutBuildCount();
#endif
}
#endif
