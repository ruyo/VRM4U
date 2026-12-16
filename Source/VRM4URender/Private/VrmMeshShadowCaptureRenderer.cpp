// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshShadowCaptureRenderer.h"

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmShadowAtlas.h"
#include "CachedGeometry.h"
#include "CommonRenderResources.h"
#include "GlobalRenderResources.h"
#include "GlobalShader.h"
#include "PipelineStateCache.h"
#include "InstanceCulling/InstanceCullingContext.h"
#include "MaterialDomain.h"
#include "MeshMaterialShader.h"
#include "MeshPassProcessor.h"
#include "MeshPassProcessor.inl"
#include "SceneRendererInterface.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveSceneInfo.h"
#include "PrimitiveSceneProxy.h"
#include "RenderGraphUtils.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RHITextureReference.h"
#include "SceneInterface.h"
#include "SkeletalMeshDeformerHelpers.h"
#include "SkeletalRenderPublic.h"

namespace VrmMeshShadowCapture
{
class FMeshShadowCaptureVS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FMeshShadowCaptureVS);
	SHADER_USE_PARAMETER_STRUCT(FMeshShadowCaptureVS, FGlobalShader);
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_SRV(Buffer<float>, Positions)
		SHADER_PARAMETER_SRV(Buffer<float2>, TexCoords)
		SHADER_PARAMETER(uint32, UVStride)
		SHADER_PARAMETER(FMatrix44f, LocalToShadow)
	END_SHADER_PARAMETER_STRUCT()
};

class FMeshShadowCapturePS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FMeshShadowCapturePS);
	SHADER_USE_PARAMETER_STRUCT(FMeshShadowCapturePS, FGlobalShader);
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_TEXTURE(Texture2D, Opacity)
		SHADER_PARAMETER_SAMPLER(SamplerState, OpacitySampler)
		SHADER_PARAMETER(float, Threshold)
	END_SHADER_PARAMETER_STRUCT()
};

IMPLEMENT_GLOBAL_SHADER(FMeshShadowCaptureVS, "/VRM4UShaders/Private/VrmMeshShadowCapture.usf", "MeshShadowCaptureVS", SF_Vertex);
IMPLEMENT_GLOBAL_SHADER(FMeshShadowCapturePS, "/VRM4UShaders/Private/VrmMeshShadowCapture.usf", "MeshShadowCapturePS", SF_Pixel);

BEGIN_SHADER_PARAMETER_STRUCT(FRasterParameters, )
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

struct FMaterialElement : FMeshMaterialShaderElementData
{
	FMatrix44f Matrix;
	float Threshold;
};

class FVrmCasterShader : public FMeshMaterialShader
{
	DECLARE_INLINE_TYPE_LAYOUT(FVrmCasterShader, NonVirtual);
public:
	FVrmCasterShader() = default;
	FVrmCasterShader(const FMeshMaterialShaderType::CompiledShaderInitializerType& Init) : FMeshMaterialShader(Init)
	{
		Matrix.Bind(Init.ParameterMap, TEXT("TranslatedToShadow"));
		Threshold.Bind(Init.ParameterMap, TEXT("TranslucentThreshold"));
	}

	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& P)
	{
		return IsPCPlatform(P.Platform) && IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5)
			&& P.MaterialParameters.MaterialDomain == MD_Surface
			&& (P.MaterialParameters.bIsUsedWithSkeletalMesh || P.MaterialParameters.bIsUsedWithMeshDeformer || P.MaterialParameters.bIsSpecialEngineMaterial)
			&& P.VertexFactoryType == FindVertexFactoryType(TEXT("FLocalVertexFactory"));
	}

	static void ModifyCompilationEnvironment(const FMaterialShaderPermutationParameters& P, FShaderCompilerEnvironment& Env)
	{
		FMeshMaterialShader::ModifyCompilationEnvironment(P, Env);
		Env.SetDefine(TEXT("SCENE_TEXTURES_DISABLED"), 1);
	}

	void GetShaderBindings(const FScene* Scene, ERHIFeatureLevel::Type Level, const FPrimitiveSceneProxy* Proxy,
		const FMaterialRenderProxy& MaterialProxy, const FMaterial& Material, const FMaterialElement& Data,
		FMeshDrawSingleShaderBindings& OutBindings) const
	{
		FMeshMaterialShader::GetShaderBindings(Scene, Level, Proxy, MaterialProxy, Material, Data, OutBindings);
		if (Matrix.IsBound()) OutBindings.Add(Matrix, Data.Matrix);
		if (Threshold.IsBound()) OutBindings.Add(Threshold, Data.Threshold);
	}

private:
	LAYOUT_FIELD(FShaderParameter, Matrix);
	LAYOUT_FIELD(FShaderParameter, Threshold);
};

class FVrmCasterVS : public FVrmCasterShader
{
	DECLARE_SHADER_TYPE(FVrmCasterVS, MeshMaterial);
public:
	using FVrmCasterShader::FVrmCasterShader;
};

class FVrmCasterPS : public FVrmCasterShader
{
	DECLARE_SHADER_TYPE(FVrmCasterPS, MeshMaterial);
public:
	using FVrmCasterShader::FVrmCasterShader;
};

IMPLEMENT_MATERIAL_SHADER_TYPE(, FVrmCasterVS, TEXT("/VRM4UShaders/Private/VrmMeshShadowCaptureMaterial.usf"), TEXT("MaterialShadowVS"), SF_Vertex);
IMPLEMENT_MATERIAL_SHADER_TYPE(, FVrmCasterPS, TEXT("/VRM4UShaders/Private/VrmMeshShadowCaptureMaterial.usf"), TEXT("MaterialShadowPS"), SF_Pixel);

class FMaterialProcessor final : public FMeshPassProcessor
{
public:
	FMaterialProcessor(const FSceneView& View, FMeshPassDrawListContext* Context, FMatrix44f InMatrix, float InThreshold, TAtomic<bool>& InRetry)
		: FMeshPassProcessor(EMeshPass::Num, View.Family->Scene->GetRenderScene(), View.GetFeatureLevel(), &View, Context)
		, Matrix(InMatrix), Threshold(InThreshold), Retry(InRetry) {}

	virtual void AddMeshBatch(const FMeshBatch& Batch, uint64 Mask, const FPrimitiveSceneProxy* Proxy, int32 StaticId = -1) override
	{
		const auto* Material = Batch.MaterialRenderProxy->GetMaterialNoFallback(FeatureLevel);
		if (!Material || !Material->GetRenderingThreadShaderMap())
		{
			Retry.Store(true);
			return;
		}
		FMaterialShaderTypes Types;
		Types.AddShaderType<FVrmCasterVS>();
		Types.AddShaderType<FVrmCasterPS>();
		FMaterialShaders Shaders;
		TMeshProcessorShaders<FVrmCasterVS, FVrmCasterPS> Pair;
		if (!Material->TryGetShaders(Types, Batch.VertexFactory->GetType(), Shaders) ||
			!Shaders.TryGetVertexShader(Pair.VertexShader) || !Shaders.TryGetPixelShader(Pair.PixelShader))
		{
			// In editor TryGetShaders queues on-demand compilation. Retry on the next eligible view.
			Retry.Store(true);
			return;
		}

		FMeshPassProcessorRenderState State;
		State.SetBlendState(TStaticBlendState<CW_RED, BO_Max, BF_One, BF_One>::GetRHI());
		State.SetDepthStencilState(TStaticDepthStencilState<false, CF_Always>::GetRHI());
		FMaterialElement Element;
		Element.InitializeMeshMaterialData(ViewIfDynamicMeshCommand, Proxy, Batch, StaticId, false);
		Element.Matrix = Matrix;
		Element.Threshold = Threshold;
		BuildMeshDrawCommands(Batch, Mask, Proxy, *Batch.MaterialRenderProxy, *Material, State, Pair,
			FM_Solid, CM_None, FMeshDrawCommandSortKey::Default, EMeshPassFeatures::Default, Element);
	}

private:
	FMatrix44f Matrix;
	float Threshold;
	TAtomic<bool>& Retry;
};

BEGIN_SHADER_PARAMETER_STRUCT(FMaterialPassParameters, )
	SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
	SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FSceneUniformParameters, Scene)
	SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FInstanceCullingGlobalUniforms, InstanceCulling)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

// Assigned targets can have a non-black hardware clear value.
static ERenderTargetLoadAction ClearOnLoad(FRDGBuilder& Graph, FRDGTextureRef Target)
{
	if (Target->Desc.ClearValue == FClearValueBinding::Black)
		return ERenderTargetLoadAction::EClear;
	AddClearRenderTargetPass(Graph, Target, FLinearColor::Black);
	return ERenderTargetLoadAction::ELoad;
}

static void DrawMaterials(FRDGBuilder& Graph, const FSceneView& View, FRDGTextureRef Depth,
	const FPrimitiveSceneProxy* Proxy, const FRequest& Request, const FMatrix& RelativeToShadow, TArray<FMeshBatch>&& Batches)
{
	auto* Params = Graph.AllocParameters<FMaterialPassParameters>();
	Params->View = View.ViewUniformBuffer;
	Params->Scene = GetSceneUniformBufferRef(Graph, View);
	Params->InstanceCulling = FInstanceCullingContext::CreateDummyInstanceCullingUniformBuffer(Graph);
	Params->RenderTargets[0] = FRenderTargetBinding(Depth, ClearOnLoad(Graph, Depth));
	const FMatrix44f Matrix(FTranslationMatrix(-View.ViewMatrices.GetPreViewTranslation() - Request.Projector.GetLocation()) * RelativeToShadow);
	const FIntRect Rect(FIntPoint::ZeroValue, Depth->Desc.Extent);
	AddDrawDynamicMeshPass(Graph, RDG_EVENT_NAME("VRM.MeshShadowCapture.Material"), Params, View, Rect,
		[&View, Proxy, Matrix, Threshold = Request.Threshold, Retry = Request.Retry, Batches = MoveTemp(Batches)](FDynamicPassMeshDrawListContext* Context)
	{
		FMaterialProcessor Processor(View, Context, Matrix, Threshold, *Retry);
		for (const FMeshBatch& Batch : Batches)
			Processor.AddMeshBatch(Batch, ~0ull, Proxy);
	}, true, true);
}

struct FDraw
{
	FMeshShadowCaptureVS::FParameters VS;
	FMeshShadowCapturePS::FParameters PS;
	FTextureRHIRef Mask;
	uint32 First;
	uint32 Triangles;
	uint32 Vertices;
};

// Relative world -> UV, reversed linear depth, 1. No absolute translation in the float matrix.
static FMatrix Projection(const FRequest& Request)
{
	const FQuat Rotation = Request.Projector.GetRotation();
	const FVector U = Rotation.GetRightVector() / Request.Width;
	const FVector V = -Rotation.GetUpVector() / Request.Width;
	const double Range = double(Request.Far) - Request.Near;
	const FVector Z = -Rotation.GetForwardVector() / Range;
	return FMatrix(FPlane(U.X, V.X, Z.X, 0), FPlane(U.Y, V.Y, Z.Y, 0), FPlane(U.Z, V.Z, Z.Z, 0),
		FPlane(0.5, 0.5, Request.Far / Range, 1));
}

#if WITH_DEV_AUTOMATION_TESTS
static TAtomic<int32> GeometryFetchCount(0);
int32 GetGeometryFetchCount() { return GeometryFetchCount.Load(); }
#endif

// Valid only while adding passes for one view family. Never cache across RDG builders.
struct FParentGeometry
{
	FPrimitiveSceneProxy* Proxy = nullptr;
	FSkeletalMeshObject* Object = nullptr;
	FCachedGeometry Geometry;

	void Resolve(FRDGBuilder& Graph, FSceneInterface* Scene, FPrimitiveComponentId Parent)
	{
		const auto* Info = Scene->GetPrimitiveSceneInfo(Parent);
		if (!Info || !Info->Proxy || Info->Proxy->IsNaniteMesh()) return;
		Object = FSkeletalMeshDeformerHelpers::GetSkeletalMeshObject(Scene, Parent);
		if (!Object) return;
#if WITH_DEV_AUTOMATION_TESTS
		++GeometryFetchCount;
#endif
		if (Object->GetCachedGeometry(Graph, Geometry))
			Proxy = Info->Proxy;
	}
};

using FGeometryCache = TMap<FPrimitiveComponentId, FParentGeometry, TInlineSetAllocator<2>>;

static void DrawBuiltIn(FRDGBuilder& Graph, FSceneInterface* Scene, FRDGTextureRef Depth,
	const FIndexBuffer* Indices, TArray<FDraw>&& Draws)
{
	auto* Params = Graph.AllocParameters<FRasterParameters>();
	Params->RenderTargets[0] = FRenderTargetBinding(Depth, ClearOnLoad(Graph, Depth));
	auto* ShaderMap = GetGlobalShaderMap(Scene->GetFeatureLevel());
	TShaderMapRef<FMeshShadowCaptureVS> VS(ShaderMap);
	TShaderMapRef<FMeshShadowCapturePS> PS(ShaderMap);
	Graph.AddPass(RDG_EVENT_NAME("VRM.MeshShadowCapture (%d sections)", Draws.Num()), Params, ERDGPassFlags::Raster,
		[VS, PS, Size = Depth->Desc.Extent, Buffer = Indices->IndexBufferRHI, Draws = MoveTemp(Draws)](FRHICommandList& Cmd)
	{
		Cmd.SetViewport(0, 0, 0, Size.X, Size.Y, 1);
		FGraphicsPipelineStateInitializer State;
		Cmd.ApplyCachedRenderTargets(State);
		// MAX resolves the nearest caster directly in the R32f output, avoiding a second depth surface.
		State.BlendState = TStaticBlendState<CW_RED, BO_Max, BF_One, BF_One>::GetRHI();
		State.RasterizerState = TStaticRasterizerState<FM_Solid, CM_None>::GetRHI();
		State.DepthStencilState = TStaticDepthStencilState<false, CF_Always>::GetRHI();
		State.PrimitiveType = PT_TriangleList;
		State.BoundShaderState.VertexDeclarationRHI = GEmptyVertexDeclaration.VertexDeclarationRHI;
		State.BoundShaderState.VertexShaderRHI = VS.GetVertexShader();
		State.BoundShaderState.PixelShaderRHI = PS.GetPixelShader();
		SetGraphicsPipelineState(Cmd, State, 0);
		for (const FDraw& Draw : Draws)
		{
			SetShaderParameters(Cmd, VS, VS.GetVertexShader(), Draw.VS);
			SetShaderParameters(Cmd, PS, PS.GetPixelShader(), Draw.PS);
			Cmd.DrawIndexedPrimitive(Buffer, 0, 0, Draw.Vertices, Draw.First, Draw.Triangles, 1);
		}
	});
}

static bool DrawSections(FRDGBuilder& Graph, const FSceneView& View, const FRequest& Request,
	FRDGTextureRef Depth, const FMatrix& RelativeToShadow, const FParentGeometry& Parent)
{
	if (!Parent.Proxy) return false;
	const int32 LOD = Parent.Geometry.LODIndex;
	const auto& Mesh = Parent.Object->GetSkeletalMeshRenderData();
	const auto& Layout = *Request.Layout;
	if (!Mesh.LODRenderData.IsValidIndex(LOD) || !Layout.Remap.IsValidIndex(LOD)) return false;
	const auto& Data = Mesh.LODRenderData[LOD];
	const auto* Indices = Data.MultiSizeIndexContainer.GetIndexBuffer();
	if (!Indices || !Indices->IndexBufferRHI) return false;
	const auto& Map = Layout.Remap[LOD];

	auto ForEachSection = [&](auto&& AddSection)
	{
		for (const FCachedGeometry::Section& Section : Parent.Geometry.Sections)
		{
			if (!Section.PositionBuffer || !Section.UVsBuffer || !Section.NumPrimitives ||
				!Data.RenderSections.IsValidIndex(Section.SectionIndex)) continue;
			const auto& Source = Data.RenderSections[Section.SectionIndex];
			if (Source.bDisabled || !Source.NumTriangles) continue;
			const int32 Remapped = Map.IsValidIndex(Section.SectionIndex) ? Map[Section.SectionIndex] : INDEX_NONE;
			const int32 Slot = Layout.BindingBySlot.IsValidIndex(Remapped) ? Remapped : int32(Source.MaterialIndex);
			if (!Layout.BindingBySlot.IsValidIndex(Slot)) continue;
			const int32 Binding = Layout.BindingBySlot[Slot];
			if (Binding != INDEX_NONE) AddSection(Section, Source, Request.Bindings[Binding]);
		}
	};

	if (Request.bMaterialPass)
	{
		TArray<FMeshBatch> Batches;
		ForEachSection([&](const auto& Section, const auto& Source, const FSlotBinding& Binding)
		{
			if (!Binding.Material) return;
			const auto* VF = Parent.Object->GetSkinVertexFactory(&View, LOD, Section.SectionIndex);
			if (!VF) return;
			Binding.Material->UpdateUniformExpressionCacheIfNeeded(View.GetFeatureLevel());
			auto& Batch = Batches.AddDefaulted_GetRef();
			Batch.MaterialRenderProxy = Binding.Material;
			Batch.VertexFactory = VF;
			Batch.LODIndex = LOD;
			Batch.MeshIdInPrimitive = Section.SectionIndex;
			Batch.ReverseCulling = Parent.Proxy->IsLocalToWorldDeterminantNegative();
			auto& Element = Batch.Elements[0];
			Element.IndexBuffer = Indices;
			Element.FirstIndex = Source.BaseIndex;
			Element.NumPrimitives = Source.NumTriangles;
			Element.MinVertexIndex = Source.GetVertexBufferIndex();
			Element.MaxVertexIndex = Element.MinVertexIndex + Source.GetNumVertices() - 1;
			Element.PrimitiveUniformBuffer = Parent.Proxy->GetUniformBuffer();
		});
		if (Batches.IsEmpty()) return false;
		DrawMaterials(Graph, View, Depth, Parent.Proxy, Request, RelativeToShadow, MoveTemp(Batches));
		return true;
	}

	const FMatrix44f LocalToShadow(Parent.Proxy->GetLocalToWorld() *
		FTranslationMatrix(-Request.Projector.GetLocation()) * RelativeToShadow);
	TArray<FDraw> Draws;
	ForEachSection([&](const auto& Section, const auto&, const FSlotBinding& Binding)
	{
		FDraw& Draw = Draws.AddDefaulted_GetRef();
		Draw.VS.Positions = Section.PositionBuffer;
		Draw.VS.TexCoords = Section.UVsBuffer;
		Draw.VS.UVStride = Section.UVsChannelCount;
		Draw.VS.LocalToShadow = LocalToShadow;
		if (Binding.Mask.IsValid()) Draw.Mask = Binding.Mask->GetReferencedTexture();
		Draw.PS.Opacity = Draw.Mask ? Draw.Mask.GetReference() : GWhiteTexture->TextureRHI.GetReference();
		Draw.PS.OpacitySampler = TStaticSamplerState<SF_Bilinear, AM_Wrap, AM_Wrap>::GetRHI();
		Draw.PS.Threshold = Draw.Mask ? Request.Threshold : 0.f;
		Draw.First = Section.IndexBaseIndex;
		Draw.Triangles = Section.NumPrimitives;
		Draw.Vertices = Section.TotalVertexCount;
	});
	if (Draws.IsEmpty()) return false;
	DrawBuiltIn(Graph, View.Family->Scene, Depth, Indices, MoveTemp(Draws));
	return true;
}

static void WriteProjection(FRDGBuilder& Graph, FRDGTextureRef Depth, FRDGTextureRef Meta,
	const FRequest& Request, const FMatrix& Matrix)
{
	const FVector Origin = Request.Projector.GetLocation();
	const FVector3f High(Origin), Low(Origin - FVector(High));
	// Source 6 is orthographic reversed Z. The sampler handles it like the other reversed projections.
	FVector4f Rows[VrmShadowAtlas::Columns];
	Rows[0] = FVector4f(1, 6, 0, 0);
	Rows[1] = FVector4f(0, 0, Depth->Desc.Extent.X, Depth->Desc.Extent.Y);
	Rows[2] = FVector4f(0, 0, 1, 1);
	for (int32 I = 0; I < 4; ++I)
		Rows[3+I] = FVector4f(Matrix.M[I][0], Matrix.M[I][1], Matrix.M[I][2], Matrix.M[I][3]);
	Rows[7] = FVector4f(High, Request.Quality);
	Rows[8] = FVector4f(Low, 0);
	Rows[9] = FVector4f(FVector3f(Request.Projector.GetRotation().GetForwardVector()), 0);
	VrmShadowAtlas::WriteMetadata(Graph, Meta, Rows, ClearOnLoad(Graph, Meta));
}

static void RenderCapture(FRDGBuilder& Graph, const FSceneView& View, const FRequest& Request, FGeometryCache& Parents)
{
	if (!Request.Depth || !Request.Metadata || Request.Depth == Request.Metadata) return;
	auto* Depth = RegisterExternalTexture(Graph, Request.Depth, TEXT("VRM.MeshShadowCaptureDepth"));
	auto* Meta = RegisterExternalTexture(Graph, Request.Metadata, TEXT("VRM.MeshShadowCaptureProjection"));
	Graph.UseInternalAccessMode(Depth);
	Graph.UseInternalAccessMode(Meta);
	bool bDrawn = false;
	if (Request.Parent.IsValid() && !Request.Bindings.IsEmpty())
	{
		auto* Parent = Parents.Find(Request.Parent);
		if (!Parent)
		{
			Parent = &Parents.Add(Request.Parent);
			Parent->Resolve(Graph, View.Family->Scene, Request.Parent);
		}
		const FMatrix Matrix = Projection(Request);
		bDrawn = DrawSections(Graph, View, Request, Depth, Matrix, *Parent);
		if (bDrawn)
		{
			WriteProjection(Graph, Depth, Meta, Request, Matrix);
		}
		else if (Request.Retry)
		{
			Request.Retry->Store(true);
		}
	}
	if (!bDrawn)
	{
		AddClearRenderTargetPass(Graph, Depth, FLinearColor::Black);
		AddClearRenderTargetPass(Graph, Meta, FLinearColor::Black);
	}
	// Material TextureObject reads in the base pass are outside RDG parameter tracking.
	Graph.UseExternalAccessMode(Depth, ERHIAccess::SRVMask);
	Graph.UseExternalAccessMode(Meta, ERHIAccess::SRVMask);
}

void Render(FRDGBuilder& Graph, const FSceneView& View, const TMap<uint32, FRequest>& Requests)
{
	FGeometryCache Parents;
	for (const auto& Pair : Requests)
		RenderCapture(Graph, View, Pair.Value, Parents);
}
}
#endif
