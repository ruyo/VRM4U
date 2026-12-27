// VRM4U Copyright (c) 2021-2026 Haruyoshi Yamamoto. This software is released under the MIT License.
#pragma once

#include "RenderGraphResources.h"

// One per registration. Removing or reordering sensors must never redirect a pending result.
struct FVrmLightDirectionSample
{
	// Render thread only. All sensors in a batch share the same buffer.
	TRefCountPtr<FRDGPooledBuffer> Rotations;
	int32 Index = INDEX_NONE;
	bool bResetRotation = false;

	FCriticalSection Mutex;
	uint64 Serial = 0;
	uint64 CutSerial = 0;
	FVector3f Value = FVector3f::ZeroVector;

	void Publish(uint64 InSerial, FVector3f InValue)
	{
		FScopeLock Lock(&Mutex);
		if (InSerial > Serial && InSerial >= CutSerial)
		{
			Serial = InSerial;
			Value = InValue;
		}
	}
};
