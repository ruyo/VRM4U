// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#include "VrmFurVertexFactory.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "MaterialShared.h"
#include "MeshMaterialShader.h"
#include "ShaderCompilerCore.h"

bool FVrmFurVertexFactory::ShouldCompilePermutation(const FVertexFactoryShaderPermutationParameters& P)
{
	const auto& M = P.MaterialParameters;
	return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM6) && RHISupportsManualVertexFetch(P.Platform) &&
		(M.bIsSpecialEngineMaterial || (M.bIsUsedWithSkeletalMesh && M.bIsUsedWithMeshDeformer && M.BlendMode == BLEND_Masked));
}

void FVrmFurVertexFactory::ModifyCompilationEnvironment(const FVertexFactoryShaderPermutationParameters& P, FShaderCompilerEnvironment& Environment)
{
	Environment.SetDefine(TEXT("VF_SUPPORTS_SPEEDTREE_WIND"), 0);
	FLocalVertexFactory::ModifyCompilationEnvironment(P, Environment);
}

class FVrmFurVFParameters : public FLocalVertexFactoryShaderParametersBase
{
	DECLARE_TYPE_LAYOUT(FVrmFurVFParameters, NonVirtual);
public:
	void GetElementShaderBindings(const FSceneInterface* Scene, const FSceneView* View, const FMeshMaterialShader* Shader,
		const EVertexInputStreamType Stream, ERHIFeatureLevel::Type Level, const FVertexFactory* VF,
		const FMeshBatchElement& Element, FMeshDrawSingleShaderBindings& Bindings, FVertexInputStreamArray& Streams) const
	{
		GetElementShaderBindingsBase(Scene, View, Shader, Stream, Level, VF, Element, nullptr, Bindings, Streams);
	}
};

IMPLEMENT_TYPE_LAYOUT(FVrmFurVFParameters);
IMPLEMENT_VERTEX_FACTORY_PARAMETER_TYPE(FVrmFurVertexFactory, SF_Vertex, FVrmFurVFParameters);
IMPLEMENT_VERTEX_FACTORY_TYPE(FVrmFurVertexFactory, "/VRM4UShaders/Private/VrmFurVertexFactory.ush",
	EVertexFactoryFlags::UsedWithMaterials | EVertexFactoryFlags::SupportsDynamicLighting |
	EVertexFactoryFlags::SupportsPrecisePrevWorldPos | EVertexFactoryFlags::SupportsPrimitiveIdStream |
	EVertexFactoryFlags::SupportsManualVertexFetch);
#endif
