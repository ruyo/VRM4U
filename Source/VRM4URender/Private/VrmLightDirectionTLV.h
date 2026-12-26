// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "Misc/EngineVersionComparison.h"
#include "RenderGraphBuilder.h"
#include "HAL/IConsoleManager.h"

// UE 5.6-5.9 keep FTranslucencyLightingVolumeTextures local to the deferred renderer.
// Isolate the private registry dependency here. Never retain an RDG texture across graphs.
namespace VrmLightDirectionTLV
{
struct FTextures
{
	using FMember = FRDGTextureRegistry FRDGBuilder::*;
	friend FMember GetMember(FTextures);
};

template<typename Tag, typename Tag::FMember Ptr>
struct TRegistryAccess
{
	friend typename Tag::FMember GetMember(Tag) { return Ptr; }
};
template struct TRegistryAccess<FTextures, &FRDGBuilder::Textures>;

inline FRDGTextureRegistry& Registry(FRDGBuilder& Graph)
{
	return Graph.*GetMember(FTextures{});
}

inline bool FindBeforeBlur(FRDGBuilder& Graph, FRDGTextureHandle First, FRDGTextureRef& Inner, FRDGTextureRef& Outer)
{
#if UE_VERSION_OLDER_THAN(5, 7, 0)
	static const auto* Blur = IConsoleManager::Get().FindConsoleVariable(TEXT("r.TranslucencyVolumeBlur"));
#else
	static const auto* Blur = IConsoleManager::Get().FindConsoleVariable(TEXT("r.TranslucencyLightingVolume.Blur"));
#endif
	if (!Blur || !First.IsValid() || FRDGBuilder::IsImmediateMode()) return false;

	// Each generation is an inner / outer pair in a single-view family. The final spatial
	// filter creates a new pair. Light injection can also create intermediate textures.
	auto& Textures = Registry(Graph);
	TArray<FRDGTextureRef, TInlineAllocator<8>> Volumes;
	for (auto Index = First; Index < Textures.End(); ++Index)
	{
		FRDGTextureRef Texture = Textures[Index];
		if (Texture->Desc.Dimension != ETextureDimension::Texture3D || !Texture->Name ||
			FCString::Strcmp(Texture->Name, TEXT("TranslucentVolumeDirectional")) != 0) continue;
		const auto& Desc = Texture->Desc;
		if (Desc.Format != PF_FloatRGBA || Desc.Extent.X != Desc.Extent.Y || Desc.Extent.X != Desc.Depth ||
			!Texture->HasBeenProduced() || (!Volumes.IsEmpty() && Desc.Extent != Volumes[0]->Desc.Extent)) return false;
		Volumes.Add(Texture);
	}
	const int32 Start = Volumes.Num() - (Blur->GetInt() ? 4 : 2);
	if (Start < 0 || Start % 2 != 0) return false;
	Inner = Volumes[Start];
	Outer = Volumes[Start + 1];
	return true;
}
}
