#pragma once

#include "CoreMinimal.h"
#include "InfraredSensorMath.h" // ApplyGrade, ApplyPalette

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

	/**
	 * Simulation time of fixed step StepIndex at RateHz (docs/design.md section 5.2): StepIndex /
	 * RateHz, computed from the count rather than summed, so FrameIndex at the same rate returns
	 * StepIndex exactly. Returns 0 for negative steps or a non-positive rate.
	 */
	static double StepTime(int64 StepIndex, double RateHz)
	{
		if (StepIndex <= 0 || !(RateHz > 0.0))
		{
			return 0.0;
		}
		return static_cast<double>(StepIndex) / RateHz;
	}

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

/** Range from the sensor to the surface seen by a pixel (docs/design.md section 3.1). Mirrors IR_SlantRangeMeters in IRSignal.ush. */
struct FIRGeometry
{
	/** Largest range written to the signal; also the sky value. 16-bit float holds it to within 32 m. */
	static constexpr float MaxRangeMeters = 60000.0f;

	/**
	 * Epsilon in the engine's scene depth decode. UE 5.5 reconstructs depth as
	 * 1 / (DeviceZ * C1 - C2) and lowers C2 by this amount to avoid a division by zero for the
	 * sky (CreateInvDeviceZToWorldZTransform in Engine/Private/SceneView.cpp). For a true depth
	 * D in centimetres the decoded depth is D / (1 + 1e-8 * D): 0.2% short at 2 km, 2% at 20 km,
	 * 6% at 60 km.
	 */
	static constexpr float EngineDepthEpsilon = 1.0e-8f;

	/**
	 * True depth in centimetres from the engine's scene depth, undoing EngineDepthEpsilon:
	 * D = 1 / (1 / Engine - epsilon). Depths at or beyond MaxRangeMeters, including the sky (an
	 * engine depth near 1 / epsilon) and non-positive input, return MaxRangeMeters in
	 * centimetres. Mirrors IR_SceneDepthFromEngine in IRSignal.ush.
	 */
	static float SceneDepthFromEngine(float EngineDepthCm)
	{
		constexpr float MaxDepthCm = MaxRangeMeters * 100.0f;
		if (!(EngineDepthCm > 0.0f))
		{
			return MaxDepthCm;
		}
		const float InvDepth = 1.0f / EngineDepthCm - EngineDepthEpsilon;
		return (InvDepth > 1.0f / MaxDepthCm) ? 1.0f / InvDepth : MaxDepthCm;
	}

	/**
	 * Slant range in metres from scene depth (distance along the view axis, in centimetres).
	 * Ndc is the pixel's position in [-1, 1] on each axis; TanHalfFov is the tangent of half the
	 * horizontal and vertical field of view. The view ray through the pixel is
	 * (Ndc.X * TanHalfFov.X, Ndc.Y * TanHalfFov.Y, 1), so range = depth * length(ray).
	 */
	static float SlantRangeMeters(float SceneDepthCm, const FVector2f& Ndc, const FVector2f& TanHalfFov)
	{
		const float RayX = Ndc.X * TanHalfFov.X;
		const float RayY = Ndc.Y * TanHalfFov.Y;
		const float Range = SceneDepthCm * 0.01f * FMath::Sqrt(1.0f + RayX * RayX + RayY * RayY);
		return FMath::Clamp(Range, 0.0f, MaxRangeMeters);
	}
};

/** Interim display mapping (docs/design.md section 4.6). Mirrors IR_DisplayValue in IRSensor.ush. */
struct FIRDisplay
{
	/**
	 * Display value in [0, 1] for a temperature offset from ambient: ambient reads mid-grey and
	 * +/- ThermalSpan / 2 fills the range, then level and gain grade it, then the palette applies
	 * (0 white-hot, 1 black-hot). Same order and constants as Phase 2, so the image matches it
	 * at zero noise.
	 */
	static float DisplayValue(float DeltaT, float ThermalSpan, float Gain, float Level, int32 PaletteIndex)
	{
		const float Span = FMath::Max(ThermalSpan, 0.0001f);
		const float V = FMath::Clamp(0.5f + DeltaT / Span, 0.0f, 1.0f);
		return FInfraredSensorMath::ApplyPalette(FInfraredSensorMath::ApplyGrade(V, Gain, Level), PaletteIndex);
	}

	/**
	 * UV of the centre of the detector that contains UV, for nearest-filtered display through a
	 * bilinear sampler (FR-25). Size is the detector resolution. Mirrors IR_NearestSampleUV in
	 * IRDisplay.ush.
	 */
	static FVector2f NearestSampleUV(const FVector2f& UV, const FVector2f& Size)
	{
		const float DetectorX = FMath::Min(FMath::FloorToFloat(UV.X * Size.X), Size.X - 1.0f);
		const float DetectorY = FMath::Min(FMath::FloorToFloat(UV.Y * Size.Y), Size.Y - 1.0f);
		return FVector2f((DetectorX + 0.5f) / Size.X, (DetectorY + 0.5f) / Size.Y);
	}
};

/** Step arithmetic for the live controls (docs/design.md section 7.3), unit-tested. */
struct FIRStep
{
	/**
	 * One multiplicative step: Current times Factor for Direction > 0, divided for Direction < 0,
	 * unchanged for 0. Current is raised to Floor first, so a value at zero can step up again.
	 */
	static float Multiplicative(float Current, float Direction, float Factor, float Floor)
	{
		const float Base = FMath::Max(Current, Floor);
		if (Direction > 0.0f)
		{
			return Base * Factor;
		}
		if (Direction < 0.0f)
		{
			return Base / Factor;
		}
		return Current;
	}

	/** Index one step forward or back in [0, Count), wrapping around. Count below 1 returns 0. */
	static int32 Cycle(int32 Index, int32 Count, int32 Direction)
	{
		if (Count < 1)
		{
			return 0;
		}
		const int32 Step = Direction < 0 ? -1 : 1;
		return ((Index + Step) % Count + Count) % Count;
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
