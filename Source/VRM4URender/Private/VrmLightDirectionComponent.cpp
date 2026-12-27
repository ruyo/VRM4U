// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "VrmLightDirectionComponent.h"
#include "Misc/EngineVersionComparison.h"

#if !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
#include "VrmLightDirectionTLV.h"
#include "VrmLightDirectionSample.h"
#include "Components/PrimitiveComponent.h"
#include "GameTime.h"
#include "LightSceneProxy.h"
#include "RenderUtils.h"
#include "ScenePrivate.h"
#include "SceneRendererInterface.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GlobalShader.h"
#include "RHIGPUReadback.h"
#include "RenderGraphUtils.h"
#include "SceneInterface.h"
#include "SceneViewExtension.h"
#include "ShaderParameterStruct.h"

namespace VrmLightDirection
{
using FSample = TSharedPtr<FVrmLightDirectionSample, ESPMode::ThreadSafe>;

struct FPoint
{
	FVector Position;
	float WeightOrChannels;
	FSample Sample;
	FQuat4f Offset;
	FQuat4f Fallback;
	float FallbackYaw;
	float MaxPitch;
	float Alpha;
	bool bSourceChanged;
};

struct FBatch
{
	TArray<FPoint> Points;
	FRDGTextureHandle FirstTexture;
	uint64 Serial = 0;
	bool bCameraCut = false;
	mutable bool bProcessed = false;

	void Invalidate() const
	{
		for (const FPoint& Point : Points)
		{
			// Keep the last orientation if the first view after a cut is not usable.
			if (bCameraCut)
			{
				Point.Sample->bResetRotation = true;
				continue;
			}
			Point.Sample->Rotations.SafeRelease();
			Point.Sample->Publish(Serial, FVector3f::ZeroVector);
		}
	}
};

struct FFamilyData : ISceneViewFamilyExtentionData
{
	inline static const TCHAR* const GSubclassIdentifier = TEXT("VRM4U.LightDirection");
	virtual const TCHAR* GetSubclassIdentifier() const override { return GSubclassIdentifier; }

	FBatch TLV;
	FBatch Direct;
};

struct FPending
{
	FRHIGPUBufferReadback Buffer{TEXT("VRM.LightDirection")};
	TArray<FSample> Samples;
	uint64 Serial = 0;

	// Before 5.8 the fence is reset by EnqueueCopy, not when its RDG pass is added.
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	TAtomic<bool> bCopySubmitted{false};
#endif

	void Poll()
	{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
		if (!bCopySubmitted.Load()) return;
#endif
		if (Samples.IsEmpty() || !Buffer.IsReady()) return;
		const auto* Data = static_cast<const FVector4f*>(Buffer.Lock(Samples.Num() * sizeof(FVector4f)));
		for (int32 I = 0; I < Samples.Num(); ++I)
			Samples[I]->Publish(Serial, Data ? FVector3f(Data[I]) : FVector3f::ZeroVector);
		if (Data) Buffer.Unlock();
		Samples.Reset();
	}
};

class FVrmLightDirectionCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FVrmLightDirectionCS);
	SHADER_USE_PARAMETER_STRUCT(FVrmLightDirectionCS, FGlobalShader);

	class FDirect : SHADER_PERMUTATION_BOOL("VRM_DIRECT_LIGHTS");
	using FPermutationDomain = TShaderPermutationDomain<FDirect>;

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FSceneUniformParameters, Scene)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, ActiveLights)
		SHADER_PARAMETER(uint32, LightCount)
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, InnerLighting)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, OuterLighting)
		SHADER_PARAMETER_SAMPLER(SamplerState, VolumeSampler)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Points)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Previous)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, Rotations)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, Results)
		SHADER_PARAMETER(uint32, PointCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		const FPermutationDomain Permutation(Parameters.PermutationId);
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5)
			&& (!Permutation.Get<FDirect>() || UseGPUScene(Parameters.Platform));
	}
};
IMPLEMENT_GLOBAL_SHADER(FVrmLightDirectionCS, "/VRM4UShaders/Private/VrmLightDirection.usf", "MainCS", SF_Compute);

// The forward light grid is built after PreRenderBasePass. GPUScene already contains
// light geometry, but not the active IDs, photometric color, type or channel mask.
static void SetDirectLights(FRDGBuilder& Graph, const FSceneView& View, FVrmLightDirectionCS::FParameters& Params)
{
	const FScene* Scene = View.Family->Scene->GetRenderScene();
	const int32 MaxId = Scene->GPUScene.GetMaxLightId();
	TArray<FVector4f> Lights;
	Lights.Reserve(Scene->Lights.Num());
	for (auto It = Scene->Lights.CreateConstIterator(); It; ++It)
	{
		const FLightSceneInfo* Info = It->LightSceneInfo;
		if (!Info || !Info->Proxy) continue;
#if UE_VERSION_OLDER_THAN(5, 8, 0)
		const int32 Id = Info->Id;
#else
		const int32 Id = Info->Id.GetIndex();
#endif
		if (Id < 0 || Id >= MaxId) continue;
		const FLightSceneProxy& Proxy = *Info->Proxy;
		const uint8 Channels = Proxy.GetLightingChannelMask();
		// Rect lights are approximated at their center. Use color before the area normalization.
		const float Weight = Proxy.GetColor().GetLuminance();
		if (!Channels || !(Weight > 0.f) || !FMath::IsFinite(Weight)) continue;
		Lights.Emplace(float(Id), Weight, float(Proxy.GetLightType()), float(Channels));
	}

	Params.Scene = GetSceneUniformBufferRef(Graph, View);
	Params.LightCount = Lights.Num();
	if (Lights.IsEmpty()) Lights.Emplace(0, 0, 0, 0);
	Params.ActiveLights = Graph.CreateSRV(CreateStructuredBuffer(Graph, TEXT("VRM.LightDirection.ActiveLights"),
		sizeof(FVector4f), Lights.Num(), Lights.GetData(), Lights.Num() * sizeof(FVector4f)));
}

static uint8 GetChannels(const USceneComponent& Sensor)
{
	for (auto* Node = Sensor.GetAttachParent(); Node; Node = Node->GetAttachParent())
	{
		if (const auto* Primitive = Cast<UPrimitiveComponent>(Node))
			return GetLightingChannelMaskForStruct(Primitive->LightingChannels);
	}
	return GetDefaultLightingChannelMask();
}

static void Dispatch(FRDGBuilder& Graph, const FSceneView& View, const FBatch& Data, bool bDirect, FPending* Readback)
{
	FRDGTextureRef Inner = nullptr, Outer = nullptr;
	if (!View.Family->EngineShowFlags.DirectLighting ||
		(bDirect && (!UseGPUScene(View.GetShaderPlatform()) || !View.Family->Scene->GetRenderScene())) ||
		(!bDirect && !VrmLightDirectionTLV::FindBeforeBlur(Graph, Data.FirstTexture, Inner, Outer)))
	{
		Data.Invalidate();
		return;
	}

	const int32 Count = Data.Points.Num();
	// Pack settings with the position. Each previous index belongs to this registration,
	// not to its (possibly changed) position in the new batch.
	TArray<FVector4f> Points;
	Points.Reserve(Count * (bDirect ? 5 : 4));
	TRefCountPtr<FRDGPooledBuffer> Previous;
	for (const FPoint& Point : Data.Points)
	{
		auto& Sample = *Point.Sample;
		if (!Previous && !Point.bSourceChanged) Previous = Sample.Rotations;
		const int32 Index = !Point.bSourceChanged && Previous && Previous == Sample.Rotations ? Sample.Index : INDEX_NONE;
		const FVector3f Position(bDirect ? Point.Position : Point.Position + View.ViewMatrices.GetPreViewTranslation());
		Points.Emplace(Position, Point.WeightOrChannels);
		Points.Emplace(Point.Offset.X, Point.Offset.Y, Point.Offset.Z, Point.Offset.W);
		Points.Emplace(Point.Fallback.X, Point.Fallback.Y, Point.Fallback.Z, Point.Fallback.W);
		const float Alpha = Data.bCameraCut || Sample.bResetRotation ? 1.f : Point.Alpha;
		Points.Emplace(Point.MaxPitch, Alpha, Point.FallbackYaw, float(Index));
		if (bDirect) Points.Emplace(FVector3f(Point.Position - FVector(Position)), 0.f);
	}

	const uint32 Bytes = Count * sizeof(FVector4f);
	auto* Input = CreateStructuredBuffer(Graph, TEXT("VRM.LightDirection.Points"), sizeof(FVector4f), Points.Num(),
		Points.GetData(), Points.Num() * sizeof(FVector4f));
	auto* Rotations = Graph.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), Count * 2), TEXT("VRM.LightDirection.Rotations"));
	const auto& History = Graph.ConvertToExternalBuffer(Rotations);
	for (int32 I = 0; I < Count; ++I)
	{
		auto& Sample = *Data.Points[I].Sample;
		Sample.Rotations = History;
		Sample.Index = I;
		Sample.bResetRotation = false;
	}
	FRDGBufferRef Output = Graph.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), Count), TEXT("VRM.LightDirection.Results"));
	auto* Params = Graph.AllocParameters<FVrmLightDirectionCS::FParameters>();
	if (bDirect)
	{
		SetDirectLights(Graph, View, *Params);
	}
	else
	{
		Params->View = View.ViewUniformBuffer;
		Params->InnerLighting = Inner;
		Params->OuterLighting = Outer;
		Params->VolumeSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	}
	Params->Points = Graph.CreateSRV(Input);
	Params->Previous = Graph.CreateSRV(Previous ? Graph.RegisterExternalBuffer(Previous) : Input);
	Params->Rotations = Graph.CreateUAV(Rotations);
	Params->Results = Graph.CreateUAV(Output);
	Params->PointCount = Count;
	FVrmLightDirectionCS::FPermutationDomain Permutation;
	Permutation.Set<FVrmLightDirectionCS::FDirect>(bDirect);
	TShaderMapRef<FVrmLightDirectionCS> Shader(GetGlobalShaderMap(View.GetFeatureLevel()), Permutation);
	FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("VRM.LightDirection %d", Count), Shader, Params,
		FIntVector(bDirect ? Count : FMath::DivideAndRoundUp(Count, 64), 1, 1));

	// CPU readbacks may lag or fill all three slots. Never stall GPU shadow updates.
	if (!Readback) return;
	FPending& Slot = *Readback;
	Slot.Serial = Data.Serial;
	Slot.Samples.Reserve(Count);
	for (const FPoint& Point : Data.Points)
		Slot.Samples.Add(Point.Sample);
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	// A second view family may poll this slot before the graph executes the copy.
	Slot.bCopySubmitted.Store(false);
	AddReadbackBufferPass(Graph, RDG_EVENT_NAME("VRM.LightDirection.Readback"), Output,
		[&Slot, Output, Bytes](FRDGAsyncTask, FRHICommandList& RHICmdList)
		{
			Slot.Buffer.EnqueueCopy(RHICmdList, Output->GetRHI(), Bytes);
			Slot.bCopySubmitted.Store(true);
		});
#else
	Slot.Buffer.ResetReady();
	AddEnqueueCopyPass(Graph, &Slot.Buffer, Output, Bytes);
#endif
}
}

bool FVrmLightDirectionSample::HasDirectMeasurement(FSceneViewFamily& Family)
{
	const auto* Data = Family.GetExtentionData<VrmLightDirection::FFamilyData>();
	return Data && !Data->Direct.Points.IsEmpty() && Family.Views.Num() == 1;
}

class FVrmLightDirectionExtension final : public FWorldSceneViewExtension
{
	// Game thread only. The family carries a snapshot to the render thread.
	TArray<TWeakObjectPtr<UVrmLightDirectionComponent>> Components;
	uint64 NextSerial = 0;
	uint64 LastFrame = MAX_uint64;
	double LastTime = 0;
	static auto& Registry()
	{
		static TMap<TWeakObjectPtr<UWorld>, TWeakPtr<FVrmLightDirectionExtension, ESPMode::ThreadSafe>> Worlds;
		return Worlds;
	}

	// Independent pools prevent one light source from starving the other's CPU readbacks.
	TUniquePtr<VrmLightDirection::FPending> Readbacks[2][3];
	const FSceneView* DirectView = nullptr;

	void Measure(FRDGBuilder& Graph, const FSceneView& View, const VrmLightDirection::FBatch& Batch, bool bDirect)
	{
		if (Batch.bProcessed || Batch.Points.IsEmpty()) return;
		Batch.bProcessed = true;
		VrmLightDirection::FPending* Readback = nullptr;
		for (auto& Slot : Readbacks[bDirect ? 1 : 0])
		{
			if (!Slot) Slot = MakeUnique<VrmLightDirection::FPending>();
			if (Slot->Samples.IsEmpty())
			{
				Readback = Slot.Get();
				break;
			}
		}
		VrmLightDirection::Dispatch(Graph, View, Batch, bDirect, Readback);
	}

public:
	FVrmLightDirectionExtension(const FAutoRegister& AutoReg, UWorld* World) : FWorldSceneViewExtension(AutoReg, World) {}

	// PreRenderBasePass must enqueue Direct Lights before the default-priority MeshShadow extension.
	virtual int32 GetPriority() const override { return 1; }

	static void Add(UVrmLightDirectionComponent& Component)
	{
		auto& Weak = Registry().FindOrAdd(Component.GetWorld());
		auto Shared = Weak.Pin();
		if (!Shared)
		{
			Shared = FSceneViewExtensions::NewExtension<FVrmLightDirectionExtension>(Component.GetWorld());
			Weak = Shared;
		}
		Component.Sample = MakeShared<FVrmLightDirectionSample, ESPMode::ThreadSafe>();
		Component.Extension = Shared;
		Shared->Components.Add(&Component);
	}

	void Remove(UVrmLightDirectionComponent& Component)
	{
		Components.RemoveAll([&Component](const auto& Item) { return !Item.IsValid() || Item.Get() == &Component; });
		if (Components.IsEmpty()) Registry().Remove(Component.GetWorld());
	}

	virtual void BeginRenderViewFamily(FSceneViewFamily& Family) override
	{
		if (!Family.bIsMainViewFamily || Family.EngineShowFlags.HitProxies || Family.Views.IsEmpty() ||
			Family.Views[0]->bIsSceneCapture || Family.Views[0]->bIsReflectionCapture || Family.Views[0]->bIsPlanarReflection) return;
		// A tiled or spatially sampled frame must not advance interpolation per tile.
		const bool bCut = Family.Views[0]->bCameraCut;
		const double Time = Family.Time.GetWorldTimeSeconds();
		if (!bCut && LastFrame == GFrameCounter && LastTime == Time) return;
		LastFrame = GFrameCounter;
		LastTime = Time;
		const float Delta = FMath::Max(0.f, Family.Time.GetDeltaWorldTimeSeconds());
		auto& Data = *Family.GetOrCreateExtentionData<VrmLightDirection::FFamilyData>();
		Data.TLV.Serial = Data.Direct.Serial = ++NextSerial;
		Data.TLV.bCameraCut = Data.Direct.bCameraCut = bCut;
		for (const auto& Weak : Components)
		{
			if (auto* C = Weak.Get())
			{
				const bool bDirect = C->LightSource == EVrmLightDirectionSource::DirectLights;
				auto& Batch = bDirect ? Data.Direct : Data.TLV;
				const bool bChanged = C->Sample->bDirect != bDirect;
				C->Sample->bDirect = bDirect;
				if (bCut || bChanged)
				{
					FScopeLock Lock(&C->Sample->Mutex);
					C->Sample->ResetSerial = Batch.Serial;
				}
				const float Alpha = C->RotationSpeed <= 0.f ? 1.f : 1.f - FMath::Exp(-C->RotationSpeed * Delta);
				const float WeightOrChannels = bDirect ? float(VrmLightDirection::GetChannels(*C)) : FMath::Max(0.f, C->SkyLightWeight);
				Batch.Points.Add({C->GetComponentLocation(), WeightOrChannels, C->Sample,
					FQuat4f(C->RotationOffset.Quaternion()), FQuat4f(C->FallbackRotation.Quaternion()),
					float(FMath::DegreesToRadians(C->FallbackRotation.Yaw)),
					-FMath::DegreesToRadians(FMath::Clamp(C->MinElevation, -90.f, 90.f)), Alpha, bChanged});
			}
		}
	}

	virtual void PreRenderViewFamily_RenderThread(FRDGBuilder& Graph, FSceneViewFamily& Family) override
	{
		DirectView = nullptr;
		auto* Data = Family.GetExtentionData<VrmLightDirection::FFamilyData>();
		if (!Data) return;
		for (auto& Pool : Readbacks)
			for (auto& Slot : Pool)
				if (Slot) Slot->Poll();
		if (!Data->TLV.Points.IsEmpty())
			Data->TLV.FirstTexture = VrmLightDirectionTLV::Registry(Graph).End();
		if (!Data->Direct.Points.IsEmpty() && Family.Views.Num() == 1)
			DirectView = Family.Views[0];
	}

	virtual void PreRenderBasePass_RenderThread(FRDGBuilder& Graph, bool) override
	{
		if (!DirectView) return;
		auto* Data = DirectView->Family->GetExtentionData<VrmLightDirection::FFamilyData>();
		if (Data) Measure(Graph, *DirectView, Data->Direct, true);
	}

	virtual void PrePostProcessPass_RenderThread(FRDGBuilder& Graph, const FSceneView& View, const FPostProcessingInputs&) override
	{
		if (View.Family->Views.Num() != 1 || View.Family->Views[0] != &View) return;
		auto* Data = View.Family->GetExtentionData<VrmLightDirection::FFamilyData>();
		if (Data) Measure(Graph, View, Data->TLV, false);
	}

	virtual void PostRenderViewFamily_RenderThread(FRDGBuilder&, FSceneViewFamily& Family) override
	{
		DirectView = nullptr;
		const auto* Data = Family.GetExtentionData<VrmLightDirection::FFamilyData>();
		if (!Data) return;
		if (!Data->Direct.bProcessed) Data->Direct.Invalidate();
		if (!Data->TLV.bProcessed) Data->TLV.Invalidate();
	}
};
#endif

UVrmLightDirectionComponent::UVrmLightDirectionComponent()
{
#if !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
	bTickInEditor = true;
	SetUsingAbsoluteRotation(true);
#endif
}

void UVrmLightDirectionComponent::OnRegister()
{
	Super::OnRegister();
#if !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
	if (!FApp::CanEverRender() || GUsingNullRHI || !GetWorld() || !GetWorld()->Scene ||
		GetWorld()->Scene->GetFeatureLevel() < ERHIFeatureLevel::SM5) return;
	LastAzimuth = FallbackRotation.Yaw;
	FVrmLightDirectionExtension::Add(*this);
#endif
}

void UVrmLightDirectionComponent::OnUnregister()
{
#if !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
	if (Extension) Extension->Remove(*this);
	Extension.Reset();
	Sample.Reset();
	bReceivedSample = bHasLightDirection = false;
	LightDirection = FVector::ZeroVector;
	LightStrength = 0.f;
#endif
	Super::OnUnregister();
}

void UVrmLightDirectionComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
#if !UE_VERSION_OLDER_THAN(5, 6, 0) && UE_VERSION_OLDER_THAN(5, 10, 0)
	if (!Sample) return;
	FVector Ray;
	bool bSnap = false;
	{
		FScopeLock Lock(&Sample->Mutex);
		if (Sample->Serial < Sample->ResetSerial) return;
		bSnap = Sample->ResetSerial != 0;
		Sample->ResetSerial = 0;
		Ray = FVector(Sample->Value);
	}
	LightStrength = Ray.ContainsNaN() ? 0.f : float(Ray.Size());
	bHasLightDirection = LightStrength > KINDA_SMALL_NUMBER;
	LightDirection = bHasLightDirection ? Ray.GetSafeNormal() : FVector::ZeroVector;
	FRotator Aim = FallbackRotation;
	if (bHasLightDirection)
	{
		Aim = LightDirection.Rotation();
		if (LightDirection.SizeSquared2D() > KINDA_SMALL_NUMBER)
			LastAzimuth = Aim.Yaw;
		Aim.Yaw = LastAzimuth;
		Aim.Pitch = FMath::Min(Aim.Pitch, -double(FMath::Clamp(MinElevation, -90.f, 90.f)));
	}
	const FQuat Target = Aim.Quaternion() * RotationOffset.Quaternion();
	const float Alpha = bSnap || !bReceivedSample || RotationSpeed <= 0.f ? 1.f : 1.f - FMath::Exp(-RotationSpeed * DeltaTime);
	bReceivedSample |= bHasLightDirection;
	const FQuat Rotation = FQuat::Slerp(GetComponentQuat(), Target, Alpha);
	if (!Rotation.Equals(GetComponentQuat(), 1.e-6)) SetWorldRotation(Rotation);
#if ENABLE_DRAW_DEBUG
	if (bDrawDebug)
	{
		const FVector Center = GetComponentLocation();
		const FVector Axis = GetForwardVector() * 30.f;
		DrawDebugDirectionalArrow(GetWorld(), Center - Axis, Center + Axis, 5.f, bHasLightDirection ? FColor::Green : FColor::Orange);
	}
#endif
#endif
}
