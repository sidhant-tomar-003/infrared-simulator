#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "IRMath.h"

#include <limits>

// Reference values computed from the published PCG RXS-M-XS code (Reed, "Hash Functions for
// GPU Rendering"); pinning them keeps the C++ and IRCommon.ush on the reference algorithm.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRNoisePcgReferenceTest, "InfraredSensor.Noise.PcgReference", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRNoisePcgReferenceTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("pcg(0)"), static_cast<int64>(FIRNoise::Pcg(0u)), static_cast<int64>(129708002u));
	TestEqual(TEXT("pcg(1)"), static_cast<int64>(FIRNoise::Pcg(1u)), static_cast<int64>(2831084092u));
	TestEqual(TEXT("pcg(42)"), static_cast<int64>(FIRNoise::Pcg(42u)), static_cast<int64>(1223963391u));
	TestEqual(TEXT("pcg(0xFFFFFFFF)"), static_cast<int64>(FIRNoise::Pcg(0xFFFFFFFFu)), static_cast<int64>(3861530882u));
	TestEqual(TEXT("hash4(1,2,3,4)"), static_cast<int64>(FIRNoise::Hash4(1u, 2u, 3u, 4u)), static_cast<int64>(2917755029u));
	TestEqual(TEXT("hash4(1279,1023,108000,7)"), static_cast<int64>(FIRNoise::Hash4(1279u, 1023u, 108000u, 7u)), static_cast<int64>(3416845913u));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRNoiseDeterminismTest, "InfraredSensor.Noise.Determinism", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRNoiseDeterminismTest::RunTest(const FString& Parameters)
{
	const float First = FIRNoise::DetectorGaussian(100u, 200u, 30u, 1u);
	const float Again = FIRNoise::DetectorGaussian(100u, 200u, 30u, 1u);
	TestEqual(TEXT("same inputs give the same value"), First, Again);
	TestNotEqual(TEXT("next frame differs"), First, FIRNoise::DetectorGaussian(100u, 200u, 31u, 1u));
	TestNotEqual(TEXT("neighbouring detector differs"), First, FIRNoise::DetectorGaussian(101u, 200u, 30u, 1u));
	TestNotEqual(TEXT("another seed differs"), First, FIRNoise::DetectorGaussian(100u, 200u, 30u, 2u));
	// Frame and seed are taken modulo 2^24, matching the float-encoded shader inputs.
	TestEqual(TEXT("frame wraps at 2^24"), First, FIRNoise::DetectorGaussian(100u, 200u, 30u + (1u << 24), 1u));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRNoiseUniformTest, "InfraredSensor.Noise.Uniform", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRNoiseUniformTest::RunTest(const FString& Parameters)
{
	// A 640 x 320 block on one frame: mean 1/2 and variance 1/12 for a uniform distribution.
	double Sum = 0.0;
	double SumSq = 0.0;
	int32 Count = 0;
	bool bInRange = true;
	for (uint32 Y = 0; Y < 320u; ++Y)
	{
		for (uint32 X = 0; X < 640u; ++X)
		{
			const float U = FIRNoise::ToUnit(FIRNoise::Hash4(X, Y, 5u, 0u));
			bInRange &= (U >= 0.0f && U < 1.0f);
			Sum += U;
			SumSq += static_cast<double>(U) * U;
			++Count;
		}
	}
	const double Mean = Sum / Count;
	const double Variance = SumSq / Count - Mean * Mean;
	TestTrue(TEXT("all values in [0, 1)"), bInRange);
	TestEqual(TEXT("mean"), Mean, 0.5, 0.005);
	TestEqual(TEXT("variance"), Variance, 1.0 / 12.0, 0.002);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRNoiseGaussianTest, "InfraredSensor.Noise.Gaussian", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRNoiseGaussianTest::RunTest(const FString& Parameters)
{
	// Sampled at H30T-scale coordinates one hour into a 30 Hz run (frame 108000), where the
	// previous float hash had degraded: the statistics must still be standard normal.
	double Sum = 0.0;
	double SumSq = 0.0;
	int32 Count = 0;
	for (uint32 Y = 768u; Y < 1024u; ++Y)
	{
		for (uint32 X = 512u; X < 1280u; ++X)
		{
			const double G = FIRNoise::DetectorGaussian(X, Y, 108000u, 7u);
			Sum += G;
			SumSq += G * G;
			++Count;
		}
	}
	const double Mean = Sum / Count;
	const double StdDev = FMath::Sqrt(SumSq / Count - Mean * Mean);
	TestEqual(TEXT("mean"), Mean, 0.0, 0.01);
	TestEqual(TEXT("standard deviation"), StdDev, 1.0, 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRNoiseResolutionTest, "InfraredSensor.Noise.HighCoordinateResolution", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRNoiseResolutionTest::RunTest(const FString& Parameters)
{
	// The previous float hash kept only a few dozen distinct values at x = 1280 after an hour.
	// The integer hash keeps the full 24-bit resolution: almost every sample is distinct.
	TSet<uint32> Distinct;
	constexpr int32 Samples = 10000;
	for (int32 I = 0; I < Samples; ++I)
	{
		const uint32 X = 1180u + static_cast<uint32>(I % 100);
		const uint32 Frame = 108000u + static_cast<uint32>(I / 100);
		Distinct.Add(FIRNoise::Hash4(X, 1000u, Frame, 0u) >> 8u);
	}
	TestTrue(TEXT("at least 99.8% distinct 24-bit values"), Distinct.Num() >= Samples - 20);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRClockFrameIndexTest, "InfraredSensor.Clock.FrameIndex", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRClockFrameIndexTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("time 0"), FIRTiming::FrameIndex(0.0, 30.0), static_cast<int64>(0));
	TestEqual(TEXT("just inside frame 0"), FIRTiming::FrameIndex(0.03, 30.0), static_cast<int64>(0));
	TestEqual(TEXT("one second at 30 Hz"), FIRTiming::FrameIndex(1.0, 30.0), static_cast<int64>(30));
	TestEqual(TEXT("non-positive rate"), FIRTiming::FrameIndex(5.0, 0.0), static_cast<int64>(0));
	TestEqual(TEXT("negative time"), FIRTiming::FrameIndex(-1.0, 30.0), static_cast<int64>(0));

	// Accumulating one frame interval per step, as a fixed-step clock does, must advance the
	// index by exactly one every step, with no repeats or skips from rounding.
	const double Rates[] = { 8.7, 25.0, 30.0, 60.0 };
	for (double Rate : Rates)
	{
		const double Step = 1.0 / Rate;
		double Time = 0.0;
		bool bMonotonicByOne = true;
		for (int64 Expected = 1; Expected <= 200000; ++Expected)
		{
			Time += Step;
			bMonotonicByOne &= (FIRTiming::FrameIndex(Time, Rate) == Expected);
		}
		TestTrue(*FString::Printf(TEXT("accumulated steps advance by one at %.1f Hz"), Rate), bMonotonicByOne);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRClockStepTimeTest, "InfraredSensor.Clock.StepTime", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRClockStepTimeTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("step 0 is time 0"), FIRTiming::StepTime(0, 30.0), 0.0);
	TestEqual(TEXT("before the first step is time 0"), FIRTiming::StepTime(-1, 30.0), 0.0);
	TestEqual(TEXT("non-positive rate"), FIRTiming::StepTime(10, 0.0), 0.0);
	TestEqual(TEXT("30 steps at 30 Hz is one second"), FIRTiming::StepTime(30, 30.0), 1.0);

	// Over one hour of fixed steps the frame index of a sensor at the output rate equals the step
	// index exactly, and a sensor at a divisor of the output rate holds each frame for
	// OutputRate / SensorRate steps.
	struct FCase
	{
		double OutputRate;
		double SensorRate;
	};
	const FCase Cases[] = { { 30.0, 30.0 }, { 60.0, 60.0 }, { 60.0, 30.0 }, { 60.0, 15.0 }, { 30.0, 10.0 }, { 60.0, 20.0 } };
	for (const FCase& Case : Cases)
	{
		const int64 Steps = static_cast<int64>(3600.0 * Case.OutputRate);
		const int64 Ratio = static_cast<int64>(Case.OutputRate / Case.SensorRate);
		bool bExact = true;
		for (int64 Step = 0; Step <= Steps; ++Step)
		{
			bExact &= (FIRTiming::FrameIndex(FIRTiming::StepTime(Step, Case.OutputRate), Case.SensorRate) == Step / Ratio);
		}
		TestTrue(*FString::Printf(TEXT("one hour at %.0f Hz output, %.0f Hz sensor: frame index is step / %lld"), Case.OutputRate, Case.SensorRate, Ratio), bExact);
	}
	TestEqual(TEXT("one hour at 30 Hz is exact"), FIRTiming::StepTime(108000, 30.0), 3600.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRIntegrationBlockTest, "InfraredSensor.Integration.Blocks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRIntegrationBlockTest::RunTest(const FString& Parameters)
{
	const FIntPoint Detector(7, 5);
	for (int32 K = 1; K <= 4; ++K)
	{
		const FIntPoint Render = FIRSampling::RenderResolution(Detector, K);
		TArray<int32> Coverage;
		Coverage.Init(0, Render.X * Render.Y);
		bool bCentreInside = true;
		for (int32 Y = 0; Y < Detector.Y; ++Y)
		{
			for (int32 X = 0; X < Detector.X; ++X)
			{
				const FIntPoint Origin = FIRSampling::BlockOrigin(FIntPoint(X, Y), K);
				const FIntPoint Centre = FIRSampling::CenterSample(FIntPoint(X, Y), K);
				bCentreInside &= Centre.X >= Origin.X && Centre.X < Origin.X + K && Centre.Y >= Origin.Y && Centre.Y < Origin.Y + K;
				for (int32 J = 0; J < K; ++J)
				{
					for (int32 I = 0; I < K; ++I)
					{
						++Coverage[(Origin.Y + J) * Render.X + (Origin.X + I)];
					}
				}
			}
		}
		bool bExactlyOnce = true;
		for (int32 Hits : Coverage)
		{
			bExactlyOnce &= (Hits == 1);
		}
		TestTrue(*FString::Printf(TEXT("blocks tile the render target once at K=%d"), K), bExactlyOnce);
		TestTrue(*FString::Printf(TEXT("centre sample inside its block at K=%d"), K), bCentreInside);
		TestEqual(*FString::Printf(TEXT("weights sum to one at K=%d"), K), FIRSampling::SampleWeight(K) * K * K, 1.0f, 1.0e-6f);
	}
	TestEqual(TEXT("K below 1 counts as 1"), FIRSampling::RenderResolution(Detector, 0).X, Detector.X);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRParamsCapTest, "InfraredSensor.Params.RenderPixelCap", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRParamsCapTest::RunTest(const FString& Parameters)
{
	constexpr int64 Cap = 12000000;
	TestEqual(TEXT("H30T at K=4 drops to 3"), FIRSampling::CapSupersampleFactor(FIntPoint(1280, 1024), 4, Cap), 3);
	TestEqual(TEXT("H30T at K=2 is kept"), FIRSampling::CapSupersampleFactor(FIntPoint(1280, 1024), 2, Cap), 2);
	TestEqual(TEXT("Boson+ 640 at K=4 is kept"), FIRSampling::CapSupersampleFactor(FIntPoint(640, 512), 4, Cap), 4);
	TestEqual(TEXT("never below 1"), FIRSampling::CapSupersampleFactor(FIntPoint(8192, 8192), 4, Cap), 1);
	TestEqual(TEXT("requested K below 1"), FIRSampling::CapSupersampleFactor(FIntPoint(640, 512), 0, Cap), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRParamsClampTest, "InfraredSensor.Params.Clamp", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRParamsClampTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("in range unchanged"), FIRParamRange::ClampFinite(0.5f, 0.0f, 1.0f, 0.2f), 0.5f);
	TestEqual(TEXT("above range clamps"), FIRParamRange::ClampFinite(3.0f, 0.0f, 1.0f, 0.2f), 1.0f);
	TestEqual(TEXT("below range clamps"), FIRParamRange::ClampFinite(-3.0f, 0.0f, 1.0f, 0.2f), 0.0f);
	TestEqual(TEXT("NaN keeps the fallback"), FIRParamRange::ClampFinite(std::numeric_limits<float>::quiet_NaN(), 0.0f, 1.0f, 0.2f), 0.2f);
	TestEqual(TEXT("infinity keeps the fallback"), FIRParamRange::ClampFinite(std::numeric_limits<float>::infinity(), 0.0f, 1.0f, 0.2f), 0.2f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRGeometrySlantRangeTest, "InfraredSensor.Geometry.SlantRange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRGeometrySlantRangeTest::RunTest(const FString& Parameters)
{
	const FVector2f Tan90(1.0f, 0.8f); // 90 degree horizontal FOV, 5:4 aspect
	TestEqual(TEXT("centre pixel: range equals depth"), FIRGeometry::SlantRangeMeters(10000.0f, FVector2f(0.0f, 0.0f), Tan90), 100.0f, 1e-3f);
	TestEqual(TEXT("right edge at 90 degrees: depth * sqrt(2)"), FIRGeometry::SlantRangeMeters(10000.0f, FVector2f(1.0f, 0.0f), Tan90), 100.0f * FMath::Sqrt(2.0f), 1e-3f);
	TestEqual(TEXT("sign of the offset does not matter"), FIRGeometry::SlantRangeMeters(10000.0f, FVector2f(-0.5f, 0.7f), Tan90), FIRGeometry::SlantRangeMeters(10000.0f, FVector2f(0.5f, -0.7f), Tan90), 1e-4f);
	TestEqual(TEXT("sky depth clamps to the maximum"), FIRGeometry::SlantRangeMeters(1.0e9f, FVector2f(0.0f, 0.0f), Tan90), FIRGeometry::MaxRangeMeters);
	TestEqual(TEXT("negative depth clamps to zero"), FIRGeometry::SlantRangeMeters(-5.0f, FVector2f(0.0f, 0.0f), Tan90), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRGeometryEngineDepthTest, "InfraredSensor.Geometry.EngineDepth", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRGeometryEngineDepthTest::RunTest(const FString& Parameters)
{
	// The engine's decode for a reversed, infinite projection with near plane N:
	// 1 / (DeviceZ / N + epsilon), with DeviceZ = N / D.
	constexpr float NearCm = 10.0f;
	const auto EngineDepth = [&](float TrueDepthCm)
	{
		const float DeviceZ = NearCm / TrueDepthCm;
		return 1.0f / (DeviceZ / NearCm + FIRGeometry::EngineDepthEpsilon);
	};
	for (const float DepthCm : { 10.0f, 1000.0f, 200000.0f, 2000000.0f, 5900000.0f })
	{
		TestEqual(*FString::Printf(TEXT("%.0f cm round-trips"), DepthCm), FIRGeometry::SceneDepthFromEngine(EngineDepth(DepthCm)), DepthCm, DepthCm * 1.0e-5f);
	}
	TestTrue(TEXT("the decode is 2% short at 20 km, which the correction removes"), EngineDepth(2000000.0f) < 0.981f * 2000000.0f);
	const float MaxDepthCm = FIRGeometry::MaxRangeMeters * 100.0f;
	TestEqual(TEXT("sky (DeviceZ 0) reads the maximum depth"), FIRGeometry::SceneDepthFromEngine(1.0f / FIRGeometry::EngineDepthEpsilon), MaxDepthCm);
	TestEqual(TEXT("beyond the maximum reads the maximum"), FIRGeometry::SceneDepthFromEngine(EngineDepth(1.0e7f)), MaxDepthCm);
	TestEqual(TEXT("non-positive input reads the maximum"), FIRGeometry::SceneDepthFromEngine(0.0f), MaxDepthCm);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRDisplayValueTest, "InfraredSensor.Display.Mapping", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRDisplayValueTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("ambient reads mid-grey"), FIRDisplay::DisplayValue(0.0f, 60.0f, 1.0f, 0.0f, 0), 0.5f, 1e-6f);
	TestEqual(TEXT("+span/2 reads white"), FIRDisplay::DisplayValue(30.0f, 60.0f, 1.0f, 0.0f, 0), 1.0f, 1e-6f);
	TestEqual(TEXT("-span/2 reads black"), FIRDisplay::DisplayValue(-30.0f, 60.0f, 1.0f, 0.0f, 0), 0.0f, 1e-6f);
	TestEqual(TEXT("beyond the span saturates"), FIRDisplay::DisplayValue(500.0f, 60.0f, 1.0f, 0.0f, 0), 1.0f, 1e-6f);
	TestEqual(TEXT("black-hot inverts"), FIRDisplay::DisplayValue(15.0f, 60.0f, 1.0f, 0.0f, 1), 0.25f, 1e-6f);
	TestEqual(TEXT("level then gain: (0.75 - 0.25) * 2 = 1"), FIRDisplay::DisplayValue(15.0f, 60.0f, 2.0f, 0.25f, 0), 1.0f, 1e-6f);
	TestEqual(TEXT("level then gain: (0.5 - 0.25) * 2 = 0.5"), FIRDisplay::DisplayValue(0.0f, 60.0f, 2.0f, 0.25f, 0), 0.5f, 1e-6f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRDisplayNearestTest, "InfraredSensor.Display.NearestSample", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRDisplayNearestTest::RunTest(const FString& Parameters)
{
	const FVector2f Size(640.0f, 512.0f);
	const FVector2f First = FIRDisplay::NearestSampleUV(FVector2f(0.0f, 0.0f), Size);
	TestEqual(TEXT("UV 0 snaps to the first detector centre (x)"), First.X, 0.5f / 640.0f, 1e-7f);
	TestEqual(TEXT("UV 0 snaps to the first detector centre (y)"), First.Y, 0.5f / 512.0f, 1e-7f);
	const FVector2f Last = FIRDisplay::NearestSampleUV(FVector2f(1.0f, 1.0f), Size);
	TestEqual(TEXT("UV 1 stays in the last detector (x)"), Last.X, 639.5f / 640.0f, 1e-6f);
	TestEqual(TEXT("UV 1 stays in the last detector (y)"), Last.Y, 511.5f / 512.0f, 1e-6f);
	const FVector2f InsideA = FIRDisplay::NearestSampleUV(FVector2f(10.1f / 640.0f, 0.5f), Size);
	const FVector2f InsideB = FIRDisplay::NearestSampleUV(FVector2f(10.9f / 640.0f, 0.5f), Size);
	TestEqual(TEXT("points inside one detector share its centre"), InsideA.X, InsideB.X);
	TestEqual(TEXT("that centre is detector 10"), InsideA.X, 10.5f / 640.0f, 1e-6f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRStepTest, "InfraredSensor.Input.Steps", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRStepTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("step up multiplies"), FIRStep::Multiplicative(2.0f, 1.0f, 1.1f, 0.1f), 2.2f, 1e-5f);
	TestEqual(TEXT("step down divides"), FIRStep::Multiplicative(2.2f, -1.0f, 1.1f, 0.1f), 2.0f, 1e-5f);
	TestEqual(TEXT("no direction leaves the value"), FIRStep::Multiplicative(2.0f, 0.0f, 1.1f, 0.1f), 2.0f);
	TestEqual(TEXT("a value at zero steps up from the floor"), FIRStep::Multiplicative(0.0f, 1.0f, 2.0f, 0.01f), 0.02f, 1e-6f);
	TestEqual(TEXT("cycle forward"), FIRStep::Cycle(0, 3, 1), 1);
	TestEqual(TEXT("cycle wraps forward"), FIRStep::Cycle(2, 3, 1), 0);
	TestEqual(TEXT("cycle wraps backward"), FIRStep::Cycle(0, 3, -1), 2);
	TestEqual(TEXT("from no selection (-1) the first is next"), FIRStep::Cycle(-1, 3, 1), 0);
	TestEqual(TEXT("an empty set returns 0"), FIRStep::Cycle(1, 0, 1), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
