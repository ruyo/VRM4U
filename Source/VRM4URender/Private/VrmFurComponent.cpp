// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#include "VrmFurComponent.h"
#include "VrmFurSettings.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/Texture2D.h"
#include "Engine/SubsurfaceProfile.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/EngineVersionComparison.h"
#if WITH_EDITOR
#include "Editor.h"
#include "UObject/UnrealType.h"
#include "UObject/ObjectSaveContext.h"
#endif
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmMeshRedrawSceneProxyBase.h"
#include "VrmFurLayout.h"
#include "VrmFurVertexFactory.h"
#include "VrmFurWind.h"
#include "CachedGeometry.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/SkinnedAssetCommon.h"
#include "SceneInterface.h"
#include "PrimitiveSceneInfo.h"
#include "SceneView.h"
#include "RHIResourceUtils.h"
#include "GlobalShader.h"
#include "LocalVertexFactory.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "RenderGraphUtils.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "SceneManagement.h"
#include "SceneViewExtension.h"
#include "SkeletalMeshDeformerHelpers.h"
#include "SkeletalRenderPublic.h"
#include "TextureResource.h"

class FVrmFurProxy;

// One extension per world. Only render-thread resource callbacks mutate Proxies.
class FVrmFurExtension final : public FWorldSceneViewExtension
{
public:
	TArray<FVrmFurProxy*> Proxies;
	FVrmFurExtension(const FAutoRegister& AutoReg, UWorld* World) : FWorldSceneViewExtension(AutoReg, World) {}
	virtual void SetupViewFamily(FSceneViewFamily&) override {}
	virtual void SetupView(FSceneViewFamily&, FSceneView&) override {}
	virtual void BeginRenderViewFamily(FSceneViewFamily&) override {}
	virtual void PreRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family) override;
};
#endif

UVrmFurComponent::UVrmFurComponent()
{
	FinMaterial = FSoftObjectPath(TEXT("/VRM4U/Fur/M_VrmFurFin.M_VrmFurFin"));
	ProfileFinMaterial = FSoftObjectPath(TEXT("/VRM4U/Fur/MI_VrmFurFinSSSProfile.MI_VrmFurFinSSSProfile"));
	FuzzMaterial = FSoftObjectPath(TEXT("/VRM4U/Fur/MI_VrmFurBaseSSSProfile.MI_VrmFurBaseSSSProfile"));
}

void UVrmFurComponent::SetFurLength(float NewLength)
{
	Length = FMath::Clamp(NewLength, 0.f, 30.f);
	Segments = FVrmFurSettings::SegmentsForLength(Length);
	FurPreset = EVrmFurPreset::Custom;
}

void UVrmFurComponent::SetPresetValues(EVrmFurPreset NewPreset)
{
	FurPreset = NewPreset;
	if (NewPreset == EVrmFurPreset::Custom) return;
	const bool Short = NewPreset == EVrmFurPreset::Short;
	const bool Long = NewPreset == EVrmFurPreset::Long;
	Length = Short ? 0.5f : Long ? 6.f : 2.f;
	Segments = FVrmFurSettings::SegmentsForLength(Length);
	Density = Short ? 6.f : Long ? 3.f : 4.f;
	Width = Short ? 0.8f : Long ? 1.8f : 1.25f;
	FuzzStrength = Short ? 0.8f : Long ? 0.3f : 0.55f;
	Inertia = Short ? 0.12f : Long ? 0.8f : 0.4f;
}

void UVrmFurComponent::ApplyFurPreset(EVrmFurPreset Preset)
{
	SetPresetValues(Preset);
	RefreshRedraw();
}

void UVrmFurComponent::OnRegister()
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	if (GetWorld() && !IsRunningCommandlet())
	{
		static TMap<TWeakObjectPtr<UWorld>, TWeakPtr<FVrmFurExtension, ESPMode::ThreadSafe>> Worlds;
		auto& Weak = Worlds.FindOrAdd(GetWorld());
		Extension = Weak.Pin();
		if (!Extension)
		{
			Extension = FSceneViewExtensions::NewExtension<FVrmFurExtension>(GetWorld());
			Weak = Extension;
		}
	}
#endif
	Super::OnRegister();
#if WITH_EDITOR
	// PIE duplicates the mesh but drops its RF_DuplicateTransient MIDs.
	// Expose the actual overrides while the editor world is being copied.
	if (GetWorld() && GetWorld()->WorldType == EWorldType::Editor)
	{
		FEditorDelegates::BeginPIE.AddWeakLambda(this, [this](bool)
		{
			if (Base.IsEmpty()) return;
			bResumeAfterPIEStart = true;
			RestoreBase();
		});
		FEditorDelegates::PostPIEStarted.AddWeakLambda(this, [this](bool) { ResumeEditorMaterials(); });
		FEditorDelegates::CancelPIE.AddUObject(this, &ThisClass::ResumeEditorMaterials);
		FEditorDelegates::EndPIE.AddWeakLambda(this, [this](bool) { ResumeEditorMaterials(); });
	}
	// Never serialize a transient material override into a user's level.
	FEditorDelegates::PreSaveWorldWithContext.AddWeakLambda(this, [this](UWorld* World, FObjectPreSaveContext)
	{
		if (World == GetWorld()) RestoreBase();
	});
	FEditorDelegates::PostSaveWorldWithContext.AddWeakLambda(this, [this](UWorld* World, FObjectPostSaveContext)
	{
		if (World == GetWorld()) RefreshRedraw();
	});
#endif
}

#if WITH_EDITOR
void UVrmFurComponent::ResumeEditorMaterials()
{
	if (!bResumeAfterPIEStart) return;
	bResumeAfterPIEStart = false;
	RefreshRedraw();
}

void UVrmFurComponent::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
	// Update dependent values before the component is re-registered. No second redraw.
	const FName Name = Event.GetMemberPropertyName();
	if (Name == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, FurPreset))
	{
		SetPresetValues(FurPreset);
	}
	else if (Name == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Length))
	{
		SetFurLength(Length);
	}
	else if (Name == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Density) ||
		Name == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, FuzzStrength) ||
		Name == GET_MEMBER_NAME_CHECKED(UVrmFurComponent, Inertia))
	{
		FurPreset = EVrmFurPreset::Custom;
	}
	Super::PostEditChangeProperty(Event);
}

void UVrmFurComponent::PreEditChange(FProperty* PropertyThatWillChange)
{
	// FMaterialList compares material identities every tick. Creating new MIDs
	// on each mouse move rebuilds its rows and shifts the Details scroll offset.
	EditMaterials.Reset();
	if (IsRegistered() && CastField<FNumericProperty>(PropertyThatWillChange))
	{
		for (const auto& Pair : Base) EditMaterials.FindOrAdd(Pair.Key).Skin = Pair.Value.Get();
		for (const auto& Pair : Fins) EditMaterials.FindOrAdd(Pair.Key).Fin = Pair.Value.Get();
	}
	Super::PreEditChange(PropertyThatWillChange);
}
#endif

void UVrmFurComponent::OnUnregister()
{
#if WITH_EDITOR
	FEditorDelegates::BeginPIE.RemoveAll(this);
	FEditorDelegates::PostPIEStarted.RemoveAll(this);
	FEditorDelegates::CancelPIE.RemoveAll(this);
	FEditorDelegates::EndPIE.RemoveAll(this);
	bResumeAfterPIEStart = false;
	FEditorDelegates::PreSaveWorldWithContext.RemoveAll(this);
	FEditorDelegates::PostSaveWorldWithContext.RemoveAll(this);
#endif
	RestoreBase();
	Fins.Reset();
	Super::OnUnregister();
	Extension.Reset();
}

void UVrmFurComponent::RestoreBase()
{
	if (USkinnedMeshComponent* Source = AppliedSource.Get())
	{
		for (const auto& Pair : Base)
		{
			if (Source->GetMaterial(Pair.Key) == Pair.Value)
				Source->SetMaterial(Pair.Key, Previous.FindRef(Pair.Key));
		}
	}
	AppliedSource.Reset();
	Base.Reset();
	Previous.Reset();
}

void UVrmFurComponent::RefreshRedraw()
{
#if WITH_EDITOR
	if (bResumeAfterPIEStart) return;
	const auto Reuse = MoveTemp(EditMaterials);
#endif
	RestoreBase();
	Fins.Reset();
	Super::RefreshRedraw();
	USkinnedMeshComponent* Source = GetReadySourceMesh();
	if (!Extension || !Source || !IsRegistered()) return;
	AppliedSource = Source;
	const FVrmFurSettings Settings(*this);
	const bool bDrawFins = bEnableFin && Density > 0 && Length > 0;
	UMaterialInterface* ProfileParent = nullptr;
	UMaterialInterface* FinParent = nullptr;
	UMaterialInterface* BaseParent = (bEnableFuzz || bMatchPreviewSurface) ? FuzzMaterial.LoadSynchronous() : nullptr;
	const auto Slots = Source->GetMaterialSlotNames();
	for (int32 Index = 0; Index < FMath::Min(Slots.Num(), Source->GetNumMaterials()); ++Index)
	{
		UMaterialInterface* Original = Source->GetMaterial(Index);
		if (!Original || IsVrmNone(Original)) continue;
		const bool bSelected = IsSlotEnabled(Index, Slots[Index]);
		if (!bSelected && !bMatchPreviewSurface) continue;
		const bool bProfile = Original->GetShadingModels().HasShadingModel(MSM_SubsurfaceProfile);
		const bool bFuzz = bSelected && bEnableFuzz && FuzzStrength > 0;
		const bool bPreviewBase = bMatchPreviewSurface && bProfile &&
			(Original->GetBlendMode() == BLEND_Opaque || Original->GetBlendMode() == BLEND_Masked);
		auto Make = [&](UMaterialInterface* Parent, bool bFin)
		{
			UMaterialInstanceDynamic* MID = nullptr;
#if WITH_EDITOR
			if (const FEditMaterials* Cached = Reuse.Find(Index))
			{
				MID = (bFin ? Cached->Fin : Cached->Skin).Get();
				if (MID && MID->Parent != Parent) MID = nullptr;
			}
#endif
			if (!MID) MID = UMaterialInstanceDynamic::Create(Parent, this);
			MID->SetFlags(RF_Transient | RF_DuplicateTransient);
			// A profile is not a uniform parameter. Resolve the complete parent chain
			// before CopyMaterialUniformParameters initializes the render proxy.
			if (bProfile)
			{
				MID->SubsurfaceProfile = Original->GetSubsurfaceProfile_Internal();
				MID->bOverrideSubsurfaceProfile = true;
			}
			MID->CopyMaterialUniformParameters(Original);
			UTexture* Diffuse = nullptr;
			if (bProfile)
			{
				MID->SetScalarParameterValue(TEXT("FurDirectAlbedo"), 0.f);
			}
			else if (Original->GetTextureParameterValue(FMaterialParameterInfo(TEXT("gltf_tex_diffuse")), Diffuse) && Diffuse)
			{
				MID->SetTextureParameterValue(TEXT("mtoon_tex_MainTex"), Diffuse);
				if (bUseDiffuseAlbedo) MID->SetScalarParameterValue(TEXT("FurDirectAlbedo"), 1.f);
			}
			if (FurMask) MID->SetTextureParameterValue(TEXT("FurMask"), FurMask);
			if (StrandNoise) MID->SetTextureParameterValue(TEXT("StrandNoise"), StrandNoise);
			MID->SetScalarParameterValue(TEXT("UseNoise"), StrandNoise ? 1.f : 0.f);
			MID->SetScalarParameterValue(TEXT("FuzzStrength"), bFuzz ? FuzzStrength : 0.f);
			MID->SetScalarParameterValue(TEXT("RootBlend"), Settings.RootBlend);
			MID->SetScalarParameterValue(TEXT("RootAO"), Settings.RootAO);
			MID->SetScalarParameterValue(TEXT("StrandDensity"), StrandDensity);
			MID->SetScalarParameterValue(TEXT("Clumping"), Clumping);
			MID->SetScalarParameterValue(TEXT("Thickness"), Settings.Thickness);
			MID->SetVectorParameterValue(TEXT("TipColor"), TipColor);
			return MID;
		};
		if (bSelected && bDrawFins)
		{
			const bool bUseProfile = bProfile && !ProfileFinMaterial.IsNull();
			auto*& Parent = bUseProfile ? ProfileParent : FinParent;
			if (!Parent) Parent = (bUseProfile ? ProfileFinMaterial : FinMaterial).LoadSynchronous();
			if (Parent) Fins.Add(Index, Make(Parent, true));
		}
		if (BaseParent && (bFuzz || bPreviewBase))
		{
			Previous.Add(Index, Source->OverrideMaterials.IsValidIndex(Index) ? Source->OverrideMaterials[Index].Get() : nullptr);
			auto* MID = Make(BaseParent, false);
			Base.Add(Index, MID);
			Source->SetMaterial(Index, MID);
		}
	}
}

UMaterialInterface* UVrmFurComponent::GetSlotDefault(int32 Slot, UMaterialInterface* Source) const
{
	return bEnableFin ? Fins.FindRef(Slot).Get() : nullptr;
}

FBoxSphereBounds UVrmFurComponent::AdjustRedrawBounds(const FBoxSphereBounds& BoundsIn) const
{
	const FVrmFurSettings Settings(*this);
	const float WidthScale = Settings.UndercoatDensity > 0.f ? FMath::Clamp(UndercoatWidth, 1.f, 2.f) : 1.f;
	return BoundsIn.ExpandBy((FMath::Abs(Length) * 3 + FMath::Abs(Settings.Width) * FMath::Max(1.f,
		0.245f * (1.f + Settings.RootSpread) * WidthScale)) * GetComponentTransform().GetMaximumAxisScale());
}

#if !UE_VERSION_OLDER_THAN(5, 8, 0)

#include "ProfilingDebugging/RealtimeGPUProfiler.h"
#include "RHIGPUReadback.h"
DECLARE_GPU_STAT_NAMED(VrmFur, TEXT("VRM Fur Compute"));

class FVrmFinAreaCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FVrmFinAreaCS);
	SHADER_USE_PARAMETER_STRUCT(FVrmFinAreaCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_SRV(Buffer<float>, Rest)
		SHADER_PARAMETER_SRV(Buffer<float2>, UVs)
		SHADER_PARAMETER(uint32, UVCount)
		SHADER_PARAMETER_TEXTURE(Texture2D, Coverage)
		SHADER_PARAMETER_SAMPLER(SamplerState, MapSampler)
		SHADER_PARAMETER(float, MaxArea)
		SHADER_PARAMETER_SRV(Buffer<uint>, SourceIndices)
		SHADER_PARAMETER(uint32, FirstIndex)
		SHADER_PARAMETER(uint32, TriCount)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float>, Distribution)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM6); }
};
IMPLEMENT_GLOBAL_SHADER(FVrmFinAreaCS, "/VRM4UShaders/Private/VrmFur.usf", "BuildAreas", SF_Compute);

class FVrmFinRootsCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FVrmFinRootsCS);
	SHADER_USE_PARAMETER_STRUCT(FVrmFinRootsCS, FGlobalShader);
	class FCompact : SHADER_PERMUTATION_BOOL("FUR_COMPACT");
	using FPermutationDomain = TShaderPermutationDomain<FCompact>;
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_SRV(Buffer<uint>, SourceIndices)
		SHADER_PARAMETER_SRV(Buffer<float2>, UVs)
		SHADER_PARAMETER(uint32, FirstIndex)
		SHADER_PARAMETER(uint32, TriCount)
		SHADER_PARAMETER(uint32, UVCount)
		SHADER_PARAMETER(uint32, FinCount)
		SHADER_PARAMETER(uint32, GuardCount)
		SHADER_PARAMETER(uint32, Segments)
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<float>, Areas)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float4>, RootOutput)
		SHADER_PARAMETER(uint32, Flags)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float>, Positions)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float>, Coords)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM6); }
};
IMPLEMENT_GLOBAL_SHADER(FVrmFinRootsCS, "/VRM4UShaders/Private/VrmFur.usf", "BuildRoots", SF_Compute);

class FVrmFinCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FVrmFinCS);
	SHADER_USE_PARAMETER_STRUCT(FVrmFinCS, FGlobalShader);
	class FUndercoat : SHADER_PERMUTATION_BOOL("FUR_UNDERCOAT");
	class FCompact : SHADER_PERMUTATION_BOOL("FUR_COMPACT");
	using FPermutationDomain = TShaderPermutationDomain<FUndercoat, FCompact>;
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_SRV(Buffer<float>, Skinned)
		SHADER_PARAMETER_SRV(Buffer<float4>, Basis)
		SHADER_PARAMETER_SRV(Buffer<uint>, SourceIndices)
		SHADER_PARAMETER_SRV(Buffer<float2>, UVs)
		SHADER_PARAMETER_TEXTURE(Texture2D, LengthMap)
		SHADER_PARAMETER_TEXTURE(Texture2D, DirectionMap)
		SHADER_PARAMETER_SAMPLER(SamplerState, MapSampler)
		SHADER_PARAMETER(uint32, FirstIndex)
		SHADER_PARAMETER(uint32, UVCount)
		SHADER_PARAMETER(uint32, FinCount)
		SHADER_PARAMETER(uint32, GuardCount)
		SHADER_PARAMETER(FVector4f, Coat)
		SHADER_PARAMETER(uint32, Segments)
		SHADER_PARAMETER(uint32, Flags)
		SHADER_PARAMETER(FVector4f, Shape)
		SHADER_PARAMETER(FVector4f, Spring)
		SHADER_PARAMETER(FVector4f, Wind)
		SHADER_PARAMETER(FVector4f, Clock)
		SHADER_PARAMETER(FVector3f, Flow)
		SHADER_PARAMETER(FVector3f, Gravity)
		SHADER_PARAMETER(FVector3f, Eye)
		SHADER_PARAMETER(FMatrix44f, LocalMotion)
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<float4>, Roots)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, History)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float>, Positions)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float4>, Tangents)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float4>, RibbonState)
		SHADER_PARAMETER(uint32, StateOffset)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float>, Coords)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM6); }
};
IMPLEMENT_GLOBAL_SHADER(FVrmFinCS, "/VRM4UShaders/Private/VrmFur.usf", "Generate", SF_Compute);

// Persistent UAVs double as standard local vertex streams. No CPU mesh readback.
struct FVrmFinStream : FVertexBuffer
{
	TRefCountPtr<FRDGPooledBuffer> Pool;
	FRHIShaderResourceView* Init(FRDGBuilder& Graph, uint32 Stride, uint32 Count, EPixelFormat Format)
	{
		auto Desc = FRDGBufferDesc::CreateBufferDesc(Stride, Count);
		Desc.Usage |= BUF_VertexBuffer;
		Pool = Graph.ConvertToExternalBuffer(Graph.CreateBuffer(Desc, TEXT("VRM.Fur.Stream")));
		VertexBufferRHI = Pool->GetRHI();
		InitResource(Graph.RHICmdList);
		return Pool->GetOrCreateSRV(Graph.RHICmdList, FRHIBufferSRVCreateInfo(Format));
	}
};

// Only the layout needs to survive a device resource recreation. Release
// the CPU index array immediately after the upload, including shadow indices.
class FVrmFinIndices final : public FIndexBuffer
{
	const FVrmFurLayout Layout;
	const uint32 Prefix;
public:
	explicit FVrmFinIndices(const FVrmFurLayout& InLayout, uint32 InPrefix = 0)
		: Layout(InLayout), Prefix(InPrefix) {}

	virtual void InitRHI(FRHICommandListBase& Cmd) override
	{
		TArray<uint32> Indices;
		Layout.BuildIndices(Indices, Prefix);
		IndexBufferRHI = UE::RHIResourceUtils::CreateIndexBufferFromArray(Cmd, TEXT("VRM.Fur.Indices"),
			EBufferUsageFlags::Static, MakeConstArrayView(Indices));
	}
};

struct FVrmFinSection
{
	FVrmFinStream Position, Basis, UV;
	const uint32 ShadowRows;
	FVrmFinIndices Index, ShadowGuards;
	TUniquePtr<FLocalVertexFactory> Factory;
	TRefCountPtr<FRDGPooledBuffer> History, Roots;
	uint32 LastUpdate = MAX_uint32;
	const FVrmFurLayout Layout;
	bool bReady = false;
#if WITH_DEV_AUTOMATION_TESTS
	TUniquePtr<FRHIGPUBufferReadback> Readback;
#endif

	FVrmFinSection(FRDGBuilder& Graph, ERHIFeatureLevel::Type Level, const FVrmFurLayout& InLayout, bool bCompact, float ShadowLimit)
		: ShadowRows(InLayout.ShadowSteps(ShadowLimit)), Index(InLayout), ShadowGuards(InLayout, ShadowRows), Layout(InLayout)
	{
		// Compact mode uses ATTRIBUTE0 as an exact integer (ribbon << 3 | row), the tangent SRV
		// as a double-buffered ribbon state and the UV SRV as a static surface record.
		if (bCompact) Factory = MakeUnique<FVrmFurVertexFactory>(Level);
		else Factory = MakeUnique<FLocalVertexFactory>(Level, "FVrmFinSection");
		const uint32 Vertices = Layout.Vertices();
		FLocalVertexFactory::FDataType Data;
		Data.PositionComponentSRV = Position.Init(Graph, 4, bCompact ? Vertices : Vertices * 3, PF_R32_FLOAT);
		Data.PositionComponent = FVertexStreamComponent(&Position, 0, bCompact ? 4 : 12, bCompact ? VET_Float1 : VET_Float3);
		Data.TangentsSRV = Basis.Init(Graph, 16, bCompact ? Layout.StateElements() : Vertices * 2, PF_A32B32G32R32F);
		// UV0 surface, UV1 strand, UV2/3 seed and motion.
		constexpr uint32 UVCount = 4;
		Data.TextureCoordinatesSRV = UV.Init(Graph, 8, bCompact ? Layout.Total() * 2 : Vertices * UVCount, PF_G32R32F);
		Data.NumTexCoords = UVCount;
		Data.LightMapCoordinateIndex = 0;
		for (int32 I = 0; I < 2; ++I)
		{
			Data.TangentBasisComponents[I] = FVertexStreamComponent(&Basis, I * 16, 32, VET_Float4, EVertexStreamUsage::ManualFetch);
		}
		for (uint32 I = 0; I < UVCount / 2; ++I)
		{
			Data.TextureCoordinates.Add(FVertexStreamComponent(&UV, I * 16, UVCount * 8, VET_Float4, EVertexStreamUsage::ManualFetch));
		}
		Index.InitResource(Graph.RHICmdList);
		if (ShadowRows < Layout.Segments)
		{
			ShadowGuards.InitResource(Graph.RHICmdList);
		}
		Factory->SetData(Graph.RHICmdList, Data);
		Factory->InitResource(Graph.RHICmdList);
		UE_LOG(LogTemp, Verbose, TEXT("VRM Fur: %u guards + %u undercoat, %u triangles"),
			Layout.Guards, Layout.Undercoat, Layout.Triangles());
	}
	~FVrmFinSection()
	{
		Factory->ReleaseResource();
		if (ShadowRows < Layout.Segments) ShadowGuards.ReleaseResource();
		Index.ReleaseResource();
		Position.ReleaseResource();
		Basis.ReleaseResource();
		UV.ReleaseResource();
	}
};

class FVrmFurProxy final : public FVrmMeshRedrawSceneProxyBase
{
	TSharedPtr<FVrmFurExtension, ESPMode::ThreadSafe> Extension;
	FPrimitiveComponentId SourceId;
	const FSkeletalMeshRenderData* Expected;
	TArray<TUniquePtr<FVrmFinSection>> Sections;
	TArray<TArray<int32>> Slots;
	TArray<float> ShadowDefaults;
	FTextureReferenceRHIRef LengthTex, FlowTex, CoverageTex;
	FVector4f Shape, Spring, Coat;
	float UndercoatRatio;
	FVector Flow, Wind;
	bool bUseSceneWind;
	bool bCompact;
	float SceneWindScale;
	float Gravity, Frequency, Turbulence, Density;
	uint32 Steps;
	int32 CurrentLOD = INDEX_NONE;
	uint32 LastFrame = MAX_uint32;
	FMatrix LastMatrix = FMatrix::Identity;
	uint32 MissingFrames = 0;
public:
	FVrmFurProxy(const UVrmFurComponent& C, const USkinnedMeshComponent& Source, TConstArrayView<UMaterialInterface*> Materials,
		TSharedPtr<FVrmFurExtension, ESPMode::ThreadSafe> InExtension, const FVrmFurSettings& Settings)
		: FVrmMeshRedrawSceneProxyBase(C, Source, Materials), Extension(InExtension), SourceId(Source.GetPrimitiveSceneId()),
		Expected(Source.GetSkeletalMeshRenderData()), Shape(C.Length, Settings.Width, C.Variation, C.ViewCompensation),
		Spring(Settings.Stiffness, Settings.Damping, C.Inertia, Settings.MaxBend),
		Coat(Settings.RootSpread, Settings.UndercoatLength,
			FMath::Clamp(C.UndercoatWidth, .1f, 2.f), FMath::Clamp(C.UndercoatMotion, 0.f, 1.f)),
		UndercoatRatio(Settings.UndercoatDensity),
		Flow(C.Flow), Wind(C.WindDirection.GetSafeNormal() * Settings.WindStrength),
		bUseSceneWind(C.bUseSceneWind), SceneWindScale(Settings.SceneWindScale),
		Gravity(C.Gravity), Frequency(C.WindFrequency), Turbulence(C.Turbulence), Density(FMath::Clamp(C.Density, 0.f, 40.f)),
		Steps(FMath::Clamp(C.Segments, 1, 4))
	{
		bCompact = RHISupportsManualVertexFetch(GetScene().GetShaderPlatform()) &&
			!FParse::Param(FCommandLine::Get(), TEXT("VrmFurExpanded"));
		for (auto* Material : Materials)
		{
			// Only the two shipped fin parents implement this ShadowReplace mask.
			// Other materials, including arbitrary children, keep their full draw.
			float& Limit = ShadowDefaults.Add_GetRef(1.f);
			const auto* MID = Cast<UMaterialInstanceDynamic>(Material);
			if (Steps > 1 && CastsDynamicShadow() && MID && MID->Parent &&
				MID->GetBlendMode() == BLEND_Masked && MID->GetOpacityMaskClipValue() > 0.f)
			{
				const FString Parent = MID->Parent->GetPathName();
				if (Parent == TEXT("/VRM4U/Fur/M_VrmFurFin.M_VrmFurFin") ||
					Parent == TEXT("/VRM4U/Fur/MI_VrmFurFinSSSProfile.MI_VrmFurFinSSSProfile"))
				{
					if (const UMaterial* Master = MID->GetMaterial())
					{
						Master->GetScalarParameterValue(FMaterialParameterInfo(TEXT("FinShadowLength")), Limit);
					}
				}
			}
			if (Material && (Material->GetBlendMode() != BLEND_Masked || !Material->GetUsageByFlag(MATUSAGE_SkeletalMesh) ||
				!Material->GetUsageByFlag(MATUSAGE_MeshDeformer))) bCompact = false;
		}
		UE_LOG(LogTemp, Verbose, TEXT("VRM Fur: compact=%d"), bCompact);
		if (C.FurMask) CoverageTex = C.FurMask->TextureReference.TextureReferenceRHI;
		if (C.LengthMask) LengthTex = C.LengthMask->TextureReference.TextureReferenceRHI;
		if (C.FlowMap) FlowTex = C.FlowMap->TextureReference.TextureReferenceRHI;
		for (int32 Lod = 0; Lod < Expected->LODRenderData.Num(); ++Lod)
		{
			auto& LODSlots = Slots.AddDefaulted_GetRef();
			const FSkeletalMeshLODInfo* Info = Source.GetSkinnedAsset()->GetLODInfo(Lod);
			const auto& Parts = Expected->LODRenderData[Lod].RenderSections;
			for (int32 I = 0; I < Parts.Num(); ++I)
			{
				const int32 Mapped = Info && Info->LODMaterialMap.IsValidIndex(I) ? Info->LODMaterialMap[I] : INDEX_NONE;
				const int32 Slot = Materials.IsValidIndex(Mapped) ? Mapped : int32(Parts[I].MaterialIndex);
				LODSlots.Add(Materials.IsValidIndex(Slot) && Materials[Slot] ? Slot : INDEX_NONE);
			}
		}
	}
	virtual void CreateRenderThreadResources(FRHICommandListBase& Cmd) override
	{
		Extension->Proxies.AddUnique(this);
	}
	virtual void DestroyRenderThreadResources() override
	{
		Extension->Proxies.RemoveSingleSwap(this);
		Sections.Reset();
		CurrentLOD = INDEX_NONE;
	}
	virtual SIZE_T GetTypeHash() const override
	{
		static const uint8 Unique = 0;
		return reinterpret_cast<SIZE_T>(&Unique);
	}
	virtual uint32 GetMemoryFootprint() const override { return uint32(sizeof(*this) + GetRedrawAllocatedSize()); }
	virtual void SubmitSection(const FSectionDraw& Draw, int32 ViewIndex, FMeshBatch& Batch, FMeshElementCollector& Collector) const override
	{
		if (Batch.LODIndex != CurrentLOD || !Sections.IsValidIndex(Draw.SectionIndex)) return;
		const FVrmFinSection* S = Sections[Draw.SectionIndex].Get();
		if (!S || !S->bReady) return;
		Batch.VertexFactory = S->Factory.Get();
		Batch.bDisableBackfaceCulling = true;
		auto& E = Batch.Elements[0];
		E.IndexBuffer = &S->Index;
		E.FirstIndex = E.MinVertexIndex = 0;
		E.MaxVertexIndex = S->Layout.Vertices() - 1;
		E.NumPrimitives = S->Layout.Triangles();
		if (Batch.CastShadow && S->ShadowRows < Steps)
		{
			const FMaterial* Material = Draw.Material->GetMaterialNoFallback(GetScene().GetFeatureLevel());
			if (Material && Material->GetRenderingThreadShaderMap())
			{
				// Honor live MID overrides. If the prefix no longer covers the
				// mask, simply use the original draw for all passes.
				static const FMaterialParameterInfo LengthName(TEXT("FinShadowLength"));
				float Limit = ShadowDefaults[Draw.Slot];
				Draw.Material->GetScalarValue(LengthName, &Limit, FMaterialRenderContext(Draw.Material, *Material, false));
				if (S->Layout.ShadowSteps(Limit) <= S->ShadowRows)
				{
					auto& Shadow = Collector.AllocateMesh();
					Shadow = Batch;
					Shadow.bUseForMaterial = false;
					Shadow.bUseForDepthPass = false;
					Shadow.bUseAsOccluder = false;
					Shadow.Elements[0].IndexBuffer = &S->ShadowGuards;
					Shadow.Elements[0].NumPrimitives = 2 * S->Layout.Guards * S->ShadowRows;
					if (S->Layout.Undercoat)
					{
						auto& Inner = Shadow.Elements.Add_GetRef(E);
						Inner.FirstIndex = 6 * S->Layout.Guards * Steps;
						Inner.NumPrimitives = 2 * S->Layout.Undercoat;
					}
					Batch.CastShadow = false;
					Collector.AddMesh(ViewIndex, Shadow);
				}
			}
		}
		Collector.AddMesh(ViewIndex, Batch);
	}

	void Update(FRDGBuilder& Graph, FSceneViewFamily& Family, const FVrmFurWind& SceneWind)
	{
		if (&GetScene() != Family.Scene || LastFrame == Family.FrameNumber || Family.Views.IsEmpty()) return;
		for (auto& Section : Sections) if (Section) Section->bReady = false;
		const auto* SourceInfo = GetScene().GetPrimitiveSceneInfo(SourceId);
		if (!SourceInfo || !SourceInfo->Proxy || SourceInfo->Proxy->IsNaniteMesh()) return;
		// A caster outside the frustum may still affect a visible receiver. Keep
		// such passes alive and only skip if no eye or shadow can use this proxy.
		bool bNeeded = false;
		for (const FSceneView* View : Family.Views)
		{
			if (!SourceInfo->Proxy->IsShown(View)) continue;
			if (IsShadowCast(View) || (IsShown(View) && Family.EngineShowFlags.SkeletalMeshes &&
				View->GetCullingFrustum().IntersectBox(GetBounds().Origin, GetBounds().BoxExtent)))
			{
				bNeeded = true;
				break;
			}
		}
		if (!bNeeded) return;
		auto* Object = FSkeletalMeshDeformerHelpers::GetSkeletalMeshObject(Family.Scene, SourceId);
		if (!Object || !Object->HaveValidDynamicData() || &Object->GetSkeletalMeshRenderData() != Expected) return;
		FCachedGeometry Geometry;
		if (!Object->GetCachedGeometry(Graph, Geometry) || !Slots.IsValidIndex(Geometry.LODIndex) || !Object->LODInfo.IsValidIndex(Geometry.LODIndex))
		{
			if (++MissingFrames == 8) UE_LOG(LogTemp, Warning, TEXT("VRM Fur: no GPU geometry. Enable Compute Skin Cache or a Mesh Deformer on the source."));
			return;
		}
		MissingFrames = 0;
		if (CurrentLOD != Geometry.LODIndex)
		{
			Sections.Reset();
			CurrentLOD = Geometry.LODIndex;
			Sections.SetNum(Slots[CurrentLOD].Num());
		}
		const auto& RenderLOD = Expected->LODRenderData[CurrentLOD];
		const FMatrix Local = GetLocalToWorld();
		if (FMath::Abs(Local.Determinant()) < 1.e-9) return;
		const FMatrix Inv = Local.InverseFast();
		const FMatrix Motion = LastMatrix * Inv;
		const float Dt = Family.Time.GetDeltaWorldTimeSeconds();
		const float Time = float(Family.Time.GetWorldTimeSeconds());
		const FVector WorldWind = bUseSceneWind ? SceneWind.Resolve(Wind, SceneWindScale, Time * Frequency * 2.f * PI) : Wind;
		const FVector3f LocalWind = FVector3f(FVector(Inv.TransformVector(WorldWind)));
		const bool Reset = LastFrame + 1 != Family.FrameNumber || Dt > 0.15f || Motion.GetOrigin().SizeSquared() > 10000;
		LastFrame = Family.FrameNumber;
		LastMatrix = Local;
		auto* Shaders = GetGlobalShaderMap(GetScene().GetFeatureLevel());
		RDG_EVENT_SCOPE_STAT(Graph, VrmFur, "VRM.Fur");
		for (const auto& Part : Geometry.Sections)
		{
			const int32 I = int32(Part.SectionIndex);
			if (!Sections.IsValidIndex(I) || Slots[CurrentLOD][I] == INDEX_NONE || !Part.NumPrimitives || !Part.PositionBuffer ||
				!Part.IndexBuffer || !Part.UVsBuffer || !Part.UVsChannelCount) continue;
			const auto& Hidden = Object->LODInfo[CurrentLOD].HiddenMaterials;
			const int32 Slot = Slots[CurrentLOD][I];
			if ((Hidden.IsValidIndex(Slot) && Hidden[Slot]) || RenderLOD.RenderSections[I].bDisabled) continue;
			const uint32 MapFlags = (FlowTex ? 4u : 0u) | (LengthTex ? 8u : 0u);
			const bool New = !Sections[I];
			if (New)
			{
				auto* Rest = RenderLOD.StaticVertexBuffers.PositionVertexBuffer.GetSRV();
				if (!Rest) continue;
				const FVrmFurLayout Layout(Part.NumPrimitives, Density, Steps, UndercoatRatio);
				Sections[I] = MakeUnique<FVrmFinSection>(Graph, GetScene().GetFeatureLevel(), Layout, bCompact, ShadowDefaults[Slot]);
				auto* Areas = Graph.CreateBuffer(FRDGBufferDesc::CreateBufferDesc(4, Part.NumPrimitives), TEXT("VRM.Fur.Areas"));
				auto* P = Graph.AllocParameters<FVrmFinAreaCS::FParameters>();
				P->FirstIndex = Part.IndexBaseIndex;
				P->TriCount = Part.NumPrimitives;
				P->SourceIndices = Part.IndexBuffer;
				P->Rest = Rest;
				P->UVs = Part.UVsBuffer;
				P->UVCount = Part.UVsChannelCount;
				P->Coverage = CoverageTex ? CoverageTex->GetReferencedTexture() : GWhiteTexture->TextureRHI.GetReference();
				P->MapSampler = TStaticSamplerState<SF_Bilinear, AM_Wrap, AM_Wrap>::GetRHI();
				P->MaxArea = 100.f;
				P->Distribution = Graph.CreateUAV(Areas, PF_R32_FLOAT);
				FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("FinArea"), TShaderMapRef<FVrmFinAreaCS>(Shaders), P, FIntVector(1));
				// The CDF dies after this pass. Store only each ribbon's triangle, weights and immutable attributes.
				auto* Roots = Graph.CreateBuffer(FRDGBufferDesc::CreateBufferDesc(16, Layout.Total() * (MapFlags ? 2 : 1)), TEXT("VRM.Fur.Roots"));
				Sections[I]->Roots = Graph.ConvertToExternalBuffer(Roots);
				auto* R = Graph.AllocParameters<FVrmFinRootsCS::FParameters>();
				R->FirstIndex = Part.IndexBaseIndex;
				R->SourceIndices = Part.IndexBuffer;
				R->UVs = Part.UVsBuffer;
				R->UVCount = Part.UVsChannelCount;
				R->TriCount = Part.NumPrimitives;
				R->GuardCount = Layout.Guards;
				R->FinCount = Layout.Total();
				R->Segments = Layout.Segments;
				R->Flags = MapFlags;
				if (bCompact) R->Positions = Graph.CreateUAV(Graph.RegisterExternalBuffer(Sections[I]->Position.Pool), PF_R32_FLOAT);
				R->Areas = Graph.CreateSRV(Areas, PF_R32_FLOAT);
				R->RootOutput = Graph.CreateUAV(Roots, PF_A32B32G32R32F);
				R->Coords = Graph.CreateUAV(Graph.RegisterExternalBuffer(Sections[I]->UV.Pool), PF_R32_FLOAT);
				FVrmFinRootsCS::FPermutationDomain RootPermutation;
				RootPermutation.Set<FVrmFinRootsCS::FCompact>(bCompact);
				FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("FinRoots %u", Layout.Total()), TShaderMapRef<FVrmFinRootsCS>(Shaders, RootPermutation),
					R, FComputeShaderUtils::GetGroupCount(Layout.Total(), 64));
				auto* History = Graph.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(16, Layout.HistoryElements()), TEXT("VRM.Fur.Spring"));
				Sections[I]->History = Graph.ConvertToExternalBuffer(History);
			}
			auto& S = *Sections[I];
			auto* P = Graph.AllocParameters<FVrmFinCS::FParameters>();
			P->Skinned = Part.PositionBuffer;
			P->Basis = Part.TangentBuffer ? Part.TangentBuffer : RenderLOD.StaticVertexBuffers.StaticMeshVertexBuffer.GetTangentsSRV();
			if (!P->Basis) continue;
			// A deformer may publish tangent data separately from FCachedGeometry.
			bool bLiveBasis = Part.TangentBuffer != nullptr;
			if (!bLiveBasis)
			{
				if (auto* Buffer = FSkeletalMeshDeformerHelpers::GetAllocatedTangentBuffer(Graph, Object, CurrentLOD))
				{
					const auto& Pool = Graph.ConvertToExternalBuffer(Buffer);
					P->Basis = Pool->GetOrCreateSRV(Graph.RHICmdList, FRHIBufferSRVCreateInfo(PF_R16G16B16A16_SNORM));
					bLiveBasis = true;
				}
			}
			P->UVs = Part.UVsBuffer;
			P->UVCount = Part.UVsChannelCount;
			P->SourceIndices = Part.IndexBuffer;
			P->FirstIndex = Part.IndexBaseIndex;
			P->FinCount = S.Layout.Total();
			P->GuardCount = S.Layout.Guards;
			P->Coat = Coat;
			P->Segments = Steps;
			P->Flags = ((New || Reset || S.LastUpdate + 1 != LastFrame) ? 1u : 0u) | (bLiveBasis ? 2u : 0u) | MapFlags;
			P->LengthMap = LengthTex ? LengthTex->GetReferencedTexture() : GWhiteTexture->TextureRHI.GetReference();
			P->DirectionMap = FlowTex ? FlowTex->GetReferencedTexture() : GWhiteTexture->TextureRHI.GetReference();
			P->MapSampler = TStaticSamplerState<SF_Bilinear, AM_Wrap, AM_Wrap>::GetRHI();
			P->Clock = FVector4f(Dt, Time, Frequency, Turbulence);
			P->Shape = Shape;
			P->Spring = Spring;
			P->Flow = FVector3f(Flow);
			P->Eye = FVector3f(FVector(Inv.TransformPosition(Family.Views[0]->ViewMatrices.GetViewOrigin())));
			P->Gravity = FVector3f(FVector(Inv.TransformVector(FVector(0,0,-Gravity))));
			P->Wind = FVector4f(LocalWind, 0);
			P->LocalMotion = FMatrix44f(Motion);
			P->Roots = Graph.CreateSRV(Graph.RegisterExternalBuffer(S.Roots), PF_A32B32G32R32F);
			// Both dispatches share these UAVs but touch disjoint ribbon ranges.
			// Only guard 0 writes the header. Keep the final graphics transition.
			const auto Disjoint = ERDGUnorderedAccessViewFlags::SkipBarrier;
			P->History = Graph.CreateUAV(Graph.RegisterExternalBuffer(S.History), PF_Unknown, Disjoint);
			auto* Pos = Graph.RegisterExternalBuffer(S.Position.Pool);
			auto* Basis = Graph.RegisterExternalBuffer(S.Basis.Pool);
			auto* UV = Graph.RegisterExternalBuffer(S.UV.Pool);
			if (bCompact)
			{
				P->RibbonState = Graph.CreateUAV(Basis, PF_A32B32G32R32F, Disjoint);
				P->StateOffset = S.Layout.StateOffset(LastFrame);
			}
			else
			{
				P->Positions = Graph.CreateUAV(Pos, PF_R32_FLOAT, Disjoint);
				P->Tangents = Graph.CreateUAV(Basis, PF_A32B32G32R32F, Disjoint);
				P->Coords = Graph.CreateUAV(UV, PF_R32_FLOAT, Disjoint);
			}
			auto Dispatch = [&](bool bInner, uint32 Count)
			{
				if (!Count) return;
				FVrmFinCS::FPermutationDomain Permutation;
				Permutation.Set<FVrmFinCS::FUndercoat>(bInner);
				Permutation.Set<FVrmFinCS::FCompact>(bCompact);
				TShaderMapRef<FVrmFinCS> Shader(Shaders, Permutation);
				auto* Params = Graph.AllocParameters<FVrmFinCS::FParameters>();
				*Params = *P;
				FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("FinGenerate %s %u", bInner ? TEXT("Undercoat") : TEXT("Guard"), Count),
					Shader, Params, FComputeShaderUtils::GetGroupCount(Count, 64));
			};
			Dispatch(false, S.Layout.Guards);
			Dispatch(true, S.Layout.Undercoat);
			S.LastUpdate = LastFrame;
			for (auto* Buffer : { Pos, Basis, UV })
				Graph.UseExternalAccessMode(Buffer, ERHIAccess::VertexOrIndexBuffer | ERHIAccess::SRVGraphics);
			S.bReady = true;
#if WITH_DEV_AUTOMATION_TESTS
			if (FParse::Param(FCommandLine::Get(), TEXT("VrmFurAudit")))
			{
				if (S.Readback && !S.Readback->IsReady()) continue;
				if (S.Readback)
				{
					const FVector4f* State = static_cast<const FVector4f*>(S.Readback->Lock(48));
					if (State)
					{
						UE_LOG(LogTemp, Display, TEXT("FurAudit N=%u Frame=%u X=%.3f V=%.3f Bend=%.5f Rate=%.5f WindX=%.4f"),
							S.Layout.Total(), LastFrame, Local.GetOrigin().X, State[0].W, State[0].X, State[1].X, WorldWind.X);
						S.Readback->Unlock();
					}
				}
				else S.Readback = MakeUnique<FRHIGPUBufferReadback>(TEXT("VRM.Fur.Audit"));
				S.Readback->ResetReady();
				AddEnqueueCopyPass(Graph, S.Readback.Get(), Graph.RegisterExternalBuffer(S.History), 48);
			}
#endif
		}
	}
};

void FVrmFurExtension::PreRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family)
{
	if (!Family.Scene || Proxies.IsEmpty()) return;
	FVrmFurWind SceneWind;
	for (const auto* Source : Family.Scene->GetWindSources_RenderThread())
	{
		if (Source) SceneWind.Add(*Source);
	}
	for (auto* Proxy : Proxies) Proxy->Update(Graph, Family, SceneWind);
}
#endif

FPrimitiveSceneProxy* UVrmFurComponent::CreateRedrawProxy(const USkinnedMeshComponent& Source,
	TConstArrayView<UMaterialInterface*> Materials) const
{
#if !UE_VERSION_OLDER_THAN(5, 8, 0)
	if (Extension && bEnableFin && Density > 0.f && Length > 0.f)
	{
		return new FVrmFurProxy(*this, Source, Materials, Extension, FVrmFurSettings(*this));
	}
#endif
	return nullptr;
}
