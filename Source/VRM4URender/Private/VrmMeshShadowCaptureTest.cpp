#include "Misc/AutomationTest.h"
#include "Misc/EngineVersionComparison.h"
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS && !UE_VERSION_OLDER_THAN(5, 4, 0)
#include "VrmMeshShadowCaptureComponent.h"
#include "VrmMeshShadowCaptureRenderer.h"
#include "VrmShadowAtlas.h"
#include "RenderGraphUtils.h"
#include "VrmPoseableMeshComponent.h"
#include "AssetCompilingManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Tests/AutomationEditorCommon.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionPixelNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "TextureResource.h"
#include "ShaderCompiler.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVrmMeshShadowCaptureTest, "VRM4U.Render.MeshShadowCapture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVrmMeshShadowCaptureTest::RunTest(const FString&)
{
	UWorld* World = FAutomationEditorCommonUtils::CreateNewMap();
	USkeletalMesh* Asset = LoadObject<USkeletalMesh>(nullptr, TEXT("/VRM4U/Util/BaseCharacter/Mesh/SK_VRoidSimple.SK_VRoidSimple"));
	if (!World || !Asset || GUsingNullRHI) { AddError(TEXT("Requires VRoidSimple and a rendering RHI")); return false; }
	FAssetCompilingManager::Get().FinishAllCompilation();
	const auto Bounds = Asset->GetBounds();
	auto MakeShadow = [&](bool bPoseable)
	{
		auto* Actor = World->SpawnActor<AActor>();
		USkinnedMeshComponent* Parent = bPoseable ? static_cast<USkinnedMeshComponent*>(NewObject<UVrmPoseableMeshComponent>(Actor))
			: NewObject<USkeletalMeshComponent>(Actor);
		Actor->SetRootComponent(Parent);
		Parent->SetSkinnedAssetAndUpdate(Asset);
		Parent->RegisterComponent();
		Parent->SetWorldLocation(FVector(0, bPoseable ? 100 : 0, 0));
		auto* Shadow = NewObject<UVrmMeshShadowCaptureComponent>(Actor);
		Shadow->SetupAttachment(Parent);
		Shadow->SetRelativeLocation(Bounds.Origin - FVector(300,0,0));
		Shadow->OrthoWidth = Bounds.SphereRadius * 2;
		Shadow->FarPlane = 600;
		Shadow->RegisterComponent();
		return Shadow;
	};
	auto* A = MakeShadow(false);
	auto* B = MakeShadow(true);
	if (!TestNotNull(TEXT("Auto depth"), A->ShadowDepth.Get()) || !TestNotNull(TEXT("Auto projection"), B->ShadowProjectionData.Get())) return false;
	TestEqual(TEXT("Default resolution"), A->ShadowDepth->SizeX, 1024);
	TestTrue(TEXT("Capture every frame is enabled"), A->bCaptureEveryFrame && B->bCaptureEveryFrame);
	TestTrue(TEXT("Update without recent rendering is enabled"), A->bUpdateWhenNotRendered && B->bUpdateWhenNotRendered);
	TestTrue(TEXT("Per-component depth"), A->ShadowDepth != B->ShadowDepth);
	TestTrue(TEXT("Per-component projection"), A->ShadowProjectionData != B->ShadowProjectionData);
	TestEqual(TEXT("Default R32f format"), A->ShadowDepth->GetFormat(), PF_R32_FLOAT);
	TestTrue(TEXT("Use Mesh Materials is the default"), A->MaterialMode == EVrmMeshShadowCaptureMaterialMode::ParentMaterials);
	// Establish the built-in caster baseline before testing the material passes.
	A->MaterialMode = B->MaterialMode = EVrmMeshShadowCaptureMaterialMode::Dedicated;
	A->bUseOpacityMask = false;

	auto* View = NewObject<USceneCaptureComponent2D>(World->SpawnActor<AActor>());
	View->bCaptureEveryFrame = false;
	View->bCaptureOnMovement = false;
	View->TextureTarget = NewObject<UTextureRenderTarget2D>(View);
	View->TextureTarget->InitCustomFormat(256,256,PF_FloatRGBA,true);
	View->TextureTarget->UpdateResourceImmediate(true);
	View->RegisterComponent();
	View->SetWorldLocation(Bounds.Origin - FVector(400,0,0));
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto Capture = [&]()
	{
		World->SendAllEndOfFrameUpdates();
		View->CaptureScene();
		FlushRenderingCommands();
	};
	auto Read = [](UTextureRenderTarget2D* RT)
	{
		TArray<FLinearColor> Pixels;
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		RT->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(Pixels, Flags);
		return Pixels;
	};
	auto Coverage = [&](UVrmMeshShadowCaptureComponent* Shadow)
	{
		int32 Count = 0;
		for (auto& Pixel : Read(Shadow->ShadowDepth))
			if (Pixel.R > 0 && Pixel.R < 1) ++Count;
		return Count;
	};
	Capture();
	TestTrue(TEXT("Both default 1024 targets contain depth"), Coverage(A) > 0 && Coverage(B) > 0);
	A->Resolution = B->Resolution = 256;
	A->CaptureShadow();
	B->CaptureShadow();
	Capture();
	for (auto* Shadow : {A, B})
	{
		const auto Rows = Read(Shadow->ShadowProjectionData);
		if (!TestEqual(TEXT("Projection dimensions"), Rows.Num(), 640)) return false;
		TestEqual(TEXT("One projection"), Rows[0].R, 1.f);
		TestEqual(TEXT("Reversed orthographic"), Rows[0].G, 6.f);
		TestEqual(TEXT("Actual tile size"), Rows[1].B, 256.f);
		TestTrue(TEXT("Projection origin follows parent"), FMath::IsNearlyEqual(double(Rows[7].G + Rows[8].G), Shadow->GetComponentLocation().Y, 0.001));
		TestTrue(TEXT("Parent has depth coverage"), Coverage(Shadow) > 0);
	}
	AddInfo(FString::Printf(TEXT("Vertex factory: %s"), VrmMeshShadowCapture::GetLastVertexFactoryName()));
	// Move the skeleton without moving the component or projector. A reference-pose draw would still cast.
	auto* Poseable = CastChecked<UVrmPoseableMeshComponent>(B->GetAttachParent());
	const FName Root = Poseable->GetBoneName(0);
	Poseable->SetBoneLocationByName(Root, FVector(0, B->OrthoWidth * 2, 0), EBoneSpaces::ComponentSpace);
	Poseable->RefreshBoneTransforms();
#if UE_VERSION_OLDER_THAN(5, 6, 0)
	// All captures in this synchronous test share a frame. Give the teleported pose a distinct skin cache revision.
	Poseable->ClearMotionVector();
#endif
	B->CaptureShadow();
	Capture();
	TestEqual(TEXT("Moved bones leave the projection"), Coverage(B), 0);
	TestEqual(TEXT("The moved pose was drawn"), Read(B->ShadowProjectionData)[0].R, 1.f);
	Poseable->ResetBoneTransformByName(Root);
	Poseable->RefreshBoneTransforms();
	B->CaptureShadow();
	Capture();
	TestTrue(TEXT("Restored pose casts"), Coverage(B) > 0);
	auto* OriginalParent = B->GetAttachParent();
	const int32 DirectCoverage = Coverage(B);
	TestTrue(TEXT("Nest poseable under skeletal mesh"), OriginalParent->AttachToComponent(A->GetAttachParent(), FAttachmentTransformRules::KeepWorldTransform));
	auto* Pivot = NewObject<USceneComponent>(B->GetOwner());
	Pivot->SetupAttachment(OriginalParent);
	Pivot->RegisterComponent();
	auto* Offset = NewObject<USceneComponent>(B->GetOwner());
	Offset->SetupAttachment(Pivot);
	Offset->RegisterComponent();
	TestTrue(TEXT("Attach through two scene components"), B->AttachToComponent(Offset, FAttachmentTransformRules::KeepRelativeTransform));
	Capture();
	TestEqual(TEXT("Nearest mesh retains direct coverage"), Coverage(B), DirectCoverage);

	// Move only the ancestor, without explicitly requesting a refresh.
	TestTrue(TEXT("Move pivot to skeletal mesh"), Pivot->AttachToComponent(A->GetAttachParent(), FAttachmentTransformRules::KeepRelativeTransform));
	Capture();
	const auto MovedRows = Read(B->ShadowProjectionData);
	TestTrue(TEXT("Projector follows the moved pivot"), FMath::IsNearlyEqual(double(MovedRows[7].G + MovedRows[8].G), A->GetComponentLocation().Y, 0.001));
	TestTrue(TEXT("New mesh casts through pivot"), Coverage(B) > 0);
	// Both projectors now share the same mesh. Keep their outputs and settings independent.
#if ENABLE_DRAW_DEBUG
	TestFalse(TEXT("Capture has no idle debug tick"), B->IsComponentTickEnabled());
	B->bDrawFrustum = true;
#endif
	const int32 Resolves = VrmMeshShadowCapture::GetParentResolveCount();
	const int32 Layouts = VrmMeshShadowCapture::GetLayoutBuildCount();
	B->PCFQuality = 4;
	A->CaptureShadow();
	B->CaptureShadow();
	Capture();
	TestEqual(TEXT("Two projectors resolve the parent once"), VrmMeshShadowCapture::GetParentResolveCount() - Resolves, 1);
	TestEqual(TEXT("Unchanged slot layouts reused"), VrmMeshShadowCapture::GetLayoutBuildCount(), Layouts);
	TestEqual(TEXT("First projector keeps its quality"), Read(A->ShadowProjectionData)[7].A, 2.f);
	TestEqual(TEXT("Second projector keeps its quality"), Read(B->ShadowProjectionData)[7].A, 4.f);
	TestTrue(TEXT("Shared parent renders to both targets"), Coverage(A) > 0 && Coverage(B) > 0);

#if ENABLE_DRAW_DEBUG
	TestTrue(TEXT("Frustum preview enables tick"), B->IsComponentTickEnabled());
	B->bDrawFrustum = false;
#endif
	Capture();
	TestEqual(TEXT("A second view of this frame reuses both captures"), VrmMeshShadowCapture::GetParentResolveCount() - Resolves, 1);
#if ENABLE_DRAW_DEBUG
	TestFalse(TEXT("Disabling preview releases tick"), B->IsComponentTickEnabled());
#endif

	// Already compatible user targets must be cleared to black even if their fast clear value is white.
	auto MakeWhiteTarget = [&](int32 X, int32 Y, EPixelFormat Format)
	{
		auto* RT = NewObject<UTextureRenderTarget2D>(B);
		RT->ClearColor = FLinearColor::White;
		RT->InitCustomFormat(X, Y, Format, true);
		RT->UpdateResourceImmediate(true);
		return RT;
	};
	B->RT_ShadowDepth = MakeWhiteTarget(256, 256, PF_R32_FLOAT);
	B->RT_ShadowProjectionData = MakeWhiteTarget(10, 64, PF_A32B32G32R32F);
	Capture();
	TestTrue(TEXT("Non-black assigned target receives depth"), Coverage(B) > 0);
	TestEqual(TEXT("Assigned depth background is black"), Read(B->ShadowDepth)[0].R, 0.f);
	TestEqual(TEXT("Unused projection rows cleared"), Read(B->ShadowProjectionData)[10].R, 0.f);
	B->RT_ShadowDepth = nullptr;
	B->RT_ShadowProjectionData = nullptr;
	Pivot->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	Capture();
	TestEqual(TEXT("Missing mesh ancestor clears depth"), Coverage(B), 0);
	TestEqual(TEXT("Missing mesh ancestor clears projection"), Read(B->ShadowProjectionData)[0].R, 0.f);
	TestTrue(TEXT("Reattach pivot to poseable"), Pivot->AttachToComponent(OriginalParent, FAttachmentTransformRules::KeepRelativeTransform));
	Capture();
	TestEqual(TEXT("Restored mesh refreshes the capture"), Coverage(B), DirectCoverage);
	OriginalParent->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	const int32 FullCoverage = Coverage(A);
	A->MaterialSlots = {FName(TEXT("MissingSlot"))};
	A->CaptureShadow();
	Capture();
	TestEqual(TEXT("Invalid slot clears metadata"), Read(A->ShadowProjectionData)[0].R, 0.f);
	TestEqual(TEXT("Invalid slot clears depth"), Coverage(A), 0);
	TestTrue(TEXT("Other parent unaffected"), Coverage(B) > 0);
	A->MaterialSlots.Reset();
	A->CaptureShadow();
	B->bEnabled = false;
	Capture();
	TestEqual(TEXT("Full mesh restored"), Coverage(A), FullCoverage);
	TestEqual(TEXT("Disabled component clears metadata"), Read(B->ShadowProjectionData)[0].R, 0.f);
	auto* Parent = CastChecked<USkinnedMeshComponent>(A->GetAttachParent());
	const auto Names = Parent->GetMaterialSlotNames();
	const FName* Hair = Names.FindByPredicate([](FName Name){ return Name.ToString().Contains(TEXT("Hair")); });
	if (!TestNotNull(TEXT("Hair slot"), Hair)) return false;
	A->MaterialSlots = {*Hair};
	A->CaptureShadow();
	Capture();
	const int32 HairCoverage = Coverage(A);
	TestTrue(TEXT("One slot draws a subset"), HairCoverage > 0 && HairCoverage < FullCoverage);
	A->MaterialSlots.Reset();
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	A->MaterialMode = EVrmMeshShadowCaptureMaterialMode::ParentMaterials;
	A->CaptureShadow();
	Capture();
	// UE can queue individual material permutations when the mesh pass is first requested.
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	Capture();
	const int32 ParentCoverage = Coverage(A);
	AddInfo(FString::Printf(TEXT("Built-in: %d, parent materials: %d"), FullCoverage, ParentCoverage));
	TestTrue(TEXT("Original parent materials draw"), ParentCoverage > 0);
	A->MaterialMode = EVrmMeshShadowCaptureMaterialMode::Dedicated;
	A->ShadowMaterial = UMaterial::GetDefaultMaterial(MD_Surface);
	A->CaptureShadow();
	Capture();
	TestTrue(TEXT("Dedicated material draws"), Coverage(A) > 0);

	// A real translucent surface should cast only when its opacity passes the local cutoff.
	auto* Glass = NewObject<UMaterial>(GetTransientPackage());
#if UE_VERSION_OLDER_THAN(5, 8, 0)
	Glass->bUsedWithSkeletalMesh = true;
#else
	Glass->SetUsageByFlag(MATUSAGE_SkeletalMesh, true);
#endif
	Glass->SetShadingModel(MSM_Unlit);
	Glass->BlendMode = BLEND_Translucent;
	auto* Opacity = NewObject<UMaterialExpressionConstant>(Glass);
	Opacity->R = 0.4f;
	Glass->GetExpressionCollection().AddExpression(Opacity);
	Glass->GetEditorOnlyData()->Opacity.Connect(0, Opacity);
	Glass->PostEditChange();
	Glass->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
	A->ShadowMaterial = Glass;
	A->MaskThreshold = 0.25f;
	A->CaptureShadow();
	Capture();
	if (GShaderCompilingManager) GShaderCompilingManager->FinishAllCompilation();
	Capture();
	TestTrue(TEXT("Translucent override above cutoff"), Coverage(A) > 0);
	A->MaskThreshold = 0.75f;
	A->CaptureShadow();
	Capture();
	TestEqual(TEXT("Translucent override below cutoff"), Coverage(A), 0);

	// Switch a live material override while keeping the same slot layout.
	A->MaterialMode = EVrmMeshShadowCaptureMaterialMode::ParentMaterials;
	A->MaterialSlots = {*Hair};
	const int32 HairSlot = int32(Hair - Names.GetData());
	Parent->SetMaterial(HairSlot, UMaterial::GetDefaultMaterial(MD_Surface));
	A->CaptureShadow();
	Capture();
	TestTrue(TEXT("Opaque override casts on selected slot"), Coverage(A) > 0);
	const int32 OverrideLayouts = VrmMeshShadowCapture::GetLayoutBuildCount();
	Parent->SetMaterial(HairSlot, UMaterialInstanceDynamic::Create(Glass, Parent));
	A->CaptureShadow();
	Capture();
	TestEqual(TEXT("MID override updates without rebuilding the layout"), VrmMeshShadowCapture::GetLayoutBuildCount(), OverrideLayouts);
	TestEqual(TEXT("Replacement MID respects cutoff"), Coverage(A), 0);
	Parent->SetMaterial(HairSlot, nullptr);
	A->MaterialSlots.Reset();
	A->MaterialMode = EVrmMeshShadowCaptureMaterialMode::Dedicated;

	// Probe both sides of one actual caster pixel in the same view that regenerates the shadow.
	A->ShadowMaterial = nullptr;
	A->CaptureShadow();
	Capture();
	const auto Depth = Read(A->ShadowDepth);
	const int32 Index = Depth.IndexOfByPredicate([](const FLinearColor& Pixel){ return Pixel.R > 0.05f && Pixel.R < 0.95f; });
	if (!TestTrue(TEXT("Has a surface for the receiver probe"), Index != INDEX_NONE)) return false;
	const float U = ((Index % 256) + 0.5f) / 256;
	const float V = ((Index / 256) + 0.5f) / 256;
	const FVector Hit = A->GetComponentLocation() + FVector((1 - Depth[Index].R) * A->FarPlane, (U - 0.5) * A->OrthoWidth, (0.5 - V) * A->OrthoWidth);
	auto* Material = NewObject<UMaterial>(GetTransientPackage());
	auto* Sample = NewObject<UMaterialExpressionCustom>(Material);
	Material->GetExpressionCollection().AddExpression(Sample);
	Sample->IncludeFilePaths.Add(TEXT("/VRM4UShaders/Private/VrmShadowAtlas.ush"));
	Sample->OutputType = CMOT_Float3;
	Sample->Code = FString::Printf(TEXT("float3 P = float3(%.9f, %.9f, %.9f); ")
		TEXT("int2 xy = int2(Parameters.SvPosition.xy); ")
		TEXT("FDFVector3 behind = DFPromote(P + float3(2,0,0)); ")
		// Measure receiver separation independently of the 0.2 cm bias.
		TEXT("if (all(xy == int2(135,128))) return float3(")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(3,0,0)), NormalWS, 0.2, false, 0, 5, 2), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(4,0,0)), NormalWS, 0.2, true, 2, 5, 2), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(5,0,0)), NormalWS, 0.2, true, 1, 5, 2)); ")
		TEXT("if (all(xy == int2(136,128))) return float3(")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(2,0,0)), NormalWS, 0.2, false, 0, 1, 0), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(2,0,0)), NormalWS, 0.2, false, 0, 3, 0), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(2,0,0)), NormalWS, 0.2, false, 0, 0, 2)); ")
		// Projector +X points into the character, so its inferred front is -X.
		TEXT("if (all(xy == int2(137,128))) return float3(")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.2, true, 2, 5, 2, float3(-1,0,0), 0.8), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.2, true, 2, 5, 2, float3(0,1,0), 0.8), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.2, true, 2, 5, 2, float3(1,0,0), 0.8)); ")
		TEXT("if (all(xy == int2(138,128))) return float3(")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P+float3(4,0,0)), NormalWS, 0.2, true, 2, 5, 2, float3(1,0,0), 0.8), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.2, true, 2, 5, 2, float3(1,0,0), 1), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.2, true, 2, 5, 2, float3(1,0,0), 0)); ")
		TEXT("if (all(xy == int2(130,128))) { float3 grazing = float3(-0.13, sqrt(1-0.13*0.13), 0); ")
		TEXT("return float3(VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, grazing, 0.1, false, 0), ")
		TEXT("VrmSampleShadowMap(ShadowDepth, ShadowProjectionData, behind, grazing, 0.1, false, 0), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, WSToDF(LWCWorldPosition), NormalWS, 0.1, true, 0)); } ")
		// Known tilted plane and unit projection, plus a zero-area fallback.
		TEXT("if (all(xy == int2(131,128))) { float3 u=float3(1,0,0),v=float3(0,1,0),z=float3(0,0,1); ")
		TEXT("return float3(VrmReceiverSlope(float3(-1,-2,1),u,v,z,float2(4,4)), VrmReceiverSlope(0,u,v,z,1).x); } ")
		// A 2x1 test tile in the metadata has red depths [1,0]. A negative slope
		// raises the left tap above the blocker while leaving the right tap lit.
		TEXT("if (all(xy == int2(132,128))) return float3(")
		TEXT("VrmFilterShadowTile(ShadowProjectionData,0,int2(2,1),0.5,0.95,true,2,true,true,0), ")
		TEXT("VrmFilterShadowTile(ShadowProjectionData,0,int2(2,1),0.5,0.95,true,2,true,true,float2(-0.2,0)), ")
		TEXT("VrmFilterShadowTile(ShadowProjectionData,0,int2(2,1),0.5,0.95,true,2,true,true,float2(0.2,0))); ")
		// The metadata texture starts with red [1,0]. Exercise the single gather at the top edge.
		TEXT("if (all(xy == int2(133,128))) { float2 size = float2(10,64); float2 uv = float2(1,0.5)/size; ")
		TEXT("return float3(VrmMeshPCF2(ShadowProjectionData,size,uv,0.95,float2(-0.2,0)), ")
		TEXT("VrmMeshPCF2(ShadowProjectionData,size,uv,0.95,float2(0.2,0)), ")
		TEXT("VrmMeshPCF2(ShadowProjectionData,size,0,0.95,float2(-0.2,0))); } ")
		TEXT("if (all(xy == int2(134,128))) { float3 u=float3(0,2,0), v=float3(0,0,-2), z=float3(-0.5,0,0); ")
		TEXT("return float3(VrmMeshReceiverSlope(float3(-1,-1,2),u,v,z,float2(4,4)), VrmMeshReceiverSlope(0,u,v,z,1).x); } ")
		TEXT("if (all(xy == int2(129,128))) return float3(")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, -NormalWS, 0.1, false, 0), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, float3(0,1,0), 0.1, true, 1), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, -NormalWS, 0.1, true, 4)); ")
		TEXT("if (all(xy == 128)) return float3(VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, behind, NormalWS, 0.1, false, 0), ")
		TEXT("VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, DFPromote(P-float3(2,0,0)), NormalWS, 0.1, true, 1), ")
		TEXT("VrmSampleShadowMask(ShadowDepth, float2(%.9f, %.9f)).r); ")
		// Compare both paths over the silhouette and beyond the projection. Subpixel offsets exercise PCF.
		TEXT("float2 uv = (float2(xy) + float2(0.25, 0.75) - 128) / 224.0; ")
		TEXT("P = float3(%.9f, %.9f, %.9f) + float3(550, uv.x * %.9f, -uv.y * %.9f); ")
		TEXT("int q = xy.x %% 5; ")
		TEXT("FDFVector3 samplePos = DFPromote(P); ")
		TEXT("if (ShadowProjectionData.Load(int3(7,0,0)).y > 1.e6) samplePos = DFAdd(samplePos, MakeDFVector3(float3(0,10000000,0),float3(0,0.375,0))); ")
		TEXT("float a = VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, samplePos, NormalWS, 0.1, true, q); ")
		TEXT("float b = VrmSampleShadowMap(ShadowDepth, ShadowProjectionData, samplePos, NormalWS, 0.1, true, q); ")
		TEXT("float c = VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, samplePos, NormalWS, 0.1, true, q, 300, 100); ")
		TEXT("return float3(a, b, c);"),
		Hit.X, Hit.Y, Hit.Z, U, V, A->GetComponentLocation().X, A->GetComponentLocation().Y,
		A->GetComponentLocation().Z, A->OrthoWidth, A->OrthoWidth);
	Sample->Inputs.Reset();
	for (FName Name : {FName(TEXT("ShadowDepth")), FName(TEXT("ShadowProjectionData"))})
	{
		auto* Texture = NewObject<UMaterialExpressionTextureObjectParameter>(Material);
		Texture->ParameterName = Name;
		Texture->Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Material->GetExpressionCollection().AddExpression(Texture);
		auto& Input = Sample->Inputs.AddDefaulted_GetRef();
		Input.InputName = Name;
		Input.Input.Connect(0, Texture);
	}
	// The receiver cube faces -X, toward the projector. Exercise the actual material normal input.
	auto* Normal = NewObject<UMaterialExpressionPixelNormalWS>(Material);
	Material->GetExpressionCollection().AddExpression(Normal);
	auto& NormalInput = Sample->Inputs.AddDefaulted_GetRef();
	NormalInput.InputName = TEXT("NormalWS");
	NormalInput.Input.Connect(0, Normal);
	auto* Position = NewObject<UMaterialExpressionWorldPosition>(Material);
	Material->GetExpressionCollection().AddExpression(Position);
	auto& PositionInput = Sample->Inputs.AddDefaulted_GetRef();
	PositionInput.InputName = TEXT("WorldPosition");
	PositionInput.Input.Connect(0, Position);
	Material->SetShadingModel(MSM_Unlit);
	Material->GetEditorOnlyData()->EmissiveColor.Connect(0, Sample);
	Material->PostEditChange();
	Material->ForceRecompileForRendering(EMaterialShaderPrecompileMode::Synchronous);
#if UE_VERSION_OLDER_THAN(5, 7, 0)
	const bool bCompileError = Material->IsCompilingOrHadCompileError(GMaxRHIFeatureLevel);
#else
	const bool bCompileError = Material->IsCompilingOrHadCompileError(GMaxRHIShaderPlatform);
#endif
	if (!TestFalse(TEXT("Receiver compiled"), bCompileError)) return false;
	auto* Instance = UMaterialInstanceDynamic::Create(Material, View);
	TestTrue(TEXT("Bind the two automatic targets"), A->ApplyToMaterial(Instance));
	auto* Screen = World->SpawnActor<AStaticMeshActor>(FVector(-2000,0,0), FRotator::ZeroRotator);
	Screen->GetStaticMeshComponent()->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
	Screen->GetStaticMeshComponent()->SetMaterial(0, Instance);
	View->SetWorldLocation(FVector(-2100,0,0));
	View->CaptureSource = SCS_SceneColorHDR;
	View->PostProcessSettings.bOverride_AutoExposureMethod = true;
	View->PostProcessSettings.AutoExposureMethod = AEM_Manual;
	View->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	View->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	FAssetCompilingManager::Get().FinishAllCompilation();
	auto Probe = [&](bool bEnabled)
	{
		A->CaptureShadow();
		Capture();
		const auto Colors = Read(View->TextureTarget);
		if (!TestEqual(TEXT("Receiver dimensions"), Colors.Num(), 256*256)) return FLinearColor::Black;
		const auto& Rejected = Colors[128*256+129];
		TestTrue(TEXT("Back-facing and tangent receivers stay lit with and without PCF"),
			Rejected.R > 0.99f && Rejected.G > 0.99f && Rejected.B > 0.99f);
		const auto& Distance = Colors[128*256+135];
		TestTrue(TEXT("5 cm range with 2 cm fade at 3, 4 and 5 cm"),
			FMath::IsNearlyEqual(Distance.R, bEnabled ? 0.f : 1.f, 0.002f) &&
			FMath::IsNearlyEqual(Distance.G, bEnabled ? 0.5f : 1.f, 0.002f) && Distance.B > 0.998f);
		const auto& Cutoff = Colors[128*256+136];
		TestTrue(TEXT("Zero fade gives a hard cutoff and zero range disables it"),
			Cutoff.R > 0.99f && FMath::IsNearlyEqual(Cutoff.G, bEnabled ? 0.f : 1.f, 0.002f) &&
			FMath::IsNearlyEqual(Cutoff.B, bEnabled ? 0.f : 1.f, 0.002f));
		const auto& Angles = Colors[128*256+137];
		TestTrue(TEXT("View fade keeps front, side and rear shadow strengths of 100, 80 and 20 percent"),
			FMath::IsNearlyEqual(Angles.R, bEnabled ? 0.f : 1.f, 0.002f) &&
			FMath::IsNearlyEqual(Angles.G, bEnabled ? 0.2f : 1.f, 0.002f) &&
			FMath::IsNearlyEqual(Angles.B, bEnabled ? 0.8f : 1.f, 0.002f));
		const auto& Combined = Colors[128*256+138];
		TestTrue(TEXT("View fade multiplies distance fade and supports full and zero strengths"),
			FMath::IsNearlyEqual(Combined.R, bEnabled ? 0.9f : 1.f, 0.002f) &&
			Combined.G > 0.998f && FMath::IsNearlyEqual(Combined.B, bEnabled ? 0.f : 1.f, 0.002f));
		const auto& Fade = Colors[128*256+130];
		const float ExpectedFade = bEnabled ? 0.5f : 1.f;
		TestTrue(TEXT("Both samplers fade at grazing incidence and the real LWC input outside the frustum stays lit"),
			FMath::IsNearlyEqual(Fade.R, ExpectedFade, 0.002f) && FMath::IsNearlyEqual(Fade.G, ExpectedFade, 0.002f) && Fade.B > 0.99f);
		const auto& Slope = Colors[128*256+131];
		TestTrue(TEXT("Receiver plane slopes and degenerate fallback"),
			FMath::IsNearlyEqual(Slope.R, 0.25f, 0.001f) && FMath::IsNearlyEqual(Slope.G, 0.5f, 0.001f) && Slope.B < 0.001f);
		if (bEnabled)
		{
			const auto& Edge = Colors[128*256+133];
			TestTrue(TEXT("Single gather corrects individual taps and renormalizes at the border"),
				Edge.R > 0.99f && FMath::IsNearlyEqual(Edge.G, 0.5f, 0.002f) && Edge.B < 0.001f);
			const auto& MeshSlope = Colors[128*256+134];
			TestTrue(TEXT("Orthographic slope accounts for axis rotation and different depth scale"),
				FMath::IsNearlyEqual(MeshSlope.R, 0.0625f, 0.001f) && FMath::IsNearlyEqual(MeshSlope.G, 0.125f, 0.001f) && MeshSlope.B < 0.001f);
			const auto& Corrected = Colors[128*256+132];
			TestTrue(TEXT("Signed receiver correction is applied per PCF tap"),
				FMath::IsNearlyEqual(Corrected.R, 0.5f, 0.002f) && Corrected.G > 0.99f && FMath::IsNearlyEqual(Corrected.B, 0.5f, 0.002f));
		}
		int32 Mismatches = 0;
		int32 Partial[5] = {};
		for (int32 I = 0; I < Colors.Num(); ++I)
		{
			if (I / 256 == 128 && I % 256 >= 128 && I % 256 <= 138) continue;
			const auto& Pixel = Colors[I];
			const int32 Quality = (I % 256) % 5;
			if (!FMath::IsNearlyEqual(Pixel.R, Pixel.G, 0.001f) ||
				Pixel.B + 0.001f < Pixel.R ||
				(!bEnabled && Pixel.R < 0.99f)) ++Mismatches;
			if (Pixel.R > 0.01f && Pixel.R < 0.99f) ++Partial[Quality];
		}
		TestEqual(TEXT("Mesh and generic visibility agree"), Mismatches, 0);
		if (bEnabled)
		{
			TestEqual(TEXT("Quality 1 stays binary"), Partial[1], 0);
			TestTrue(TEXT("Default and explicit PCF filter edges"), Partial[0] && Partial[2] && Partial[3] && Partial[4]);
		}
		return Colors[128*256+128];
	};
	A->bEnabled = false;
	const auto Off = Probe(false);
	A->bEnabled = true;
	const auto On = Probe(true);
	AddInfo(FString::Printf(TEXT("Receiver disabled %s, enabled %s"), *Off.ToString(), *On.ToString()));
	TestTrue(TEXT("Disabled returns full visibility"), Off.R > 0.99f && Off.G > 0.99f);
	TestTrue(TEXT("Receiver in shadow behind caster, lit in front"), On.R < 0.01f && On.G > 0.99f);
	TestTrue(TEXT("Mask function samples viewport UV"), FMath::IsNearlyEqual(On.B, Depth[Index].R, 0.005f));

	// Compare the gather shader against individual point reads and separable tent weights.
	const auto NearPixels = Read(View->TextureTarget);
	if (!TestEqual(TEXT("Near readback size"), NearPixels.Num(), 256 * 256)) return false;
	int32 TentErrors = 0, DistanceErrors = 0, FadedPixels = 0;
	for (int32 Y = 16; Y < 240; ++Y)
	{
		for (int32 X = 16; X < 240; ++X)
		{
			const int32 Radius = X % 5 - 1;
			if (Radius < 1 || (Y == 128 && X >= 128 && X <= 138)) continue;
			const float UTexel = (X + 0.25f - 16) * (256.f / 224.f) - 0.5f;
			const float VTexel = (Y + 0.75f - 16) * (256.f / 224.f) - 0.5f;
			float Lit = 0, DistanceLit = 0, Total = 0;
			for (int32 J = 1 - Radius; J <= Radius; ++J)
			{
				for (int32 I = 1 - Radius; I <= Radius; ++I)
				{
					const int32 TX = FMath::FloorToInt(UTexel) + I, TY = FMath::FloorToInt(VTexel) + J;
					if (TX < 0 || TY < 0 || TX >= 256 || TY >= 256) continue;
					const float Weight = (Radius - FMath::Abs(TX - UTexel)) * (Radius - FMath::Abs(TY - VTexel));
					Total += Weight;
					const float Gap = 550.f - (1.f - Depth[TY*256+TX].R) * A->FarPlane;
					if (Gap <= 0.1f) Lit += Weight;
					DistanceLit += Weight * (Gap <= 0.1f ? 1.f : FMath::Clamp((Gap - 200.f) / 100.f, 0.f, 1.f));
				}
			}
			const auto& Pixel = NearPixels[Y*256+X];
			if (!FMath::IsNearlyEqual(Pixel.R, Lit / Total, 0.002f)) ++TentErrors;
			if (!FMath::IsNearlyEqual(Pixel.B, DistanceLit / Total, 0.002f)) ++DistanceErrors;
			if (Pixel.B > Pixel.R + 0.01f && Pixel.B < 0.99f) ++FadedPixels;
		}
	}
	TestEqual(TEXT("Tent matches reference at qualities 2 through 4"), TentErrors, 0);
	TestEqual(TEXT("Distance fade matches the per-tap reference at qualities 2 through 4"), DistanceErrors, 0);
	TestTrue(TEXT("Receiver contains partial distance fades"), FadedPixels > 0);

	// Replay the same projection with a known turn fade and verify the actual receiver material.
	const auto NearRows = Read(A->ShadowProjectionData);
	if (NearRows.Num() < VrmShadowAtlas::Columns) return false;
	auto* Meta = A->ShadowProjectionData->GameThread_GetRenderTargetResource();
	TArray<FVector4f> Replay;
	for (int32 I = 0; I < VrmShadowAtlas::Columns; ++I)
		Replay.Emplace(NearRows[I].R, NearRows[I].G, NearRows[I].B, NearRows[I].A);
	Replay[8].W = .75f;
	ENQUEUE_RENDER_COMMAND(VrmTestTurnFade)([Meta, Replay = MoveTemp(Replay)](FRHICommandListImmediate& RHICmdList)
	{
		FRDGBuilder Graph(RHICmdList);
		auto* Texture = RegisterExternalTexture(Graph, Meta->GetRenderTargetTexture(), TEXT("VRM.TestTurnFade"));
		VrmShadowAtlas::WriteMetadata(Graph, Texture, Replay, ERenderTargetLoadAction::ELoad);
		Graph.Execute();
	});
	Capture();
	const auto Faded = Read(View->TextureTarget);
	if (!TestEqual(TEXT("Turn fade receiver size"), Faded.Num(), NearPixels.Num())) return false;
	const auto& Behind = Faded[128 * 256 + 128];
	TestTrue(TEXT("Turn fade leaves 25 percent shadow and preserves lit pixels"),
		FMath::IsNearlyEqual(Behind.R, .75f, .003f) && Behind.G > .99f);
	const auto& Grazing = Faded[128 * 256 + 130];
	TestTrue(TEXT("Both samplers multiply turn fade with facing"),
		FMath::IsNearlyEqual(Grazing.R, .875f, .003f) && FMath::IsNearlyEqual(Grazing.G, .875f, .003f));

	// Shift the projector, caster and probes together by 100 km plus a sub-float offset.
	Parent->SetWorldLocation(FVector(0, 10000000.375, 0));
	A->CaptureShadow();
	Capture();
	const auto FarPixels = Read(View->TextureTarget);
	if (!TestEqual(TEXT("Far readback size"), FarPixels.Num(), NearPixels.Num())) return false;
	const auto FarRows = Read(A->ShadowProjectionData);
	if (!TestEqual(TEXT("Far projection size"), FarRows.Num(), 640)) return false;
	// Compare the residual at its own scale, preserving sub-float offsets under fast math.
	const double ExpectedLow = A->GetComponentLocation().Y - double(FarRows[7].G);
	TestEqual(TEXT("The far capture ran at the translated origin"), double(FarRows[8].G), ExpectedLow, 0.001);
	int32 Drift = 0;
	for (int32 I = 0; I < FarPixels.Num(); ++I)
	{
		if (I / 256 == 128 && I % 256 >= 128 && I % 256 <= 138) continue;
		if (!FMath::IsNearlyEqual(NearPixels[I].R, FarPixels[I].R, 0.002f) ||
			!FMath::IsNearlyEqual(NearPixels[I].G, FarPixels[I].G, 0.002f) ||
			!FMath::IsNearlyEqual(NearPixels[I].B, FarPixels[I].B, 0.002f)) ++Drift;
	}
	TestEqual(TEXT("Large-world translation preserves both shadow silhouettes"), Drift, 0);
	return true;
}
#endif
