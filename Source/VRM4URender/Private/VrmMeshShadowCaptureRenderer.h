#pragma once
#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "PrimitiveComponentId.h"
#include "RenderGraphFwd.h"
#include "RHIResources.h"

class FSceneInterface;
class FSceneView;
class FMaterialRenderProxy;

namespace VrmMeshShadowCapture
{
	struct FRequest
	{
		FPrimitiveComponentId Parent;
		FTransform Projector;
		float Width = 35;
		float Near = 0;
		float Far = 60;
		float Threshold = 0.5f;
		int32 Quality = 2;
		TArray<TArray<int32>> Remap;
		TMap<int32, FTextureReferenceRHIRef> Slots;
		TMap<int32, const FMaterialRenderProxy*> Materials;
		bool bMaterialPass = false;
		FTextureRHIRef Depth;
		FTextureRHIRef Metadata;
		TSharedPtr<TAtomic<bool>, ESPMode::ThreadSafe> Retry;
	};

	void Render(FRDGBuilder& Graph, const FSceneView& View, const FRequest& Request);
}
#endif
