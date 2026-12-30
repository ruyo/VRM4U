// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "Materials/MaterialRelevance.h"
#include "PrimitiveSceneProxy.h"

class USkinnedMeshComponent;
class UVrmMeshRedrawComponent;
class FSkeletalMeshRenderData;

/** Shared geometry gathering for redraws. Only the section submission policy varies. */
class FVrmMeshRedrawSceneProxyBase : public FPrimitiveSceneProxy
{
public:
	FVrmMeshRedrawSceneProxyBase(const UVrmMeshRedrawComponent& Component, const USkinnedMeshComponent& Source,
		TConstArrayView<UMaterialInterface*> DrawMaterials);

	virtual bool CanBeOccluded() const override;
	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override;
	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
		uint32 VisibilityMap, FMeshElementCollector& Collector) const override;

protected:
	struct FSectionDraw
	{
		int32 SectionIndex;
		int32 Slot;
		const FMaterialRenderProxy* Material;
	};

	/** Batch is initialized and owned by the collector. Do not retain references beyond this gather. */
	virtual void SubmitSection(const FSectionDraw& Draw, int32 ViewIndex, FMeshBatch& Batch, FMeshElementCollector& Collector) const = 0;

	SIZE_T GetRedrawAllocatedSize() const;

private:
	using FLOD = TArray<FSectionDraw>;

	const FPrimitiveComponentId SourceId;
	const FSkeletalMeshRenderData* ExpectedData; // After construction only used for identity checks.
	TArray<FLOD> LODs;
	FMaterialRelevance Relevance;
};
#endif
