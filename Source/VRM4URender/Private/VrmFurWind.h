// VRM4U Copyright (c) 2026 Haruyoshi Yamamoto. MIT License.
#pragma once

#include "CoreMinimal.h"
#include "SceneProxies/WindSourceSceneProxy.h"

// Snapshot shared by all fur proxies in one view family. Never retain scene
// pointers across frames. A zero-speed source is distinct from no source.
struct FVrmFurWind
{
	FVector Minimum = FVector::ZeroVector;
	FVector Maximum = FVector::ZeroVector;
	bool bHasDirectional = false;

	void Add(const FWindSourceSceneProxy& Source)
	{
		FWindData Data;
		float Strength = 0.f;
		if (!Source.GetDirectionalWindParameters(Data, Strength)) return;

		bHasDirectional = true;
		// Use absolute strength even with a single source. Opposing winds cancel.
		const FVector Force = Data.Direction * (Data.Speed * FMath::Max(0.f, Strength));
		Minimum += Force * (1.f + FMath::Max(0.f, Data.MinGustAmt));
		Maximum += Force * (1.f + FMath::Max(0.f, Data.MaxGustAmt));
	}

	FVector Resolve(const FVector& Fallback, float Scale, float Phase) const
	{
		if (!bHasDirectional) return Fallback;
		const float Alpha = 0.5f + 0.5f * FMath::Sin(Phase);
		return (Minimum + (Maximum - Minimum) * Alpha) * Scale;
	}
};
