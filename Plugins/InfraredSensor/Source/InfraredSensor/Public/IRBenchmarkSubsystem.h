#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "IRBenchmarkSubsystem.generated.h"

class UIRSensorComponent;

/** One benchmark configuration: a detector resolution with the capture trimmed or untrimmed. */
struct FIRBenchmarkConfig
{
	FIntPoint Detector = FIntPoint(640, 512);
	bool bTrimmed = true;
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
 * Benchmark runner (docs/design.md section 10.3). Started during play with the console
 * command IR.Benchmark [MeasuredFrames] [WarmupFrames]. For each configuration it applies the
 * detector resolution and capture trim to the first IR sensor (UIRSensorComponent) in the world, turns the
 * sensor through one full yaw revolution, discards the warm-up frames, and records per-frame
 * timings. Results go to Saved/IRBenchmarks/ as a per-frame CSV, a summary CSV, and a text
 * file describing the run. The sensor's resolution, trim, and rotation are restored at the end.
 */
UCLASS()
class INFRAREDSENSOR_API UIRBenchmarkSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Starts a sweep. Returns false when a sweep is already running or the world has no sensor. */
	bool StartBenchmark(int32 InMeasuredFrames, int32 InWarmupFrames);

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
	TArray<FIRBenchmarkConfig> Configs;
	TArray<FIRBenchmarkSamples> Samples;
	TArray<FString> SummaryRows;

	int32 ConfigIndex = 0;
	int32 FrameInConfig = 0;
	int32 MeasuredFrames = 300;
	int32 WarmupFrames = 60;
	bool bRunning = false;

	FIntPoint OriginalResolution = FIntPoint::ZeroValue;
	bool bOriginalTrim = true;
	bool bOriginalRenderEveryTick = false;
	FRotator OriginalRotation = FRotator::ZeroRotator;
	float OriginalMaxFps = 0.0f;
	int32 OriginalVSync = 0;
	FString RunId;
};
