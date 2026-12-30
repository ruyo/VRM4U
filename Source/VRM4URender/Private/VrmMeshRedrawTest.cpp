// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 8, 0)
#include "VrmMeshRedrawComponent.h"
#include "VrmMeshOutlineComponent.h"
#include "ShaderCompiler.h"
#include "Animation/MeshDeformer.h"
#include "Animation/MorphTarget.h"
#include "AnimationRuntime.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "AssetCompilingManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "PrimitiveSceneProxy.h"
#include "VrmSceneCaptureComponent.h"
#include "HAL/IConsoleManager.h"
#include "Tests/AutomationEditorCommon.h"
#include "TextureResource.h"
#include "UObject/UObjectHash.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmMeshRedrawTest, "VRM4U.Render.MeshRedraw",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmMeshRedrawTest::RunTest(const FString&)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	FString MeshPath = TEXT("/VRM4U/Util/BaseCharacter/Mesh/SK_VRoidSimple.SK_VRoidSimple");
	FString DeformerPath, Morph;
	FParse::Value(FCommandLine::Get(), TEXT("VrmRedrawMesh="), MeshPath);
	FParse::Value(FCommandLine::Get(), TEXT("VrmRedrawDeformer="), DeformerPath);
	FParse::Value(FCommandLine::Get(), TEXT("VrmRedrawMorph="), Morph);
	USkeletalMesh* Asset = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
	if (!World || !Asset || GUsingNullRHI)
	{
		AddError(TEXT("Requires a rendering RHI and a skeletal mesh"));
		return false;
	}
	FAssetCompilingManager::Get().FinishAllCompilation();
	AActor* Actor = World->SpawnActor<AActor>();
	auto* Parent = NewObject<USkeletalMeshComponent>(Actor);
	Actor->SetRootComponent(Parent);
	Parent->SetSkinnedAssetAndUpdate(Asset);
	Parent->SetForcedLOD(1);
	if (!DeformerPath.IsEmpty())
	{
		auto* Deformer = LoadObject<UMeshDeformer>(nullptr, *DeformerPath);
		if (!TestNotNull(TEXT("Requested deformer"), Deformer)) return false;
		Parent->SetMeshDeformer(Deformer);
	}
	FAssetCompilingManager::Get().FinishAllCompilation();
	Parent->RegisterComponent();
	FAssetCompilingManager::Get().FinishAllCompilation();
	if (!DeformerPath.IsEmpty() && !TestNotNull(TEXT("Active deformer"), Parent->GetMeshDeformerInstanceForLOD(0))) return false;

	auto* Redraw = NewObject<UVrmMeshRedrawComponent>(Actor);
	Redraw->SetupAttachment(Parent);
	Redraw->RegisterComponent();
	const auto Slots = Redraw->GetMaterialSlotNames();
	AddInfo(FString::Printf(TEXT("Mesh %s: %d slots, %d inherited"), *Asset->GetName(), Parent->GetNumMaterials(), Slots.Num()));
	if (!TestTrue(TEXT("Inherit parent slots"), !Slots.IsEmpty() && Slots == Parent->GetMaterialSlotNames())) return false;
	TestEqual(TEXT("Inherit material"), Redraw->GetMaterial(0), Parent->GetMaterial(0));
	auto* Default = UMaterial::GetDefaultMaterial(MD_Surface);
	Redraw->SetMaterialMode(EVrmMeshRedrawMaterialMode::Common);
	Redraw->SetCommonMaterial(Default);
	TestTrue(TEXT("Common material"), Redraw->GetMaterial(0) == Default);
	auto* MID = Redraw->CreateDynamicMaterialInstance(0, Default);
	TestTrue(TEXT("Override wins"), MID && Redraw->GetMaterial(0) == MID && Parent->GetMaterial(0) != MID);
	Redraw->SetMaterial(0, nullptr);
	Redraw->SetMaterialMode(EVrmMeshRedrawMaterialMode::OverridesOnly);
	TestNull(TEXT("Empty override"), Redraw->GetMaterial(0));
	Redraw->SetMaterialMode(EVrmMeshRedrawMaterialMode::Parent);

	auto* Capture = NewObject<UVrmSceneCaptureComponent2D>(World->SpawnActor<AActor>());
	Capture->GetOwner()->SetRootComponent(Capture);
	const auto* CustomDepth = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth"));
	const auto* Order = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth.Order"));
	// The VRM4U capture extension reads the stencil at the end of the base pass.
	if (CustomDepth && CustomDepth->GetInt() == 3 && Order && Order->GetInt() == 0)
	{
		Capture->RT_CustomStencil = NewObject<UTextureRenderTarget2D>(Capture);
		Capture->RT_CustomStencil->InitCustomFormat(512, 512, PF_B8G8R8A8, true);
		Capture->RT_CustomStencil->UpdateResourceImmediate(true);
	}
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	Capture->CaptureSource = SCS_SceneDepth;
	Capture->TextureTarget = NewObject<UTextureRenderTarget2D>(Capture);
	Capture->TextureTarget->InitCustomFormat(512, 512, PF_FloatRGBA, true);
	Capture->TextureTarget->UpdateResourceImmediate(true);
	Capture->RegisterComponent();
	const auto Bounds = Asset->GetBounds();
	Capture->SetWorldLocation(Bounds.Origin - FVector(Bounds.SphereRadius * 1.6, 0, 0));
	FAssetCompilingManager::Get().FinishAllCompilation();

	auto Depth = [&](UPrimitiveComponent* Component)
	{
		Capture->ClearShowOnlyComponents();
		Capture->ShowOnlyComponent(Component);
		World->SendAllEndOfFrameUpdates();
		Capture->CaptureScene();
		FlushRenderingCommands();
		TArray<FLinearColor> Pixels;
		Capture->TextureTarget->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(Pixels, FReadSurfaceDataFlags(RCM_MinMax));
		TArray<float> Values;
		Values.Reserve(Pixels.Num());
		for (const FLinearColor& Pixel : Pixels)
		{
			const float Z = Capture->CaptureSource == SCS_SceneColorSceneDepth ? Pixel.A : Pixel.R;
			Values.Add(Z > 0 && Z < Bounds.SphereRadius * 4 ? Z : 0.f);
		}
		return Values;
	};
	auto Coverage = [](const TArray<float>& Values)
	{
		int32 Total = 0;
		for (float Z : Values) Total += Z > 0;
		return Total;
	};
	auto Compare = [&](const TArray<float>& Reference)
	{
		const auto Actual = Depth(Redraw);
		if (!TestTrue(TEXT("Valid depth readback"), Actual.Num() == 512 * 512 && Actual.Num() == Reference.Num())) return;
		int32 Differences = 0;
		for (int32 I = 0; I < Actual.Num(); ++I) Differences += Actual[I] != Reference[I];
		AddInfo(FString::Printf(TEXT("Parent pixels %d, redraw pixels %d, differing depth pixels %d"),
			Coverage(Reference), Coverage(Actual), Differences));
		TestTrue(TEXT("Parent and redraw geometry match"), Coverage(Reference) > 100 && Differences <= 4);
	};

	Depth(Parent);
	const auto Original = Depth(Parent);
	Compare(Original);
	if (!Morph.IsEmpty())
	{
		const FName Name(*Morph);
		UMorphTarget* Target = Asset->FindMorphTarget(Name);
		if (!TestNotNull(TEXT("Requested morph"), Target)) return false;
		const auto& Positions = Parent->GetSkeletalMeshRenderData()->LODRenderData[0].StaticVertexBuffers.PositionVertexBuffer;
		FBox Region(ForceInit);
		for (const auto& Delta : Target->GetMorphTargetDeltas(0))
		{
			if (Delta.SourceIdx < Positions.GetNumVertices()) Region += FVector(Positions.VertexPosition(Delta.SourceIdx));
		}
		if (!TestTrue(TEXT("Morph has vertices"), Region.IsValid != 0)) return false;
		const double Distance = FMath::Max(35.0, Region.GetExtent().Size() * 2.0);
		// Compare four views so the test also works with meshes facing away from +X.
		TArray<TArray<float>> Before;
		auto Face = [&](int32 Index)
		{
			const FRotator Rotation(0, Index * 90, 0);
			Capture->SetWorldLocationAndRotation(Region.GetCenter() - Rotation.Vector() * Distance, Rotation);
		};
		for (int32 I = 0; I < 4; ++I)
		{
			Face(I);
			Before.Add(Depth(Parent));
		}
		Parent->SetMorphTarget(Name, 1.f);
		// This synchronous test runs without an animation tick. Apply the curve as UE does after evaluation.
		FAnimationRuntime::AppendActiveMorphTargets(Asset, Parent->GetMorphTargetCurves(),
			Parent->ActiveMorphTargets, Parent->MorphTargetWeights);
		Parent->MarkRenderStateDirty();
		int32 Changed = 0;
		for (int32 I = 0; I < 4; ++I)
		{
			Face(I);
			const auto Morphed = Depth(Parent);
			if (Before[I].Num() == Morphed.Num())
			{
				for (int32 P = 0; P < Morphed.Num(); ++P) Changed += Before[I][P] != Morphed[P];
			}
			Compare(Morphed);
		}
		AddInfo(FString::Printf(TEXT("Changed depth pixels after morph: %d"), Changed));
		TestTrue(TEXT("Morph changes parent depth"), Changed > 0);
		Capture->SetWorldLocationAndRotation(Bounds.Origin - FVector(Bounds.SphereRadius * 1.6, 0, 0), FRotator::ZeroRotator);
	}

	Redraw->SetSlotFilter({TEXT("Missing_Redraw_Slot")}, {});
	TestEqual(TEXT("Missing slots skip all sections"), Coverage(Depth(Redraw)), 0);
	Redraw->SetSlotFilter({}, Slots);
	TestEqual(TEXT("Exclusions skip all sections"), Coverage(Depth(Redraw)), 0);
	Redraw->SetSlotFilter({}, {});
	Redraw->SetMaterialMode(EVrmMeshRedrawMaterialMode::Common);
	TestTrue(TEXT("Common material draws"), Coverage(Depth(Redraw)) > 100);
	Redraw->SetLightingChannels(false, true, false);
	Redraw->SetCustomDepthStencilValue(37);
	Redraw->SetRenderCustomDepth(true);
	Redraw->SetRenderInMainPass(false);
	TestEqual(TEXT("Stencil-only draw leaves main depth empty"), Coverage(Depth(Redraw)), 0);
	const auto* Proxy = Redraw->GetSceneProxy();
	TestTrue(TEXT("Independent stencil"), Proxy && Proxy->GetCustomDepthStencilValue() == 37 && Parent->CustomDepthStencilValue != 37);

	TestTrue(TEXT("Redraw lighting channel 1, source channel 0"), Proxy && Parent->GetSceneProxy() &&
		Proxy->GetLightingChannelMask() == 2 && Parent->GetSceneProxy()->GetLightingChannelMask() == 1);
	auto* Second = NewObject<UVrmMeshRedrawComponent>(Actor);
	Second->SetupAttachment(Parent);
	Second->RegisterComponent();
	TestTrue(TEXT("Second redraw uses the same source"), Second->GetSourceMesh() == Parent);
	TestTrue(TEXT("Second redraw writes main depth independently"), Coverage(Depth(Second)) > 100);
	if (Capture->RT_CustomStencil)
	{
		// Both children draw in this capture. Only the first one writes custom depth.
		Capture->ShowOnlyComponent(Redraw);
		Capture->CaptureSource = SCS_SceneColorHDR;
		Capture->CaptureScene();
		FlushRenderingCommands();
		TArray<FColor> Stencil;
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		Capture->RT_CustomStencil->GameThread_GetRenderTargetResource()->ReadPixels(Stencil, Flags);
		int32 Written = 0;
		for (const FColor& Pixel : Stencil) Written += Pixel.R == 37;
		AddInfo(FString::Printf(TEXT("Stencil 37 written to %d pixels"), Written));
		TestTrue(TEXT("Custom stencil contains the requested ID"), Written > 100);
		Capture->CaptureSource = SCS_SceneDepth;
	}
	Second->DestroyComponent();
	Redraw->SetRenderInMainPass(true);
	Redraw->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	TestEqual(TEXT("No source"), Coverage(Depth(Redraw)), 0);
	Redraw->AttachToComponent(Parent, FAttachmentTransformRules::KeepWorldTransform);
	TestTrue(TEXT("Reattached draw"), Coverage(Depth(Redraw)) > 100);
	auto* None = LoadObject<UMaterialInterface>(nullptr, TEXT("/VRM4U/MaterialUtil/MToonUtil/M_VrmNone.M_VrmNone"));
	if (!TestNotNull(TEXT("VRM invisible material"), None)) return false;
	Redraw->SetCommonMaterial(None);
	World->SendAllEndOfFrameUpdates();
	TestNull(TEXT("VrmNone omits the entire redraw proxy"), Redraw->GetSceneProxy());
	Redraw->SetCommonMaterial(UMaterialInstanceDynamic::Create(None, Redraw));
	World->SendAllEndOfFrameUpdates();
	TestNull(TEXT("A MID of VrmNone also omits the proxy"), Redraw->GetSceneProxy());
	Redraw->SetCommonMaterial(Default);

	auto* Outline = NewObject<UVrmMeshOutlineComponent>(Actor);
	Outline->SetupAttachment(Parent);
	Outline->RegisterComponent();
	FAssetCompilingManager::Get().FinishAllCompilation();
	int32 ImportedCount = 0;
	for (int32 Slot = 0; Slot < Slots.Num(); ++Slot)
	{
		if (auto* Instance = Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(Slot)))
		{
			Instance->EnsureIsComplete();
			++ImportedCount;
		}
	}
	AddInfo(FString::Printf(TEXT("Imported outlines %d of %d"), ImportedCount, Slots.Num()));
	TestTrue(TEXT("Automatic asset list lookup"), ImportedCount > 0);
	Capture->CaptureSource = SCS_SceneColorSceneDepth;
	World->SendAllEndOfFrameUpdates();
	GShaderCompilingManager->FinishAllCompilation();
	FlushRenderingCommands();
	const auto ImportedDepth = Depth(Outline);
	AddInfo(FString::Printf(TEXT("Imported outline depth pixels %d"), Coverage(ImportedDepth)));
	Outline->SetOverrideOutlineStyle(true);
	Outline->SetOutlineWidth(0.75f);
	Outline->SetOutlineColor(FLinearColor::Green);
	if (auto* Styled = Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(0)))
	{
		TestEqual(TEXT("Override imported style"), Styled->K2_GetScalarParameterValue(TEXT("mtoon_OutlineWidth")), 0.75f);
	}
	Outline->UseBuiltinOutline();
	auto CountOutlineMIDs = [Outline]()
	{
		TArray<UObject*> Objects;
		GetObjectsWithOuter(Outline, Objects, EGetObjectsFlags::None);
		int32 Count = 0;
		for (UObject* Object : Objects)
		{
			if (Object->IsA<UMaterialInstanceDynamic>()) ++Count;
		}
		return Count;
	};
	UMaterialInterface* First = Outline->GetMaterial(0);
	if (!TestNotNull(TEXT("First per-slot outline"), First)) return false;
	const int32 BeforeRefresh = CountOutlineMIDs();
	Outline->RefreshRedraw();
	TestTrue(TEXT("Explicit refresh reuses compatible MIDs"), Outline->GetMaterial(0) == First);
	TestEqual(TEXT("Explicit refresh creates no extra MIDs"), CountOutlineMIDs(), BeforeRefresh);
	if (Slots.Num() > 1)
	{
		const int32 Before = CountOutlineMIDs();
		Outline->SetNoOutlineList({Slots.Num() - 1});
		TestTrue(TEXT("Index filter preserves other MIDs"), Outline->GetMaterial(0) == First);
		TestNull(TEXT("Index filter drops the excluded MID"), Outline->GetMaterial(Slots.Num() - 1));
		TestEqual(TEXT("Exclusion creates no MIDs"), CountOutlineMIDs(), Before);
		Outline->SetNoOutlineList({});
		TestEqual(TEXT("Restoring one slot creates one MID"), CountOutlineMIDs(), Before + 1);
	}
	Outline->SetSlotFilter({Slots[0]}, {});
	TestTrue(TEXT("Name filter preserves the enabled MID"), Outline->GetMaterial(0) == First);
	Outline->SetMaterial(0, Default);
	Outline->SetNoOutlineList({0});
	const int32 WithOverride = CountOutlineMIDs();
	Outline->SetNoOutlineList({});
	TestTrue(TEXT("Override wins after filter changes"), Outline->GetMaterial(0) == Default);
	TestEqual(TEXT("Overridden slot creates no MID"), CountOutlineMIDs(), WithOverride);
	Outline->SetMaterial(0, nullptr);
	TestEqual(TEXT("Removing override creates the missing MID"), CountOutlineMIDs(), WithOverride + 1);
	TestNotNull(TEXT("Clearing override restores automatic outline"), Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(0)));
	Outline->SetMaterial(0, Default);
	Outline->EmptyOverrideMaterials();
	World->SendAllEndOfFrameUpdates();
	TestNotNull(TEXT("Bulk clear restores automatic outline"), Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(0)));
	Outline->SetSlotFilter({}, {});
	if (Slots.Num() > 1)
	{
		Outline->SetMaterial(0, Default);
		Outline->EmptyOverrideMaterials();
		Outline->SetMaterial(1, Default);
		TestNotNull(TEXT("Same-frame reassignment restores cleared slot"), Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(0)));
		TestTrue(TEXT("New override remains active"), Outline->GetMaterial(1) == Default);
		Outline->SetMaterial(1, nullptr);
	}
	Outline->SetUseSameMaterial(true);
	Outline->SetOutlineWidth(2.f);
	Outline->SetOutlineColor(FLinearColor::Red);
	Outline->SetOutlineFadeDistance(2500.f);
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto* Common = Cast<UMaterialInstanceDynamic>(Outline->GetMaterial(0));
	if (!TestNotNull(TEXT("Common outline MID"), Common)) return false;
	TestTrue(TEXT("Share common outline"), Outline->GetMaterial(Slots.Num() - 1) == Common);
	Common->SetScalarParameterValue(TEXT("mtoon_OutlineWidth"), 7.f);
	Outline->RefreshRedraw();
	TestTrue(TEXT("Refresh preserves shared MID identity"), Outline->GetMaterial(0) == Common);
	TestEqual(TEXT("Refresh reapplies the configured width"), Common->K2_GetScalarParameterValue(TEXT("mtoon_OutlineWidth")), 2.f);
	if (Slots.Num() > 1)
	{
		Outline->SetNoOutlineList({0});
		TestTrue(TEXT("Shared MID survives excluding first slot"), Outline->GetMaterial(Slots.Num() - 1) == Common);
		Outline->SetNoOutlineList({});
		TestTrue(TEXT("Restored slot reuses the shared MID"), Outline->GetMaterial(0) == Common);
	}
	TestEqual(TEXT("Width on MID"), Common->K2_GetScalarParameterValue(TEXT("mtoon_OutlineWidth")), 2.f);
	TestTrue(TEXT("Color on MID"), Common->K2_GetVectorParameterValue(TEXT("mtoon_OutlineColor")).Equals(FLinearColor::Red));
	TestEqual(TEXT("Fade on MID"), Common->K2_GetScalarParameterValue(TEXT("OutlineFadeDistance")), 2500.f);
	World->SendAllEndOfFrameUpdates();
	Common->Parent->EnsureIsComplete();
	GShaderCompilingManager->FinishAllCompilation();
	FlushRenderingCommands();
	AddInfo(FString::Printf(TEXT("Outline WPO %d complete %d blend %d width mode %f"),
		int32(Common->GetRelevance_Concurrent(GMaxRHIShaderPlatform).bUsesWorldPositionOffset),
		int32(Common->Parent->IsComplete()), int32(Common->GetBlendMode()), Common->K2_GetScalarParameterValue(TEXT("mtoon_OutlineWidthMode"))));
	const auto Body = Depth(Parent);
	TestTrue(TEXT("Body visible during outline comparison"), Coverage(Body) > 100);
	const auto Hull = Depth(Outline);
	Outline->SetOutlineWidth(8.f);
	const auto Wide = Depth(Outline);
	AddInfo(FString::Printf(TEXT("Outline width 2 vs 8: %d vs %d pixels"), Coverage(Hull), Coverage(Wide)));
	TestTrue(TEXT("Width changes the rendered outline"), Wide != Hull);
	Outline->SetOutlineWidth(2.f);
	int32 Silhouette = 0;
	if (Body.Num() == Hull.Num())
	{
		for (int32 I = 0; I < Body.Num(); ++I) Silhouette += Hull[I] > 0 && Body[I] == 0;
	}
	AddInfo(FString::Printf(TEXT("Outline depth pixels %d, silhouette outside body %d"), Coverage(Hull), Silhouette));
	TestTrue(TEXT("Outline expands beyond the body"), Silhouette > 0);
	Outline->SetCommonMaterial(None);
	World->SendAllEndOfFrameUpdates();
	TestNull(TEXT("VrmNone creates no common MID"), Outline->GetMaterial(0));
	TestNull(TEXT("VrmNone creates no common proxy"), Outline->GetSceneProxy());
	Outline->UseBuiltinOutline();
	Outline->SetNoOutlineList({0});
	TestNull(TEXT("Excluded slot has no MID"), Outline->GetMaterial(0));
	Outline->SetNoOutlineList({});
	Outline->SetMaterialMode(EVrmMeshRedrawMaterialMode::OverridesOnly);
	Outline->SetMaterial(0, None);
	World->SendAllEndOfFrameUpdates();
	TestNull(TEXT("An explicit VrmNone outline is skipped"), Outline->GetSceneProxy());
	Outline->SetMaterial(0, Default);
	TestTrue(TEXT("An explicit override draws"), Coverage(Depth(Outline)) > 0);
	Outline->SetMaterial(0, nullptr);
	Outline->SetMaterialMode(EVrmMeshRedrawMaterialMode::Common);
	Parent->SetSkinnedAssetAndUpdate(nullptr);
	TestEqual(TEXT("Removed mesh"), Coverage(Depth(Redraw)), 0);
	Parent->SetSkinnedAssetAndUpdate(Asset);
	TestTrue(TEXT("Restored mesh"), Coverage(Depth(Redraw)) > 100);
	TestTrue(TEXT("Outline restored after mesh replacement"), Coverage(Depth(Outline)) > 100);
	// A non-identity transform distinguishes UE's local bounds from the world AABB.
	TestTrue(TEXT("Redraw and outline default to parent bounds"),
		Redraw->bUseAttachParentBound && Outline->bUseAttachParentBound);
	Parent->SetWorldLocationAndRotation(FVector(1200, -2700, 440), FRotator(0, 37, 0));
	World->SendAllEndOfFrameUpdates();
	auto MatchesParent = [Parent](const UVrmMeshRedrawComponent* Child)
	{
		return Child->GetBounds() == Parent->GetBounds() &&
			Child->GetLocalBounds() == Parent->GetBounds().TransformBy(Child->GetComponentTransform().Inverse());
	};
	TestTrue(TEXT("Moved and rotated bounds"), MatchesParent(Redraw) && MatchesParent(Outline));

	auto* Pivot = NewObject<USceneComponent>(Actor);
	Pivot->SetupAttachment(Parent);
	Pivot->RegisterComponent();
	TestTrue(TEXT("Reparent under an empty pivot"), Redraw->AttachToComponent(Pivot, FAttachmentTransformRules::KeepWorldTransform));
	World->SendAllEndOfFrameUpdates();
	TestTrue(TEXT("Empty pivot preserves source bounds"), Pivot->GetBounds().SphereRadius == 0 && MatchesParent(Redraw));

	Pivot->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	TestEqual(TEXT("Detached pivot immediately loses its source"), Redraw->GetNumMaterials(), 0);
	TestNull(TEXT("Detached pivot has no material"), Redraw->GetMaterial(0));
	Pivot->AttachToComponent(Parent, FAttachmentTransformRules::KeepWorldTransform);
	TestTrue(TEXT("Reattached pivot immediately resolves its source"), Redraw->GetSourceMesh() == Parent && Redraw->GetMaterial(0) == Default);

	const auto PreviousBounds = Parent->GetBounds();
	// Force a fresh skeletal bounds calculation without moving the component.
	Parent->InvalidateCachedBounds();
	Parent->SetBoundsScale(1.25f);
	World->SendAllEndOfFrameUpdates();
	TestTrue(TEXT("Parent bounds changed without moving"), PreviousBounds != Parent->GetBounds());
	TestTrue(TEXT("Redraw follows bounds changes through the pivot"), MatchesParent(Redraw));
	TestTrue(TEXT("Outline follows bounds changes on its direct parent"), MatchesParent(Outline));
	Redraw->bUseAttachParentBound = false;
	Redraw->UpdateBounds();
	TestTrue(TEXT("Opt-out retains source mesh bounds"), MatchesParent(Redraw));
	Capture->GetOwner()->Destroy();
	Actor->Destroy();
	return true;
}
#endif
