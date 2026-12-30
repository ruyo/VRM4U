// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshRedrawComponent.h"

#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "SceneManagement.h"
#include "VrmMeshRedrawSceneProxyBase.h"

class FVrmMeshRedrawSceneProxy final : public FVrmMeshRedrawSceneProxyBase
{
public:
	using FVrmMeshRedrawSceneProxyBase::FVrmMeshRedrawSceneProxyBase;

	virtual SIZE_T GetTypeHash() const override
	{
		static const uint8 Unique = 0;
		return reinterpret_cast<SIZE_T>(&Unique);
	}

	virtual uint32 GetMemoryFootprint() const override
	{
		return uint32(sizeof(*this) + GetRedrawAllocatedSize());
	}

private:
	virtual void SubmitSection(const FSectionDraw& Draw, int32 ViewIndex, FMeshBatch& Batch, FMeshElementCollector& Collector) const override
	{
		Collector.AddMesh(ViewIndex, Batch);
	}
};
#endif

FPrimitiveSceneProxy* UVrmMeshRedrawComponent::CreateSceneProxy()
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	USkinnedMeshComponent* Source = GetReadySourceMesh();
	if (Source && (Source->IsA<USkeletalMeshComponent>() || Source->IsA<UPoseableMeshComponent>()) &&
		Source->GetNumMaterials() > 0 && Source->GetSkeletalMeshRenderData())
	{
		const auto& Slots = Source->GetSkinnedAsset()->GetMaterials();
		TArray<UMaterialInterface*, TInlineAllocator<16>> DrawMaterials;
		DrawMaterials.Init(nullptr, Slots.Num());
		bool bHasDraw = false;
		for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
		{
			UMaterialInterface* SourceMaterial = Source->GetMaterial(Slot);
			UMaterialInterface* Material = ResolveMaterial(Slot, SourceMaterial);
			if (!ShouldDrawSlot(Slot, Slots[Slot].MaterialSlotName, SourceMaterial, Material)) continue;
			DrawMaterials[Slot] = Material;
			bHasDraw = true;
		}
		if (bHasDraw) return CreateRedrawProxy(*Source, DrawMaterials);
	}
#endif
	return nullptr;
}

FPrimitiveSceneProxy* UVrmMeshRedrawComponent::CreateRedrawProxy(const USkinnedMeshComponent& Source,
	TConstArrayView<UMaterialInterface*> DrawMaterials) const
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	return new FVrmMeshRedrawSceneProxy(*this, Source, DrawMaterials);
#else
	return nullptr;
#endif
}
