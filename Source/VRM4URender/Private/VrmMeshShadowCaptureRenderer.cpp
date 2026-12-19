// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmMeshShadowCaptureRenderer.h"

#if !UE_VERSION_OLDER_THAN(5, 4, 0)
#include "VrmShadowAtlas.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalRenderResources.h"
#include "InstanceCulling/InstanceCullingContext.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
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
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "SkeletalMeshDeformerHelpers.h"
#elif !UE_VERSION_OLDER_THAN(5, 5, 0)
#include "SkeletalMeshSceneProxy.h"
#endif
#include "SkeletalRenderPublic.h"

namespace VrmMeshShadowCapture
{
// The default surface material provides the vertex factory bindings for the built-in pass.
struct FBuiltInData
{
	FShaderResourceViewRHIRef UVs;
	uint32 UVStride;
	FTextureRHIRef Mask;
};

struct FMaterialElement : FMeshMaterialShaderElementData
{
	FMatrix44f Matrix;
	float Threshold;
	const FBuiltInData* BuiltIn;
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
		UVs.Bind(Init.ParameterMap, TEXT("VrmUVs"));
		UVStride.Bind(Init.ParameterMap, TEXT("VrmUVStride"));
		Opacity.Bind(Init.ParameterMap, TEXT("VrmOpacity"));
		OpacitySampler.Bind(Init.ParameterMap, TEXT("VrmOpacitySampler"));
	}

	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& P)
	{
		return IsPCPlatform(P.Platform) && IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5)
			&& P.MaterialParameters.MaterialDomain == MD_Surface
			&& (P.MaterialParameters.bIsUsedWithSkeletalMesh || P.MaterialParameters.bIsSpecialEngineMaterial
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
				|| P.MaterialParameters.bIsUsedWithMeshDeformer
#endif
			)
			&& (P.VertexFactoryType == FindVertexFactoryType(TEXT("FLocalVertexFactory"))
				|| FCString::Strcmp(P.VertexFactoryType->GetShaderFilename(), TEXT("/Engine/Private/GpuSkinVertexFactory.ush")) == 0);
	}

	static void ModifyCompilationEnvironment(const FMaterialShaderPermutationParameters& P, FShaderCompilerEnvironment& Env)
	{
		FMeshMaterialShader::ModifyCompilationEnvironment(P, Env);
		Env.SetDefine(TEXT("SCENE_TEXTURES_DISABLED"), 1);
		Env.SetDefine(TEXT("VRM_SHADOW_LEGACY_LOCAL_POSITION"), static_cast<int32>(UE_VERSION_OLDER_THAN(5, 5, 0)));
	}

	void GetShaderBindings(const FScene* Scene, ERHIFeatureLevel::Type Level, const FPrimitiveSceneProxy* Proxy,
		const FMaterialRenderProxy& MaterialProxy, const FMaterial& Material, const FMaterialElement& Data,
		FMeshDrawSingleShaderBindings& OutBindings) const
	{
		FMeshMaterialShader::GetShaderBindings(Scene, Level, Proxy, MaterialProxy, Material, Data, OutBindings);
		if (Matrix.IsBound()) OutBindings.Add(Matrix, Data.Matrix);
		if (Threshold.IsBound()) OutBindings.Add(Threshold, Data.Threshold);
		if (const FBuiltInData* BuiltIn = Data.BuiltIn)
		{
			OutBindings.Add(UVs, BuiltIn->UVs.GetReference());
			OutBindings.Add(UVStride, BuiltIn->UVStride);
			OutBindings.AddTexture(Opacity, OpacitySampler, TStaticSamplerState<SF_Bilinear, AM_Wrap, AM_Wrap>::GetRHI(),
				BuiltIn->Mask ? BuiltIn->Mask.GetReference() : GWhiteTexture->TextureRHI.GetReference());
		}
	}

private:
	LAYOUT_FIELD(FShaderParameter, Matrix);
	LAYOUT_FIELD(FShaderParameter, Threshold);
	LAYOUT_FIELD(FShaderResourceParameter, UVs);
	LAYOUT_FIELD(FShaderParameter, UVStride);
	LAYOUT_FIELD(FShaderResourceParameter, Opacity);
	LAYOUT_FIELD(FShaderResourceParameter, OpacitySampler);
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

class FVrmBuiltInVS : public FVrmCasterShader
{
	DECLARE_SHADER_TYPE(FVrmBuiltInVS, MeshMaterial);
public:
	using FVrmCasterShader::FVrmCasterShader;
	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& P)
	{
		return P.MaterialParameters.bIsSpecialEngineMaterial && FVrmCasterShader::ShouldCompilePermutation(P);
	}
};

class FVrmBuiltInPS : public FVrmCasterShader
{
	DECLARE_SHADER_TYPE(FVrmBuiltInPS, MeshMaterial);
public:
	using FVrmCasterShader::FVrmCasterShader;
	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& P)
	{
		return P.MaterialParameters.bIsSpecialEngineMaterial && FVrmCasterShader::ShouldCompilePermutation(P);
	}
};

IMPLEMENT_MATERIAL_SHADER_TYPE(, FVrmBuiltInVS, TEXT("/VRM4UShaders/Private/VrmMeshShadowCapture.usf"), TEXT("MeshShadowCaptureVS"), SF_Vertex);
IMPLEMENT_MATERIAL_SHADER_TYPE(, FVrmBuiltInPS, TEXT("/VRM4UShaders/Private/VrmMeshShadowCapture.usf"), TEXT("MeshShadowCapturePS"), SF_Pixel);

class FMaterialProcessor final : public FMeshPassProcessor
{
public:
	FMaterialProcessor(const FSceneView& View, FMeshPassDrawListContext* Context, FMatrix44f InMatrix, float InThreshold, TAtomic<bool>& InRetry)
		: FMeshPassProcessor(EMeshPass::Num, View.Family->Scene->GetRenderScene(), View.GetFeatureLevel(), &View, Context)
		, Matrix(InMatrix), Threshold(InThreshold), Retry(InRetry) {}

	virtual void AddMeshBatch(const FMeshBatch& Batch, uint64 Mask, const FPrimitiveSceneProxy* Proxy, int32 StaticId = -1) override
	{
		if (Batch.Elements[0].UserData)
			Draw<FVrmBuiltInVS, FVrmBuiltInPS>(Batch, Mask, Proxy, StaticId);
		else
			Draw<FVrmCasterVS, FVrmCasterPS>(Batch, Mask, Proxy, StaticId);
	}

private:
	template<class TVS, class TPS>
	void Draw(const FMeshBatch& Batch, uint64 Mask, const FPrimitiveSceneProxy* Proxy, int32 StaticId)
	{
		const auto* Material = Batch.MaterialRenderProxy->GetMaterialNoFallback(FeatureLevel);
		if (!Material || !Material->GetRenderingThreadShaderMap())
		{
			Retry.Store(true);
			return;
		}
		FMaterialShaderTypes Types;
		Types.AddShaderType<TVS>();
		Types.AddShaderType<TPS>();
		FMaterialShaders Shaders;
		TMeshProcessorShaders<TVS, TPS> Pair;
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
		Element.BuiltIn = static_cast<const FBuiltInData*>(Batch.Elements[0].UserData);
		Element.Threshold = Element.BuiltIn && !Element.BuiltIn->Mask ? 0.f : Threshold;
		BuildMeshDrawCommands(Batch, Mask, Proxy, *Batch.MaterialRenderProxy, *Material, State, Pair,
			FM_Solid, CM_None, FMeshDrawCommandSortKey::Default, EMeshPassFeatures::Default, Element);
	}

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
	// Built-in captures work in mesh space to preserve precision far from the main camera.
	const FMatrix44f Matrix(Request.bMaterialPass
		? FTranslationMatrix(-View.ViewMatrices.GetPreViewTranslation() - Request.Projector.GetLocation()) * RelativeToShadow
		: Proxy->GetLocalToWorld() * FTranslationMatrix(-Request.Projector.GetLocation()) * RelativeToShadow);
	const FIntRect Rect(FIntPoint::ZeroValue, Depth->Desc.Extent);
	auto BuildPass = [&View, Proxy, Matrix, Threshold = Request.Threshold, Retry = Request.Retry, Batches = MoveTemp(Batches)](FDynamicPassMeshDrawListContext* Context)
	{
		FMaterialProcessor Processor(View, Context, Matrix, Threshold, *Retry);
		for (const FMeshBatch& Batch : Batches)
			Processor.AddMeshBatch(Batch, ~0ull, Proxy);
	};
#if UE_VERSION_OLDER_THAN(5, 5, 0)
	AddDrawDynamicMeshPass(Graph, RDG_EVENT_NAME("VRM.MeshShadowCapture.Material"), Params, View, Rect, BuildPass, true);
#else
	AddDrawDynamicMeshPass(Graph, RDG_EVENT_NAME("VRM.MeshShadowCapture.Material"), Params, View, Rect, BuildPass, true, true);
#endif
}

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
static TAtomic<const TCHAR*> LastVertexFactoryName(TEXT("None"));
const TCHAR* GetLastVertexFactoryName() { return LastVertexFactoryName.Load(); }
static TAtomic<int32> ParentResolveCount(0);
int32 GetParentResolveCount() { return ParentResolveCount.Load(); }
#endif

// Valid only while adding passes for one view family. Never cache across RDG builders.
struct FParentMesh
{
	FPrimitiveSceneProxy* Proxy = nullptr;
	const FSkeletalMeshObject* Object = nullptr;
	int32 LOD = INDEX_NONE;

	void Resolve(FSceneInterface* Scene, const FRequest& Request)
	{
		const auto* Info = Scene->GetPrimitiveSceneInfo(Request.Parent);
		if (!Info || !Info->Proxy || Info->Proxy->IsNaniteMesh()) return;
#if UE_VERSION_OLDER_THAN(5, 8, 0)
#if UE_VERSION_OLDER_THAN(5, 5, 0)
		// 5.4 lacks IsSkinnedMesh(). Only use the mesh object paired with this exact proxy.
		if (Info->Proxy != Request.ParentProxy) return;
		Object = Request.MeshObject;
#else
		if (!Info->Proxy->IsSkinnedMesh()) return;
		Object = static_cast<const FSkeletalMeshSceneProxy*>(Info->Proxy)->GetMeshObject();
#endif
		if (!Object || Object->IsCPUSkinned()) return;
#else
		Object = FSkeletalMeshDeformerHelpers::GetSkeletalMeshObject(Scene, Request.Parent);
		if (!Object) return;
#endif
		if (!Object->HaveValidDynamicData()) return;
#if WITH_DEV_AUTOMATION_TESTS
		++ParentResolveCount;
#endif
		LOD = Object->GetLOD();
		Proxy = Info->Proxy;
	}
};

using FParentMeshes = TMap<FPrimitiveComponentId, FParentMesh, TInlineSetAllocator<2>>;

static bool DrawSections(FRDGBuilder& Graph, const FSceneView& View, const FRequest& Request,
	FRDGTextureRef Depth, const FMatrix& RelativeToShadow, const FParentMesh& Parent)
{
	if (!Parent.Proxy) return false;
	const int32 LOD = Parent.LOD;
	const auto& Mesh = Parent.Object->GetSkeletalMeshRenderData();
	const auto& Layout = *Request.Layout;
	if (!Mesh.LODRenderData.IsValidIndex(LOD) || !Layout.Remap.IsValidIndex(LOD)) return false;
	const auto& Data = Mesh.LODRenderData[LOD];
	const auto* Indices = Data.MultiSizeIndexContainer.GetIndexBuffer();
	if (!Indices || !Indices->IndexBufferRHI) return false;
	const auto& Map = Layout.Remap[LOD];

	const auto& VertexBuffer = Data.StaticVertexBuffers.StaticMeshVertexBuffer;
	const auto* DefaultMaterial = Request.bMaterialPass ? nullptr : UMaterial::GetDefaultMaterial(MD_Surface)->GetRenderProxy();
	if (!Request.bMaterialPass && (!VertexBuffer.GetTexCoordsSRV() || !VertexBuffer.GetNumTexCoords())) return false;

	TArray<FMeshBatch> Batches;
	for (int32 SectionIndex = 0; SectionIndex < Data.RenderSections.Num(); ++SectionIndex)
	{
		const auto& Source = Data.RenderSections[SectionIndex];
		if (Source.bDisabled || !Source.NumTriangles || !Source.GetNumVertices()) continue;
		const int32 Remapped = Map.IsValidIndex(SectionIndex) ? Map[SectionIndex] : INDEX_NONE;
		const int32 Slot = Layout.BindingBySlot.IsValidIndex(Remapped) ? Remapped : int32(Source.MaterialIndex);
		if (!Layout.BindingBySlot.IsValidIndex(Slot)) continue;
		const int32 BindingIndex = Layout.BindingBySlot[Slot];
		if (!Request.Bindings.IsValidIndex(BindingIndex)) continue;
		const auto& Binding = Request.Bindings[BindingIndex];
		const auto* Material = Request.bMaterialPass ? Binding.Material : DefaultMaterial;
		if (!Material) continue;

		// UE selects the passthrough factory for cached/deformed meshes, or inline GPU skinning.
		const auto* VF = Parent.Object->GetSkinVertexFactory(&View, LOD, SectionIndex);
		if (!VF || !VF->IsInitialized()) continue;
#if WITH_DEV_AUTOMATION_TESTS
		if (Batches.IsEmpty()) LastVertexFactoryName.Store(VF->GetType()->GetName());
#endif
		Material->UpdateUniformExpressionCacheIfNeeded(View.GetFeatureLevel());
		auto& Batch = Batches.AddDefaulted_GetRef();
		Batch.MaterialRenderProxy = Material;
		Batch.VertexFactory = VF;
		Batch.LODIndex = LOD;
		Batch.MeshIdInPrimitive = SectionIndex;
		Batch.ReverseCulling = Parent.Proxy->IsLocalToWorldDeterminantNegative();
		auto& Element = Batch.Elements[0];
		Element.IndexBuffer = Indices;
		Element.FirstIndex = Source.BaseIndex;
		Element.NumPrimitives = Source.NumTriangles;
		Element.MinVertexIndex = Source.GetVertexBufferIndex();
		Element.MaxVertexIndex = Element.MinVertexIndex + Source.GetNumVertices() - 1;
		Element.PrimitiveUniformBuffer = Parent.Proxy->GetUniformBuffer();
#if UE_VERSION_OLDER_THAN(5, 5, 0)
		// The 5.4 passthrough VF binds Skin Cache / deformer streams from the batch element.
		Element.VertexFactoryUserData = const_cast<FSkinBatchVertexFactoryUserData*>(
			Parent.Object->GetVertexFactoryUserData(LOD, SectionIndex, ESkinVertexFactoryMode::Default));
#endif
		if (!Request.bMaterialPass)
		{
			auto* BuiltIn = Graph.AllocObject<FBuiltInData>();
			BuiltIn->UVs = VertexBuffer.GetTexCoordsSRV();
			BuiltIn->UVStride = VertexBuffer.GetNumTexCoords();
			if (Binding.Mask.IsValid()) BuiltIn->Mask = Binding.Mask->GetReferencedTexture();
			Element.UserData = BuiltIn;
		}
	}
	if (Batches.IsEmpty()) return false;
	DrawMaterials(Graph, View, Depth, Parent.Proxy, Request, RelativeToShadow, MoveTemp(Batches));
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

static void RenderCapture(FRDGBuilder& Graph, const FSceneView& View, const FRequest& Request, FParentMeshes& Parents)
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
			Parent->Resolve(View.Family->Scene, Request);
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
	FParentMeshes Parents;
	for (const auto& Pair : Requests)
		RenderCapture(Graph, View, Pair.Value, Parents);
}
}
#endif
