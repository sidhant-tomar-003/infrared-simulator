#pragma once

#include "CoreMinimal.h"

/**
 * Pure, stateless math helpers for the IR sensor. Kept free of engine state so they
 * can be unit-tested, and so the C++ mirrors the HLSL in Shaders/IRPostProcess.ush.
 */
struct FInfraredSensorMath
{
	/** Effective FOV = BaseFOV / clamp(Zoom, ZoomMin, ZoomMax). Degrees in, degrees out. */
	static float ComputeFOV(float BaseFOV, float Zoom, float ZoomMin, float ZoomMax)
	{
		const float SafeMin = FMath::Max(KINDA_SMALL_NUMBER, ZoomMin);
		const float SafeMax = FMath::Max(SafeMin, ZoomMax);
		const float ClampedZoom = FMath::Clamp(Zoom, SafeMin, SafeMax);
		return BaseFOV / ClampedZoom;
	}

	/** Basic grading: shift by Level, scale by Gain, clamp to [0,1]. */
	static float ApplyGrade(float Value, float Gain, float Level)
	{
		return FMath::Clamp((Value - Level) * Gain, 0.0f, 1.0f);
	}

	/** Palette: index 0 is white-hot (identity), anything else is black-hot (inverted). */
	static float ApplyPalette(float Value, int32 PaletteIndex)
	{
		return (PaletteIndex <= 0) ? Value : (1.0f - Value);
	}
};
