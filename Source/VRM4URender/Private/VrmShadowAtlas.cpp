#include "VrmShadowAtlas.h"

#if !UE_VERSION_OLDER_THAN(5, 5, 0)
#include "GlobalShader.h"
#include "PixelShaderUtils.h"
#include "RenderGraphUtils.h"

// MeshShadow and the shadow atlas share the projection texture layout and upload pass.
namespace VrmShadowAtlas
{
class FMetadataPS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FMetadataPS);
	SHADER_USE_PARAMETER_STRUCT(FMetadataPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Rows)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FMetadataPS, "/VRM4UShaders/Private/VrmShadowAtlas.usf", "CopyMetadataPS", SF_Pixel);

void WriteMetadata(FRDGBuilder& Graph, FRDGTextureRef Meta, TConstArrayView<FVector4f> Rows, ERenderTargetLoadAction LoadAction)
{
	check(Rows.Num() > 0 && Rows.Num() % Columns == 0 && Rows.Num() <= Columns * MaxTiles);
	auto* P = Graph.AllocParameters<FMetadataPS::FParameters>();
	P->Rows = Graph.CreateSRV(CreateStructuredBuffer(Graph, TEXT("VRM.ShadowRows"), sizeof(FVector4f), Rows.Num(), Rows.GetData(), Rows.Num() * sizeof(FVector4f)));
	P->RenderTargets[0] = FRenderTargetBinding(Meta, LoadAction);
	auto* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	TShaderMapRef<FMetadataPS> Shader(ShaderMap);
	FPixelShaderUtils::AddFullscreenPass(Graph, ShaderMap, RDG_EVENT_NAME("VRM.ShadowProjectionData"), Shader, P,
		FIntRect(0,0,Columns,Rows.Num() / Columns));
}
}
#endif

#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmSceneCaptureComponent.h"
#include "Components/LightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "LightSceneProxy.h"
#include "ScenePrivate.h"
#include "SceneViewExtension.h"
#include "ShadowRendering.h"
#include "VirtualShadowMaps/VirtualShadowMapCacheManager.h"
#include "VirtualShadowMaps/VirtualShadowMapClipmap.h"
#include "TextureResource.h"

namespace VrmShadowAtlas
{
struct FRequest
{
	FTextureRenderTargetResource* Mask = nullptr;
	TMap<const ULightComponent*, uint8> MaskLights;
	uint8 AutoChannels = 0;
	uint8 AllLocalChannels = 0;
	uint8 AtlasChannels = 0;
	uint8 PCFChannels = 0;
	FTextureRenderTargetResource* Depth = nullptr;
	FTextureRenderTargetResource* Metadata = nullptr;
	const ULightComponent* LightIdentity = nullptr; // Comparison only on the render thread.
	bool bAuto = false;
	float Distance = 0;
	FBox Bounds{ForceInit};
};

struct FCaptures
{
	TMap<const FSceneViewFamily*, FRequest> Families;
};
}
RDG_REGISTER_BLACKBOARD_STRUCT(VrmShadowAtlas::FCaptures);
namespace VrmShadowAtlas
{

// A snapshot belongs to exactly one invocation of CaptureScene (including deferred captures).
class FExtension final : public ISceneViewExtension
{
public:
	explicit FExtension(const FRequest& InRequest) : Request(InRequest) {}
	void PreRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family) override
	{
		if (Request.Mask)
		{
			AddClearRenderTargetPass(Graph, RegisterExternalTexture(Graph, Request.Mask->GetRenderTargetTexture(), TEXT("VRM.ShadowMask")), FLinearColor::White);
		}
		if (Request.Depth)
		{
			const auto Depth = RegisterExternalTexture(Graph, Request.Depth->GetRenderTargetTexture(), TEXT("VRM.ShadowDepth"));
			const auto Meta = RegisterExternalTexture(Graph, Request.Metadata->GetRenderTargetTexture(), TEXT("VRM.ShadowProjections"));
			AddClearRenderTargetPass(Graph, Depth, FLinearColor(-1,0,0,0));
			AddClearRenderTargetPass(Graph, Meta, FLinearColor::Black);
		}
		Graph.Blackboard.GetOrCreate<FCaptures>().Families.Add(&Family, Request);
	}
private:
	FRequest Request;
};

enum class ESource : uint8 { Cascade = 1, Spot, Cube, Clipmap, LocalVSM };

struct FTile
{
	ESource Source = ESource::Cascade;
	FRDGTextureRef Texture = nullptr;
	FMatrix RelativeToShadow = FMatrix::Identity;
	FMatrix44f InverseFace{FMatrix44f::Identity};
	FVector4f SourceRect{0, 0, 1, 1};
	FVector4f Crop{0, 0, 1, 1};
	float SplitNear = 0, SplitFar = FLT_MAX, FadeStart = FLT_MAX;
	int32 Id = -1, Mip = 0;
};

class FDepthPS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FDepthPS);
	SHADER_USE_PARAMETER_STRUCT(FDepthPS, FGlobalShader);
	class FMode : SHADER_PERMUTATION_INT("SOURCE_MODE", 4);
	using FPermutationDomain = TShaderPermutationDomain<FMode>;
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FVector4f, Destination)
		SHADER_PARAMETER(FVector4f, SourceRect)
		SHADER_PARAMETER(FMatrix44f, InverseFace)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, DepthMap)
		SHADER_PARAMETER_RDG_TEXTURE(TextureCube<float>, DepthCube)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointSampler)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<uint>, PageTable)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2DArray<uint>, PhysicalPool)
		SHADER_PARAMETER(FIntPoint, TableOffset)
		SHADER_PARAMETER(int32, BaseMip)
		SHADER_PARAMETER(int32, SinglePage)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FDepthPS, "/VRM4UShaders/Private/VrmShadowAtlas.usf", "CopyDepthPS", SF_Pixel);

static const FLightSceneInfo* SelectLight(const FScene& Scene, const FRequest& Request)
{
	if (Request.bAuto)
	{
		return Scene.SimpleDirectionalLight;
	}
	if (Request.LightIdentity)
	{
		for (auto It = Scene.Lights.CreateConstIterator(); It; ++It)
		{
			const FLightSceneInfo* Info = It->LightSceneInfo;
			if (Info && Info->Proxy->GetLightComponent() == Request.LightIdentity)
			{
				return Info;
			}
		}
	}
	return nullptr;
}

static TArray<FVector, TInlineAllocator<8>> GetCropCorners(const FRequest& Request, const FViewInfo& View)
{
	TArray<FVector, TInlineAllocator<8>> Result;
	for (int32 Index = 0; Index < 8; ++Index)
	{
		if (Request.Bounds.IsValid)
		{
			const FVector& A = Request.Bounds.Min;
			const FVector& B = Request.Bounds.Max;
			Result.Add(FVector(Index & 1 ? B.X : A.X, Index & 2 ? B.Y : A.Y, Index & 4 ? B.Z : A.Z));
			continue;
		}
		const double X = Index & 1 ? 1 : -1, Y = Index & 2 ? 1 : -1;
		const FMatrix& Inv = View.ViewMatrices.GetInvViewProjectionMatrix();
		const FVector4 A = Inv.TransformFVector4(FVector4(X, Y, 1, 1));
		const FVector4 B = Inv.TransformFVector4(FVector4(X, Y, 0.5, 1));
		const FVector Near = FVector(A) / A.W;
		const FVector Ray = FVector(B) / B.W - Near;
		const double Along = FVector::DotProduct(Ray, View.GetViewDirection());
		const double NearDistance = FVector::DotProduct(Near - View.ViewMatrices.GetViewOrigin(), View.GetViewDirection());
		Result.Add((Index & 4) && Along > UE_SMALL_NUMBER ? Near + Ray * (FMath::Max(0., Request.Distance - NearDistance) / Along) : Near);
	}
	return Result;
}

static bool GatherVirtual(const FVisibleLightInfo& Visible, const FViewInfo& View, bool bDirectional,
	const FRequest& Request, TArray<FTile>& Tiles, bool bCrop = true)
{
	const FVector Origin = View.ViewMatrices.GetViewOrigin();
	const auto Corners = bCrop ? GetCropCorners(Request, View) : TArray<FVector, TInlineAllocator<8>>();
	auto Append = [&](const FVirtualShadowMapPerLightCacheEntry& Cache, bool bClipmap)
	{
		if (Cache.GetVirtualShadowMapId() < 0) return;
		for (int32 Index = 0; Index < Cache.ShadowMapEntries.Num(); ++Index)
		{
			const auto& Projection = Cache.ShadowMapEntries[Index].ProjectionData;
			FTile Tile;
			Tile.Source = bClipmap ? ESource::Clipmap : ESource::LocalVSM;
			Tile.Id = Cache.GetVirtualShadowMapId() + Index;
			Tile.Mip = bClipmap ? 0 : Projection.MinMipLevel;
			Tile.RelativeToShadow = FTranslationMatrix(Origin + FVector(Projection.PreViewTranslationHigh) +
				FVector(Projection.PreViewTranslationLow)) * FMatrix(Projection.TranslatedWorldToShadowUVMatrix);
			if (bClipmap && bCrop)
			{
				FBox2D UV(ForceInit);
				for (const FVector& Corner : Corners)
				{
					const FVector4 P = Tile.RelativeToShadow.TransformFVector4(FVector4(Corner - Origin, 1));
					UV += FVector2D(P.X / P.W, P.Y / P.W);
				}
				const double Dim = VSM_VIRTUAL_MAX_RESOLUTION_XY;
				auto Snap = [Dim](double V, bool bMax)
				{
					const double Texel = FMath::Clamp(V, 0., 1.) * Dim;
					return (bMax ? FMath::CeilToDouble(Texel) : FMath::FloorToDouble(Texel)) / Dim;
				};
				const FVector2D Lo(Snap(UV.Min.X, false), Snap(UV.Min.Y, false));
				const FVector2D Hi(Snap(UV.Max.X, true), Snap(UV.Max.Y, true));
				if (Hi.X <= Lo.X || Hi.Y <= Lo.Y) continue;
				Tile.Crop = FVector4f(Lo.X, Lo.Y, Hi.X-Lo.X, Hi.Y-Lo.Y);
			}
			Tiles.Add(Tile);
		}
	};
	if (bDirectional)
	{
		for (const auto& Clipmap : Visible.VirtualShadowMapClipmaps)
		{
			if (Clipmap && Clipmap->GetDependentView() == &View && !Clipmap->IsFirstPersonShadow())
			{
				Append(*Clipmap->GetCacheEntry(), true);
				break;
			}
		}
	}
	else
	{
		for (const FProjectedShadowInfo* Shadow : Visible.AllProjectedShadows)
		{
			if (Shadow && Shadow->VirtualShadowMapPerLightCacheEntry.IsValid())
			{
				Append(*Shadow->VirtualShadowMapPerLightCacheEntry, false);
				break;
			}
		}
	}
	return !Tiles.IsEmpty();
}

static void GatherConventional(FRDGBuilder& Graph, const FVisibleLightInfo& Visible, const FViewInfo& View,
	bool bDirectional, const FLightSceneInfo& Light, TArray<FTile>& Tiles)
{
	const FVector Origin = View.ViewMatrices.GetViewOrigin();
	const FMatrix ClipToUV = FScaleMatrix(FVector(0.5, -0.5, 1)) * FTranslationMatrix(FVector(0.5, 0.5, 0));
	for (const FProjectedShadowInfo* S : Visible.ShadowsToProject)
	{
		if (!S || !S->bWholeSceneShadow || S->HasVirtualShadowMap() || !S->RenderTargets.DepthTarget ||
			S->bRayTracedDistanceField || (S->DependentView && S->DependentView != &View)) continue;
		FTile Tile;
		Tile.Texture = Graph.RegisterExternalTexture(S->RenderTargets.DepthTarget);
		if (S->bOnePassPointLightShadow)
		{
			for (const FMatrix& Face : S->OnePassShadowViewProjectionMatrices)
			{
				Tile.Source = ESource::Cube;
				Tile.RelativeToShadow = FTranslationMatrix(Origin - FVector(Light.Proxy->GetPosition())) * Face * ClipToUV;
				Tile.InverseFace = FMatrix44f(Face.Inverse());
				Tiles.Add(Tile);
			}
			continue;
		}
		const FIntPoint Extent = Tile.Texture->Desc.Extent;
		Tile.SourceRect = FVector4f(float(S->X + S->BorderSize)/Extent.X, float(S->Y + S->BorderSize)/Extent.Y,
			float(S->ResolutionX)/Extent.X, float(S->ResolutionY)/Extent.Y);
		Tile.RelativeToShadow = FTranslationMatrix(Origin + S->PreShadowTranslation) * FMatrix(S->TranslatedWorldToClipInnerMatrix) *
			FScaleMatrix(FVector(1, 1, S->InvMaxSubjectDepth)) * ClipToUV;
		Tile.Source = bDirectional ? ESource::Cascade : ESource::Spot;
		if (bDirectional)
		{
			Tile.SplitNear = S->CascadeSettings.SplitNear;
			Tile.SplitFar = S->CascadeSettings.SplitFar;
			Tile.FadeStart = S->CascadeSettings.FadePlaneLength > 0 ? S->CascadeSettings.FadePlaneOffset : Tile.SplitFar;
		}
		Tiles.Add(Tile);
	}
	Tiles.StableSort([](const FTile& A, const FTile& B){ return A.SplitNear < B.SplitNear; });
}

static FIntPoint TableOffset(const FVirtualShadowMapUniformParameters& UB, const FTile& T)
{
	uint32 Slots = 1;
#if !UE_VERSION_OLDER_THAN(5, 9, 0)
	Slots = FMath::RoundUpToPowerOfTwo(uint32(VSM_MAX_SINGLE_PAGE_SHADOW_MAPS) /
		(uint32(VSM_LEVEL0_DIM_PAGES_XY) * VSM_LEVEL0_DIM_PAGES_XY) + 1u);
#endif
	if (uint32(T.Id) < VSM_MAX_SINGLE_PAGE_SHADOW_MAPS)
	{
		const uint32 Width = Slots * VSM_LEVEL0_DIM_PAGES_XY;
		return FIntPoint(T.Id % Width, T.Id / Width);
	}
	const uint32 Id = uint32(T.Id) - VSM_MAX_SINGLE_PAGE_SHADOW_MAPS + Slots;
	FIntPoint Base((Id & UB.PageTableRowMask) * VSM_PAGE_TABLE_TEX2D_SIZE_X,
		(Id >> UB.PageTableRowShift) * VSM_PAGE_TABLE_TEX2D_SIZE_Y);
	if (T.Mip > 0)
	{
		const uint32 Mask = VSM_LEVEL0_DIM_PAGES_XY - 1;
		Base += FIntPoint(Mask & (Mask << (VSM_MAX_MIP_LEVELS - T.Mip)), VSM_LEVEL0_DIM_PAGES_XY);
	}
	return Base;
}

static void DrawAtlas(FPostOpaqueRenderParameters& Parameters, const FRequest* Request, int32 Quality)
{
	FRDGBuilder& Graph = *Parameters.GraphBuilder;
	const FViewInfo& View = *Parameters.View;
	auto Depth = RegisterExternalTexture(Graph, Request->Depth->GetRenderTargetTexture(), TEXT("VRM.ShadowDepth"));
	auto Meta = RegisterExternalTexture(Graph, Request->Metadata->GetRenderTargetTexture(), TEXT("VRM.ShadowProjections"));
	auto* Renderer = static_cast<FSceneRenderer*>(static_cast<FSceneRendererBase*>(View.Family->GetSceneRenderer()));
	const auto* Light = SelectLight(*Renderer->Scene, *Request);
	if (!Light || !Renderer->VisibleLightInfos.IsValidIndex(Light->Id)) return;
	const auto& Visible = Renderer->VisibleLightInfos[Light->Id];
	const int32 ViewIndex = Renderer->Views.IndexOfByPredicate([&View](const FViewInfo& V){ return &V == &View; });
	if (ViewIndex == INDEX_NONE) return;
	const bool bDirectional = Light->Proxy->GetLightType() == LightType_Directional;
	const auto* UB = Renderer->VirtualShadowMapArray.IsAllocated() ?
		Renderer->VirtualShadowMapArray.GetUniformBuffer(ViewIndex)->GetContents() : nullptr;
	TArray<FTile> Tiles;
	if (!UB || !GatherVirtual(Visible, View, bDirectional, *Request, Tiles))
	{
		GatherConventional(Graph, Visible, View, bDirectional, *Light, Tiles);
	}
	if (Tiles.IsEmpty() || Tiles.Num() > MaxTiles) return;

	const int32 Grid = FMath::CeilToInt(FMath::Sqrt(float(Tiles.Num())));
	const int32 GridRows = FMath::DivideAndRoundUp(Tiles.Num(), Grid);
	const FIntPoint Size = Depth->Desc.Extent;
	if (Size.X < Grid || Size.Y < GridRows) return;
	TArray<FVector4f> Rows;
	Rows.SetNumZeroed(Columns * Tiles.Num());
	const FVector Origin = View.ViewMatrices.GetViewOrigin();
	const FVector3f High(Origin), Low(Origin - FVector(High));
	auto* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	for (int32 I = 0; I < Tiles.Num(); ++I)
	{
		const auto& T = Tiles[I];
		const FIntPoint Cell(I % Grid, I / Grid);
		const FIntRect Rect(Cell.X * Size.X / Grid, Cell.Y * Size.Y / GridRows,
			(Cell.X + 1) * Size.X / Grid, (Cell.Y + 1) * Size.Y / GridRows);
		auto* P = Graph.AllocParameters<FDepthPS::FParameters>();
		P->Destination = FVector4f(Rect.Min.X, Rect.Min.Y, Rect.Width(), Rect.Height());
		P->SourceRect = T.Texture ? T.SourceRect : T.Crop;
		int32 Mode = 0;
		if (T.Source == ESource::Cube)
		{
			Mode = 1;
			P->DepthCube = T.Texture;
			P->PointSampler = TStaticSamplerState<SF_Point>::GetRHI();
			P->InverseFace = T.InverseFace;
		}
		else if (T.Texture)
		{
			P->DepthMap = T.Texture;
		}
		else
		{
			Mode = T.Source == ESource::Clipmap ? 2 : 3;
			P->PageTable = UB->PageTable;
			P->PhysicalPool = UB->PhysicalPagePool;
			P->TableOffset = TableOffset(*UB, T);
			P->BaseMip = T.Mip;
			P->SinglePage = uint32(T.Id) < VSM_MAX_SINGLE_PAGE_SHADOW_MAPS;
		}
		P->RenderTargets[0] = FRenderTargetBinding(Depth, ERenderTargetLoadAction::ELoad);
		FDepthPS::FPermutationDomain Permutation;
		Permutation.Set<FDepthPS::FMode>(Mode);
		TShaderMapRef<FDepthPS> Shader(ShaderMap, Permutation);
		FPixelShaderUtils::AddFullscreenPass(Graph, ShaderMap, RDG_EVENT_NAME("VRM.ShadowDepth.Tile%d", I), Shader, P, Rect);

		FVector4f* Row = Rows.GetData() + I * Columns;
		Row[0] = FVector4f(Tiles.Num(), int32(T.Source), T.SplitNear, T.SplitFar);
		Row[1] = P->Destination;
		Row[2] = T.Crop;
		for (int32 R = 0; R < 4; ++R)
		{
			Row[3+R] = FVector4f(T.RelativeToShadow.M[R][0], T.RelativeToShadow.M[R][1],
				T.RelativeToShadow.M[R][2], T.RelativeToShadow.M[R][3]);
		}
		Row[7] = FVector4f(High, Quality); // XYZ: view origin high; W: effective PCF quality.
		Row[8] = FVector4f(Low, 0);
		Row[9] = FVector4f(FVector3f(View.GetViewDirection()), T.FadeStart);
	}
	WriteMetadata(Graph, Meta, Rows, ERenderTargetLoadAction::ELoad);
}

class FNativeVisibilityPS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FNativeVisibilityPS);
	SHADER_USE_PARAMETER_STRUCT(FNativeVisibilityPS, FGlobalShader);
	class FSource : SHADER_PERMUTATION_INT("MASK_SOURCE",3);
	using FPermutationDomain = TShaderPermutationDomain<FSource>;
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, ReceiverDepth)
		SHADER_PARAMETER(FVector4f, ScreenRect)
		SHADER_PARAMETER(FVector2f, InvOutputSize)
		SHADER_PARAMETER(FVector3f, ViewDirection)
		SHADER_PARAMETER(int32, Quality)
		SHADER_PARAMETER(int32, NumProjections)
		SHADER_PARAMETER(int32, PointLight)
		SHADER_PARAMETER(float, CubeDepthRounding)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Projections)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Shadow2D)
		SHADER_PARAMETER_RDG_TEXTURE(TextureCube<float>, ShadowCube)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<uint>, PageTable)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2DArray<uint>, PhysicalPool)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FNativeVisibilityPS,"/VRM4UShaders/Private/VrmShadowMask.usf","NativeVisibilityPS",SF_Pixel);

class FMaskAccumulatePS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FMaskAccumulatePS);
	SHADER_USE_PARAMETER_STRUCT(FMaskAccumulatePS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, ReceiverDepth)
		SHADER_PARAMETER(FVector4f, ScreenRect)
		SHADER_PARAMETER(FVector2f, InvOutputSize)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, Visibility)
		SHADER_PARAMETER(FVector3f, Channels)
		SHADER_PARAMETER(FVector4f, PositionInvRadius)
		SHADER_PARAMETER(FVector4f, DirectionFalloff)
		SHADER_PARAMETER(FVector2f, SpotAngles)
		SHADER_PARAMETER(float, LightLuminance)
		SHADER_PARAMETER(int32, LightKind)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FMaskAccumulatePS,"/VRM4UShaders/Private/VrmShadowMask.usf","AccumulatePS",SF_Pixel);

class FMaskResolvePS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FMaskResolvePS);
	SHADER_USE_PARAMETER_STRUCT(FMaskResolvePS,FGlobalShader);
	class FAtlas : SHADER_PERMUTATION_BOOL("USE_CAPTURE_ATLAS");
	using FPermutationDomain = TShaderPermutationDomain<FAtlas>;
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters,)
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, ReceiverDepth)
		SHADER_PARAMETER(FVector4f, ScreenRect)
		SHADER_PARAMETER(FVector2f, InvOutputSize)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, Numerator)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, Denominator)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, DepthAtlas)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, Metadata)
		SHADER_PARAMETER(FVector3f, AtlasHardChannels)
		SHADER_PARAMETER(FVector3f, AtlasFilteredChannels)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
};
IMPLEMENT_GLOBAL_SHADER(FMaskResolvePS,"/VRM4UShaders/Private/VrmShadowMask.usf","ResolvePS",SF_Pixel);

static FVector3f MaskChannels(uint8 Bits)
{
	return FVector3f((Bits & 1) != 0, (Bits & 2) != 0, (Bits & 4) != 0);
}

static void DrawMask(FPostOpaqueRenderParameters& Params, const FRequest& Request, int32 Quality)
{
	FRDGBuilder& Graph = *Params.GraphBuilder;
	const FViewInfo& View = *Params.View;
	auto* Renderer = static_cast<FSceneRenderer*>(static_cast<FSceneRendererBase*>(View.Family->GetSceneRenderer()));
	const int32 ViewIndex = Renderer->Views.IndexOfByPredicate([&View](const FViewInfo& V){ return &V == &View; });
	if (ViewIndex == INDEX_NONE || !Params.DepthTexture) return;
	const bool bUseAtlas = Request.AtlasChannels && Request.Depth;
	if (!bUseAtlas && Request.MaskLights.IsEmpty() && !Request.AutoChannels && !Request.AllLocalChannels) return;
	auto Output = RegisterExternalTexture(Graph, Request.Mask->GetRenderTargetTexture(), TEXT("VRM.ShadowMask"));
	const FIntPoint Size = Output->Desc.Extent;
	const FIntRect Rect(FIntPoint::ZeroValue,Size);
	const auto* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	auto SetupView = [&](auto* P)
	{
		P->View = View.ViewUniformBuffer;
		P->ReceiverDepth = Params.DepthTexture;
		P->InvOutputSize = FVector2f(1.f / Size.X, 1.f / Size.Y);
		P->ScreenRect = FVector4f(View.ViewRect.Min.X, View.ViewRect.Min.Y, View.ViewRect.Width(), View.ViewRect.Height());
	};
	auto MakeBuffer = [&](EPixelFormat Format, const TCHAR* Name, FClearValueBinding Clear)
	{
		auto Tex = Graph.CreateTexture(FRDGTextureDesc::Create2D(Size, Format, Clear, TexCreate_ShaderResource | TexCreate_RenderTargetable),Name);
		AddClearRenderTargetPass(Graph,Tex,Clear.GetClearColor());
		return Tex;
	};
	auto Numerator = MakeBuffer(PF_A32B32G32R32F,TEXT("VRM.MaskWeightedVisibility"),FClearValueBinding::Black);
	auto Denominator = MakeBuffer(PF_A32B32G32R32F,TEXT("VRM.MaskLightWeights"),FClearValueBinding::Black);
	const auto* UB = Renderer->VirtualShadowMapArray.IsAllocated() ?
		Renderer->VirtualShadowMapArray.GetUniformBuffer(ViewIndex)->GetContents() : nullptr;
	for (auto It = Renderer->Scene->Lights.CreateConstIterator(); It; ++It)
	{
		const FLightSceneInfo* Light = It->LightSceneInfo;
		if (!Light) continue;
		uint8 Bits = Request.MaskLights.FindRef(Light->Proxy->GetLightComponent());
		if (Light == Renderer->Scene->SimpleDirectionalLight) Bits |= Request.AutoChannels;
		const int32 Type = Light->Proxy->GetLightType();
		if (Type == LightType_Point || Type == LightType_Spot || Type == LightType_Rect)
			Bits |= Request.AllLocalChannels;
		if (!Bits || !Renderer->VisibleLightInfos.IsValidIndex(Light->Id)) continue;
		const auto& Visible = Renderer->VisibleLightInfos[Light->Id];
		const bool bDirectional = Type == LightType_Directional;
		TArray<FTile> Tiles;
		if (!UB || !GatherVirtual(Visible,View,bDirectional,Request,Tiles,false))
			GatherConventional(Graph,Visible,View,bDirectional,*Light,Tiles);

		// Depth maps may occupy different physical textures; a cube or all VSM levels share one.
		TMap<FRDGTextureRef,TArray<FVector4f>> Groups;
		for (const auto& T : Tiles)
		{
			auto& Rows = Groups.FindOrAdd(T.Texture);
			for (int32 Row=0; Row<4; ++Row)
				Rows.Add(FVector4f(T.RelativeToShadow.M[Row][0],T.RelativeToShadow.M[Row][1],T.RelativeToShadow.M[Row][2],T.RelativeToShadow.M[Row][3]));
			Rows.Add(T.Source == ESource::Cube ? FVector4f(FVector3f(FVector(Light->Proxy->GetPosition())-View.ViewMatrices.GetViewOrigin()),0) : T.SourceRect);
			Rows.Add(FVector4f(T.SplitNear,T.SplitFar,T.FadeStart,int32(T.Source)));
			FIntPoint Offset = T.Texture ? FIntPoint::ZeroValue : TableOffset(*UB,T);
			Rows.Add(FVector4f(Offset.X,Offset.Y,T.Mip,uint32(T.Id) < VSM_MAX_SINGLE_PAGE_SHADOW_MAPS));
		}
		// Channels sharing a light and filter reuse its visibility pass. Only mixed modes need two passes.
		const uint8 Filtered = Quality > 1 ? Bits & Request.PCFChannels : 0;
		for (const bool bFiltered : {false, true})
		{
			const uint8 ModeChannels = bFiltered ? Filtered : Bits & ~Filtered;
			if (!ModeChannels) continue;
			auto Visibility = MakeBuffer(PF_R16F,TEXT("VRM.MaskLightVisibility"),FClearValueBinding::White);
			for (const auto& Group : Groups)
			{
				auto* P = Graph.AllocParameters<FNativeVisibilityPS::FParameters>();
				SetupView(P);
				P->NumProjections = Group.Value.Num()/7;
				P->Projections = Graph.CreateSRV(CreateStructuredBuffer(Graph,TEXT("VRM.MaskProjections"),sizeof(FVector4f),Group.Value.Num(),Group.Value.GetData(),Group.Value.Num()*sizeof(FVector4f)));
				P->Quality = bFiltered ? Quality : 1;
				P->PointLight = Type == LightType_Point;
				P->ViewDirection = FVector3f(View.GetViewDirection());
				const int32 Mode = !Group.Key ? 2 : Group.Key->Desc.IsTextureCube() ? 1 : 0;
				if (Mode == 2) { P->PageTable = UB->PageTable; P->PhysicalPool = UB->PhysicalPagePool; }
				else if (Mode == 1)
				{
					P->ShadowCube = Group.Key;
					const EPixelFormat Format = Group.Key->Desc.Format;
					P->CubeDepthRounding = bFiltered && Type == LightType_Point && Format == PF_ShadowDepth &&
						GPixelFormats[Format].BlockBytes == 2 ? 0.5f / 65535.f : 0.f;
				}
				else P->Shadow2D = Group.Key;
				P->RenderTargets[0] = FRenderTargetBinding(Visibility,ERenderTargetLoadAction::ELoad);
				FNativeVisibilityPS::FPermutationDomain Permutation;
				Permutation.Set<FNativeVisibilityPS::FSource>(Mode);
				FPixelShaderUtils::AddFullscreenPass(Graph,ShaderMap,RDG_EVENT_NAME("VRM.NativeShadow"),TShaderMapRef<FNativeVisibilityPS>(ShaderMap,Permutation),P,Rect,
					TStaticBlendState<CW_RED,BO_Min,BF_One,BF_One>::GetRHI());
			}
			FLightRenderParameters LightParams{};
			Light->Proxy->GetLightShaderParameters(LightParams);
			auto* P = Graph.AllocParameters<FMaskAccumulatePS::FParameters>();
			SetupView(P);
			P->Channels = MaskChannels(ModeChannels);
			P->Visibility = Visibility;
			P->LightKind = bDirectional ? 0 : Type == LightType_Spot ? 2 : Type == LightType_Rect ? 3 : 1;
			P->PositionInvRadius = FVector4f(FVector3f(LightParams.WorldPosition + View.ViewMatrices.GetPreViewTranslation()),LightParams.InvRadius);
			P->DirectionFalloff = FVector4f(LightParams.Direction,LightParams.FalloffExponent);
			P->SpotAngles = LightParams.SpotAngles;
			P->LightLuminance = FMath::Max(LightParams.Color.GetLuminance(),0.f);
			P->RenderTargets[0] = FRenderTargetBinding(Numerator,ERenderTargetLoadAction::ELoad);
			P->RenderTargets[1] = FRenderTargetBinding(Denominator,ERenderTargetLoadAction::ELoad);
			FPixelShaderUtils::AddFullscreenPass(Graph,ShaderMap,RDG_EVENT_NAME("VRM.AccumulateShadow"),TShaderMapRef<FMaskAccumulatePS>(ShaderMap),P,Rect,
				TStaticBlendState<CW_RGB,BO_Add,BF_One,BF_One,BO_Add,BF_One,BF_Zero,CW_RGB,BO_Add,BF_One,BF_One>::GetRHI());
		}
	}
	auto* P = Graph.AllocParameters<FMaskResolvePS::FParameters>();
	SetupView(P);
	P->Numerator = Numerator;
	P->Denominator = Denominator;
	P->AtlasHardChannels = MaskChannels(Request.AtlasChannels & ~Request.PCFChannels);
	P->AtlasFilteredChannels = MaskChannels(Request.AtlasChannels & Request.PCFChannels);
	if (bUseAtlas)
	{
		P->DepthAtlas = RegisterExternalTexture(Graph,Request.Depth->GetRenderTargetTexture(),TEXT("VRM.ShadowDepth"));
		P->Metadata = RegisterExternalTexture(Graph,Request.Metadata->GetRenderTargetTexture(),TEXT("VRM.ShadowProjections"));
	}
	P->RenderTargets[0] = FRenderTargetBinding(Output,ERenderTargetLoadAction::ENoAction);
	FMaskResolvePS::FPermutationDomain Permutation;
	Permutation.Set<FMaskResolvePS::FAtlas>(bUseAtlas);
	FPixelShaderUtils::AddFullscreenPass(Graph,ShaderMap,RDG_EVENT_NAME("VRM.ResolveShadowMask"),TShaderMapRef<FMaskResolvePS>(ShaderMap,Permutation),P,Rect);
}
void PostOpaque(FPostOpaqueRenderParameters& Parameters)
{
	if (!Parameters.View || !Parameters.View->bIsSceneCapture || !Parameters.GraphBuilder) return;
	FRDGBuilder& Graph = *Parameters.GraphBuilder;
	const auto* Captures = Graph.Blackboard.Get<FCaptures>();
	const FViewInfo& View = *Parameters.View;
	const FRequest* Request = Captures ? Captures->Families.Find(View.Family) : nullptr;
	if (!Request) return;
	// With shadows disabled, leave the zero-tile table from PreRenderViewFamily in place.
	static const auto* ShadowQuality = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.ShadowQuality"));
	const int32 Quality = FMath::Clamp(ShadowQuality->GetValueOnRenderThread(), 0, 5);
	if (Quality == 0) return;
	if (Request->Depth) DrawAtlas(Parameters, Request, Quality);
	if (Request->Mask) DrawMask(Parameters, *Request, Quality);
}
} // namespace VrmShadowAtlas

void UVrmSceneCaptureComponent2D::UpdateSceneCaptureContents(FSceneInterface* Scene, ISceneRenderBuilder& SceneRenderBuilder)
{
	using namespace VrmShadowAtlas;
	if (!RT_ShadowDepth && !RT_ShadowMask)
	{
		Super::UpdateSceneCaptureContents(Scene, SceneRenderBuilder);
		return;
	}
	if (RT_ShadowProjectionData && (RT_ShadowProjectionData == RT_ShadowDepth || RT_ShadowProjectionData == TextureTarget ||
		RT_ShadowProjectionData == RT_BaseColor || RT_ShadowProjectionData == RT_Normal || RT_ShadowProjectionData == RT_MRS ||
		RT_ShadowProjectionData == RT_Depth || RT_ShadowProjectionData == RT_CustomDepth || RT_ShadowProjectionData == RT_CustomStencil))
	{
		ShadowLightSelectionError = TEXT("Assign a projection data render target separate from the other capture outputs.");
		ShadowProjectionData = nullptr;
		Super::UpdateSceneCaptureContents(Scene, SceneRenderBuilder);
		return;
	}
	FRequest Request;
	if (RT_ShadowDepth)
	{
		if (!RT_ShadowProjectionData && !AutoShadowProjectionData)
		{
			AutoShadowProjectionData = NewObject<UTextureRenderTarget2D>(this, NAME_None, RF_Transient);
		}
		ShadowProjectionData = RT_ShadowProjectionData ? RT_ShadowProjectionData : AutoShadowProjectionData;
		if (ShadowProjectionData->SizeX != Columns || ShadowProjectionData->SizeY != MaxTiles ||
			ShadowProjectionData->GetFormat() != PF_A32B32G32R32F || ShadowProjectionData->IsSRGB() ||
			!ShadowProjectionData->GetResource())
		{
			ShadowProjectionData->InitCustomFormat(Columns, MaxTiles, PF_A32B32G32R32F, true);
			ShadowProjectionData->UpdateResourceImmediate(true);
		}
		if (RT_ShadowDepth->GetFormat() != PF_R32_FLOAT)
		{
			RT_ShadowDepth->InitCustomFormat(RT_ShadowDepth->SizeX, RT_ShadowDepth->SizeY, PF_R32_FLOAT, true);
			RT_ShadowDepth->UpdateResourceImmediate(true);
		}
		Request.Depth = RT_ShadowDepth->GameThread_GetRenderTargetResource();
		Request.Metadata = ShadowProjectionData->GameThread_GetRenderTargetResource();
	}
	else
	{
		ShadowProjectionData = nullptr;
	}
	Request.Distance = FMath::Max(1.f, ShadowCaptureDistance);
	if (IsValid(ShadowBoundsComponent) && ShadowBoundsComponent->GetWorld() == GetWorld())
	{
		Request.Bounds = ShadowBoundsComponent->Bounds.GetBox();
	}
	ShadowLightSelectionError.Reset();
	Request.bAuto = ShadowLightSelection == EVrmShadowLightSelection::AutoDirectional;
	if (ShadowLightSelection == EVrmShadowLightSelection::Component)
	{
		if (IsValid(TargetLightComponent) && TargetLightComponent->IsRegistered() && TargetLightComponent->GetWorld() == GetWorld())
		{
			Request.LightIdentity = TargetLightComponent;
		}
		else
		{
			ShadowLightSelectionError = TEXT("Select a registered light component in this world.");
		}
	}
	else if (ShadowLightSelection == EVrmShadowLightSelection::ComponentTag)
	{
		int32 Matches = 0;
		if (!ShadowLightTag.IsNone())
		{
			for (TActorIterator<AActor> It(GetWorld()); It && Matches < 2; ++It)
			{
				TInlineComponentArray<ULightComponent*> Lights(*It);
				for (ULightComponent* Light : Lights)
				{
					if (Light->IsRegistered() && Light->ComponentHasTag(ShadowLightTag))
					{
						Request.LightIdentity = Light;
						++Matches;
					}
				}
			}
		}
		if (Matches != 1)
		{
			Request.LightIdentity = nullptr;
			ShadowLightSelectionError = Matches == 0 ? TEXT("No registered light matches the component tag.") :
				TEXT("Multiple lights match the component tag.");
		}
	}
	if (RT_ShadowMask)
	{
		if (RT_ShadowMask == TextureTarget || RT_ShadowMask == RT_ShadowDepth || RT_ShadowMask == RT_ShadowProjectionData ||
			RT_ShadowMask == RT_BaseColor || RT_ShadowMask == RT_Normal || RT_ShadowMask == RT_MRS ||
			RT_ShadowMask == RT_Depth || RT_ShadowMask == RT_CustomDepth || RT_ShadowMask == RT_CustomStencil)
		{
			ShadowLightSelectionError = TEXT("Assign a separate render target for the RGB shadow mask.");
		}
		else
		{
			// Manual captures may run before the first viewport tick.
			FIntPoint BaseSize = UnscaledViewSize;
			if (BaseSize.X <= 0 || BaseSize.Y <= 0)
			{
				if (TextureTarget) BaseSize = FIntPoint(TextureTarget->SizeX, TextureTarget->SizeY);
			}
			FIntPoint MaskSize(RT_ShadowMask->SizeX, RT_ShadowMask->SizeY);
			if (BaseSize.X > 0 && BaseSize.Y > 0)
			{
				MaskSize.X = FMath::Max(1, FMath::FloorToInt(BaseSize.X / FMath::Max(1.f, ShadowMaskResolutionDivisorX)));
				MaskSize.Y = FMath::Max(1, FMath::FloorToInt(BaseSize.Y / FMath::Max(1.f, ShadowMaskResolutionDivisorY)));
			}
			if (RT_ShadowMask->IsSRGB() || (RT_ShadowMask->GetFormat() != PF_B8G8R8A8 &&
				RT_ShadowMask->GetFormat() != PF_FloatRGBA && RT_ShadowMask->GetFormat() != PF_A32B32G32R32F))
			{
				RT_ShadowMask->InitCustomFormat(MaskSize.X, MaskSize.Y, PF_B8G8R8A8, true);
				RT_ShadowMask->UpdateResourceImmediate(true);
			}
			else if (RT_ShadowMask->SizeX != MaskSize.X || RT_ShadowMask->SizeY != MaskSize.Y)
			{
				RT_ShadowMask->ResizeTarget(MaskSize.X, MaskSize.Y);
			}
			Request.Mask = RT_ShadowMask->GameThread_GetRenderTargetResource();
			const FVrmShadowMaskChannel* Channels[] = { &ShadowMaskR, &ShadowMaskG, &ShadowMaskB };
			for (int32 Index = 0; Index < 3; ++Index)
			{
				const auto& Channel = *Channels[Index];
				const uint8 Bit = 1u << Index;
				if (Channel.bPCF) Request.PCFChannels |= Bit;
				if (Channel.Source == EVrmShadowMaskSource::AutoDirectional) Request.AutoChannels |= Bit;
				if (Channel.Source == EVrmShadowMaskSource::AllLocalLights) Request.AllLocalChannels |= Bit;
				if (Channel.Source == EVrmShadowMaskSource::CapturedAtlas) Request.AtlasChannels |= Bit;
				if (Channel.Source == EVrmShadowMaskSource::Component && IsValid(Channel.Component) &&
					Channel.Component->IsRegistered() && Channel.Component->GetWorld() == GetWorld())
				{
					Request.MaskLights.FindOrAdd(Channel.Component.Get()) |= Bit;
				}
				if ((Channel.Source == EVrmShadowMaskSource::ComponentTag || Channel.Source == EVrmShadowMaskSource::AllWithComponentTag) && !Channel.ComponentTag.IsNone())
				{
					TArray<ULightComponent*> Matches;
					for (TActorIterator<AActor> It(GetWorld()); It; ++It)
					{
						TInlineComponentArray<ULightComponent*> Lights(*It);
						for (auto* Light : Lights)
							if (Light->IsRegistered() && Light->ComponentHasTag(Channel.ComponentTag)) Matches.Add(Light);
					}
					if (Channel.Source == EVrmShadowMaskSource::AllWithComponentTag || Matches.Num() == 1)
						for (auto* Light : Matches) Request.MaskLights.FindOrAdd(Light) |= Bit;
				}
			}
		}
	}
	auto Extension = MakeShared<FExtension, ESPMode::ThreadSafe>(Request);
	SceneViewExtensions.Add(Extension);
	TGuardValue<FEngineShowFlags> RestoreFlags(ShowFlags, ShowFlags);
	TGuardValue<bool> SeparateRenderer(bRenderInMainRenderer, false);
	TGuardValue<ESceneCaptureUnlitViewmode> LitMode(UnlitViewmode, ESceneCaptureUnlitViewmode::Disabled);
	ShowFlags.SetLighting(true);
	ShowFlags.SetDirectLighting(true);
	ShowFlags.SetDeferredLighting(true);
	ShowFlags.SetDynamicShadows(true);
	Super::UpdateSceneCaptureContents(Scene, SceneRenderBuilder);
	SceneViewExtensions.Remove(Extension);
}
#endif
