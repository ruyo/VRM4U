#pragma once
#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 5, 0)
#include "RenderGraphFwd.h"
#include "RHIDefinitions.h"
class FPostOpaqueRenderParameters;
namespace VrmShadowAtlas
{
	constexpr int32 Columns = 10;
	constexpr int32 MaxTiles = 64;

	void WriteMetadata(FRDGBuilder& Graph, FRDGTextureRef Meta, TConstArrayView<FVector4f> Rows, ERenderTargetLoadAction LoadAction);
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	void PostOpaque(FPostOpaqueRenderParameters& Parameters);
#endif
}
#endif
