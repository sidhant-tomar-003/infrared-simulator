#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "IRBenchmarkSubsystem.generated.h"

class UIRSensorComponent;

/** Which sweep a run performs (docs/design.md section 10.3). */
enum class EIRBenchmarkMode : uint8
{
	/** Detector resolutions, each with the capture untrimmed and trimmed, at k = 1. */
	Resolution,
	/** Every sensor preset at every fidelity preset, trimmed. */
	Presets
};

/**
 * One benchmark configuration. In the resolution sweep Detector is set directly; in the preset
 * sweep it comes from the preset row when the configuration is applied.
 */
struct FIRBenchmarkConfig
{
	FName Preset;
	FIntPoint Detector = FIntPoint(640, 512);
	int32 SupersampleFactor = 1;
	bool bTrimmed = true;

	/** Filled when the configuration is applied: the factor after the render-pixel cap. */
	int32 EffectiveSupersampleFactor = 1;
};

/** Per-frame timings of one configuration, kept for the summary statistics. */
struct FIRBenchmarkSamples
{
	TArray<double> FrameMs;
	TArray<double> GameMs;
	TArray<double> RenderMs;
	TArray<double> GpuMs;
};

/**
 * Benchmark runner (docs/design.md section 10.3). Started during play from the console:
 * IR.Benchmark [MeasuredFrames] [WarmupFrames] runs the resolution sweep, and
 * IR.Benchmark Presets [MeasuredFrames] [WarmupFrames] the preset sweep. Each configuration is
 * applied to the first IR sensor (UIRSensorComponent) in the world, which then turns through
 * one full yaw revolution while per-frame timings are recorded after the warm-up frames.
 * Results go to Saved/IRBenchmarks/ as a per-frame CSV, a summary CSV (with texture memory per
 * configuration), and a text file describing the run. The sensor's settings and rotation are
 * restored at the end.
 */
UCLASS()
class INFRAREDSENSOR_API UIRBenchmarkSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Starts a sweep. Returns false when a sweep is already running, the world has no sensor, or (preset sweep) the preset table is missing. */
	bool StartBenchmark(EIRBenchmarkMode InMode, int32 InMeasuredFrames, int32 InWarmupFrames);

	bool IsRunning() const
	{
		return bRunning;
	}

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

protected:
	/** Benchmarks run only in play worlds (PIE or game), never in the editor world. */
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	void ApplyConfig(int32 Index);
	void RecordPreviousFrame();
	void FinishConfig();
	void FinishBenchmark(bool bCompleted);
	void WriteResults() const;

	TWeakObjectPtr<UIRSensorComponent> Sensor;
	EIRBenchmarkMode Mode = EIRBenchmarkMode::Resolution;
	TArray<FIRBenchmarkConfig> Configs;
	TArray<FIRBenchmarkSamples> Samples;
	TArray<FString> SummaryRows;

	int32 ConfigIndex = 0;
	int32 FrameInConfig = 0;
	int32 MeasuredFrames = 300;
	int32 WarmupFrames = 60;
	bool bRunning = false;

	// Sensor state restored at the end of a run.
	FName OriginalPreset;
	FIntPoint OriginalResolution = FIntPoint::ZeroValue;
	int32 OriginalSupersampleFactor = 1;
	float OriginalFrameRateHz = 30.0f;
	float OriginalNETD = 0.03f;
	float OriginalBaseFOV = 50.0f;
	bool bOriginalTrim = true;
	bool bOriginalRenderEveryTick = false;
	FRotator OriginalRotation = FRotator::ZeroRotator;
	float OriginalMaxFps = 0.0f;
	int32 OriginalVSync = 0;
	FString RunId;
};
