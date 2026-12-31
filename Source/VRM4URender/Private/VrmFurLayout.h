// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "CoreMinimal.h"

// Two contiguous ranges share a draw. Keep the guard range fixed so changing
// the undercoat never changes the outer silhouette or its random sequence.
struct FVrmFurLayout
{
	uint32 Guards;
	uint32 Undercoat;
	uint32 Segments;

	FVrmFurLayout(uint32 SourceTriangles, float Density, int32 InSegments, float UndercoatRatio)
		: Guards(FMath::RoundToInt(FMath::Clamp(SourceTriangles * Density, 1.f, 131072.f)))
		, Undercoat(FMath::RoundToInt(Guards * FMath::Clamp(UndercoatRatio, 0.f, 2.f)))
		, Segments(FMath::Clamp(InSegments, 1, 4))
	{
	}

	uint32 Total() const { return Guards + Undercoat; }
	// Counts are in float4 elements. The first state vector holds the three
	// frame offsets consumed by VrmFurVertexFactory.ush.
	uint32 HistoryElements() const { return Total() * 3; }
	uint32 StateStride() const { return Total() + Vertices() / 2; }
	uint32 StateElements() const { return 1 + StateStride() * 3; }
	uint32 StateOffset(uint32 Frame) const { return (Frame & 1u) * StateStride(); }
	uint32 Vertices() const { return Guards * 2 * (Segments + 1) + Undercoat * 4; }
	uint32 Triangles() const { return 2 * (Guards * Segments + Undercoat); }

	// Stock shadow mask is zero above max(Limit, .001). Keep an extra
	// margin at segment boundaries for interpolation and raster precision.
	uint32 ShadowSteps(float Limit) const
	{
		if (!(Limit >= 0.f && Limit < 1.f)) return Segments;
		return FMath::Min(Segments, uint32(FMath::CeilToInt((FMath::Max(.001f, Limit) + .001f) * Segments)));
	}

	// A nonzero prefix builds only the surviving guard quads. The undercoat
	// can reuse its original index range, including its original vertex IDs.
	void BuildIndices(TArray<uint32>& Out, uint32 GuardPrefix = 0) const
	{
		check(GuardPrefix <= Segments);
		const uint32 Count = GuardPrefix ? Guards : Total();
		const uint32 NumIndices = GuardPrefix ? 6 * Guards * GuardPrefix : 3 * Triangles();
		Out.SetNumUninitialized(NumIndices);
		uint32* Dest = Out.GetData();
		uint32 Base = 0;
		for (uint32 I = 0; I < Count; ++I)
		{
			const uint32 Steps = I < Guards ? Segments : 1;
			const uint32 DrawSteps = GuardPrefix ? GuardPrefix : Steps;
			for (uint32 J = 0; J < DrawSteps; ++J)
			{
				const uint32 A = Base + 2 * J;
				*Dest++ = A;
				*Dest++ = A + 1;
				*Dest++ = A + 2;
				*Dest++ = A + 2;
				*Dest++ = A + 1;
				*Dest++ = A + 3;
			}
			Base += 2 * (Steps + 1);
		}
		check(Dest == Out.GetData() + NumIndices && (GuardPrefix || Base == Vertices()));
	}
};
