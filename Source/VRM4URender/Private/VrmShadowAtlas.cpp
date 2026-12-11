#include "VrmShadowAtlas.h"
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmSceneCaptureComponent.h"
#include "Components/LightComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "LightSceneProxy.h"
#include "PixelShaderUtils.h"
#include "RenderGraphUtils.h"
#include "ScenePrivate.h"
#include "SceneViewExtension.h"
#include "ShadowRendering.h"
#include "VirtualShadowMaps/VirtualShadowMapCacheManager.h"
#include "VirtualShadowMaps/VirtualShadowMapClipmap.h"
#include "TextureResource.h"

namespace VrmShadowAtlas
{
constexpr int32 Columns = 10;
constexpr int32 MaxTiles = 64;

struct FRequest
{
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
		const auto Depth = RegisterExternalTexture(Graph, Request.Depth->GetRenderTargetTexture(), TEXT("VRM.ShadowDepth"));
		const auto Meta = RegisterExternalTexture(Graph, Request.Metadata->GetRenderTargetTexture(), TEXT("VRM.ShadowProjections"));
		AddClearRenderTargetPass(Graph, Depth, FLinearColor(-1,0,0,0));
		AddClearRenderTargetPass(Graph, Meta, FLinearColor::Black);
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
	const FRequest& Request, TArray<FTile>& Tiles)
{
	const FVector Origin = View.ViewMatrices.GetViewOrigin();
	const auto Corners = GetCropCorners(Request, View);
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
			if (bClipmap)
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
#if UE_VERSION_NEWER_THAN_OR_EQUAL(5, 9, 0)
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
	auto* P = Graph.AllocParameters<FMetadataPS::FParameters>();
	P->Rows = Graph.CreateSRV(CreateStructuredBuffer(Graph, TEXT("VRM.ShadowRows"), sizeof(FVector4f), Rows.Num(), Rows.GetData(), Rows.Num() * sizeof(FVector4f)));
	P->RenderTargets[0] = FRenderTargetBinding(Meta, ERenderTargetLoadAction::ELoad);
	TShaderMapRef<FMetadataPS> Shader(ShaderMap);
	FPixelShaderUtils::AddFullscreenPass(Graph, ShaderMap, RDG_EVENT_NAME("VRM.ShadowProjectionData"), Shader, P,
		FIntRect(0,0,Columns,Tiles.Num()));
}
} // namespace VrmShadowAtlas

void UVrmSceneCaptureComponent2D::UpdateSceneCaptureContents(FSceneInterface* Scene, ISceneRenderBuilder& SceneRenderBuilder)
{
	using namespace VrmShadowAtlas;
	if (!RT_ShadowDepth)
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
	FRequest Request;
	Request.Depth = RT_ShadowDepth->GameThread_GetRenderTargetResource();
	Request.Metadata = ShadowProjectionData->GameThread_GetRenderTargetResource();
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
