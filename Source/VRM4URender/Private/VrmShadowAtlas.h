#pragma once
#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
class FPostOpaqueRenderParameters;
namespace VrmShadowAtlas
{
	void PostOpaque(FPostOpaqueRenderParameters& Parameters);
}
#endif
