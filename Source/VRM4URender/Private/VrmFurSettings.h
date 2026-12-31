// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "VrmFurComponent.h"

// Resolve on the game thread, not per vertex. Neutral controls preserve serialized
// coefficients, including per-character tuning and Blueprint overrides.
struct FVrmFurSettings
{
	float Width, Thickness, RootSpread, RootBlend, RootAO;
	float UndercoatDensity, UndercoatLength;
	float Stiffness, Damping, MaxBend;
	float WindStrength, SceneWindScale;

	explicit FVrmFurSettings(const UVrmFurComponent& C)
	{
		const float Size = FMath::Clamp(C.FurThickness, 0.1f, 2.f);
		Width = C.Width * Size;
		Thickness = FMath::Clamp(C.Thickness * FMath::Sqrt(Size), 0.05f, 1.f);

		const float Root = FMath::Clamp(C.RootSoftness, 0.f, 1.f) - 0.5f;
		RootSpread = FMath::Clamp(C.RootSpread + 1.6f * Root, 0.f, 2.f);
		RootBlend = FMath::Clamp(C.RootBlend + Root, 0.f, 1.f);
		RootAO = FMath::Clamp(C.RootAO * (1.f - Root), 0.f, 1.f);

		const float Coat = FMath::Clamp(C.Undercoat, 0.f, 2.f) / 1.5f;
		UndercoatLength = FMath::Clamp(C.UndercoatLength * (0.5f + 0.5f * Coat), 0.f, 1.f);
		UndercoatDensity = C.bEnableUndercoat && UndercoatLength > 0.f
			? FMath::Clamp(C.UndercoatDensity * Coat, 0.f, 2.f) : 0.f;

		// Scale damping with the natural frequency to preserve the damping ratio.
		const float Soft = FMath::Clamp(C.Softness, 0.f, 1.f);
		const float Rate = FMath::Exp2(1.f - 2.f * Soft);
		Stiffness = FMath::Clamp(C.Stiffness * Rate * Rate, 1.f, 900.f);
		Damping = FMath::Clamp(C.Damping * Rate, 0.f, 60.f);
		MaxBend = FMath::Clamp(C.MaxBend * (0.5f + Soft), 0.f, 1.5f);

		const float Wind = FMath::Max(C.Wind, 0.f);
		WindStrength = C.WindStrength * Wind;
		SceneWindScale = FMath::Max(0.f, C.SceneWindScale) * Wind;
	}

	static int32 SegmentsForLength(float Cm)
	{
		if (Cm <= 1.f) return 1;
		if (Cm <= 4.f) return 2;
		return Cm <= 10.f ? 3 : 4;
	}
};
