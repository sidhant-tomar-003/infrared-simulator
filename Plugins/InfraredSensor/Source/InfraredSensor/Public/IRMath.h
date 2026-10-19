#pragma once

#include "CoreMinimal.h"

/**
 * Pure, stateless helpers for the sensor pipeline (docs/design.md sections 4 and 5).
 * Free of engine state so they are unit-tested, and mirrored exactly by
 * Shaders/IRCommon.ush where the GPU needs the same result.
 */

/**
 * Deterministic noise. PCG integer hash (RXS-M-XS variant, recommended as the default GPU
 * hash by Jarzynski and Olano 2020) instead of a float hash, which loses precision at large
 * detector coordinates and long run times. The same inputs always produce the same values,
 * on the CPU and in IRCommon.ush.
 */
struct FIRNoise
{
	/** One PCG step. Identical to IR_Pcg in IRCommon.ush. */
	static uint32 Pcg(uint32 Value)
	{
		const uint32 State = Value * 747796405u + 2891336453u;
		const uint32 Word = ((State >> ((State >> 28u) + 4u)) ^ State) * 277803737u;
		return (Word >> 22u) ^ Word;
	}

	/**
     * Hash of a detector position, a frame index, and a seed, by nesting PCG steps (the
     * multi-dimensional construction from Jarzynski and Olano). The shader receives the
     * frame index and seed as floats, which are exact below 2^24, so both are taken
     * modulo 2^24 before hashing on both sides.
     */
	static uint32 Hash4(uint32 X, uint32 Y, uint32 Frame, uint32 Seed)
	{
		constexpr uint32 Mask24 = (1u << 24) - 1u;
		return Pcg(X + Pcg(Y + Pcg((Frame & Mask24) + Pcg(Seed & Mask24))));
	}

	/** Maps a hash to [0, 1) using its top 24 bits, which a float represents exactly. */
	static float ToUnit(uint32 Hash)
	{
		return static_cast<float>(Hash >> 8u) * (1.0f / 16777216.0f);
	}

	/**
     * Box-Muller transform: two independent uniform hashes to two independent standard
     * normal values. The first uniform is taken as 1 - u so it lies in (0, 1] and the
     * logarithm is finite.
     */
	static FVector2f GaussianPair(uint32 HashA, uint32 HashB)
	{
		const float U1 = 1.0f - ToUnit(HashA);
		const float U2 = ToUnit(HashB);
		const float Radius = FMath::Sqrt(-2.0f * FMath::Loge(U1));
		const float Angle = UE_TWO_PI * U2;
		return FVector2f(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle));
	}

	/**
     * Standard normal value for one detector on one frame. The second uniform comes from a
     * further PCG step of the first hash. Temporal noise is this value times NETD (kelvin).
     */
	static float DetectorGaussian(uint32 X, uint32 Y, uint32 Frame, uint32 Seed)
	{
		const uint32 HashA = Hash4(X, Y, Frame, Seed);
		return GaussianPair(HashA, Pcg(HashA)).X;
	}
};

/** Sensor frame timing (docs/design.md section 5.1). */
struct FIRTiming
{
	/**
     * Tolerance in frames when converting time to a frame index. Simulation time is a sum
     * of floating-point steps, so a time meant to land exactly on a frame boundary can fall
     * just below it, which would repeat one index and skip the next. Snapping within a
     * thousandth of a frame removes that without affecting any real timing.
     */
	static constexpr double FrameIndexEpsilon = 1.0e-3;

	/** floor(SimTime * FrameRate), with the tolerance above. Returns 0 for non-positive inputs. */
	static int64 FrameIndex(double SimTimeSeconds, double FrameRateHz)
	{
		if (!(FrameRateHz > 0.0) || !(SimTimeSeconds > 0.0))
		{
			return 0;
		}
		return static_cast<int64>(FMath::FloorToDouble(SimTimeSeconds * FrameRateHz + FrameIndexEpsilon));
	}
};

/** Detector integration over a supersampled render (docs/design.md sections 4.1 and 11). */
struct FIRSampling
{
	/** Render resolution for a detector resolution and supersample factor K (K below 1 counts as 1). */
	static FIntPoint RenderResolution(const FIntPoint& Detector, int32 K)
	{
		const int32 SafeK = FMath::Max(1, K);
		return FIntPoint(Detector.X * SafeK, Detector.Y * SafeK);
	}

	/** First render texel of a detector's K x K block. */
	static FIntPoint BlockOrigin(const FIntPoint& DetectorPixel, int32 K)
	{
		const int32 SafeK = FMath::Max(1, K);
		return FIntPoint(DetectorPixel.X * SafeK, DetectorPixel.Y * SafeK);
	}

	/**
     * Render texel used for per-detector labels (class ID, range): the block centre, rounded
     * down for even K. Labels are not averaged because an average of class IDs is meaningless.
     */
	static FIntPoint CenterSample(const FIntPoint& DetectorPixel, int32 K)
	{
		const int32 SafeK = FMath::Max(1, K);
		return BlockOrigin(DetectorPixel, SafeK) + FIntPoint(SafeK / 2, SafeK / 2);
	}

	/** Weight of each render sample in the box-filter average. */
	static float SampleWeight(int32 K)
	{
		const int32 SafeK = FMath::Max(1, K);
		return 1.0f / static_cast<float>(SafeK * SafeK);
	}

	/**
     * Largest supersample factor no greater than RequestedK whose render resolution stays
     * within MaxRenderPixels (the video-memory cap, docs/design.md section 2.2). Never below 1,
     * even when the detector alone exceeds the cap.
     */
	static int32 CapSupersampleFactor(const FIntPoint& Detector, int32 RequestedK, int64 MaxRenderPixels)
	{
		const int64 DetectorPixels = static_cast<int64>(FMath::Max(1, Detector.X)) * static_cast<int64>(FMath::Max(1, Detector.Y));
		for (int32 K = FMath::Max(1, RequestedK); K > 1; --K)
		{
			if (DetectorPixels * K * K <= MaxRenderPixels)
			{
				return K;
			}
		}
		return 1;
	}
};

/** Runtime parameter validation (docs/design.md section 7.2). */
struct FIRParamRange
{
	/**
     * Clamps a value to [Min, Max]. Non-finite input (NaN or infinity) returns Fallback, so a
     * setter can pass the current value and leave the parameter unchanged.
     */
	static float ClampFinite(float Value, float Min, float Max, float Fallback)
	{
		if (!FMath::IsFinite(Value))
		{
			return Fallback;
		}
		return FMath::Clamp(Value, Min, Max);
	}
};
