// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "Misc/EngineVersionComparison.h"
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "LocalVertexFactory.h"

class FVrmFurVertexFactory final : public FLocalVertexFactory
{
	DECLARE_VERTEX_FACTORY_TYPE(FVrmFurVertexFactory);
public:
	explicit FVrmFurVertexFactory(ERHIFeatureLevel::Type Level) : FLocalVertexFactory(Level, "FVrmFurVertexFactory") {}
	static bool ShouldCompilePermutation(const FVertexFactoryShaderPermutationParameters& Parameters);
	static void ModifyCompilationEnvironment(const FVertexFactoryShaderPermutationParameters& Parameters, FShaderCompilerEnvironment& Environment);
};
#endif
