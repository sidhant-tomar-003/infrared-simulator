#include "IRBenchmarkSubsystem.h"

#include "IRSensorComponent.h"
#include "InfraredSensorModule.h"

#include "CoreGlobals.h"
#include "DynamicRHI.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "UObject/UObjectIterator.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "UnrealClient.h"

namespace
{
/**
     * Detector resolutions swept by the benchmark. 2560x2048 stands in for 1280x1024 at
     * supersample factor 2 until the supersampled pipeline exists (Phase 3, checkpoint 3).
     */
const FIntPoint BenchmarkResolutions[] = {
	FIntPoint(640, 512),
	FIntPoint(1280, 1024),
	FIntPoint(2560, 2048),
};

double CyclesToMs(uint32 Cycles)
{
	return FPlatformTime::ToMilliseconds(Cycles);
}

/** Value at a given fraction of the sorted samples (0.5 is the median). */
double Percentile(TArray<double> Values, double Fraction)
{
	if (Values.Num() == 0)
	{
		return 0.0;
	}
	Values.Sort();
	const int32 Index = FMath::Clamp(FMath::FloorToInt(Fraction * (Values.Num() - 1) + 0.5), 0, Values.Num() - 1);
	return Values[Index];
}

IConsoleVariable* FindCVar(const TCHAR* Name)
{
	return IConsoleManager::Get().FindConsoleVariable(Name);
}

void RunBenchmarkCommand(const TArray<FString>& Args, UWorld* World)
{
	UIRBenchmarkSubsystem* Benchmark = World ? World->GetSubsystem<UIRBenchmarkSubsystem>() : nullptr;
	if (!Benchmark)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark runs only during play (PIE or standalone game)."));
		return;
	}
	const int32 Measured = Args.Num() > 0 ? FMath::Max(1, FCString::Atoi(*Args[0])) : 300;
	const int32 Warmup = Args.Num() > 1 ? FMath::Max(0, FCString::Atoi(*Args[1])) : 60;
	Benchmark->StartBenchmark(Measured, Warmup);
}

FAutoConsoleCommandWithWorldAndArgs GIRBenchmarkCommand(
	TEXT("IR.Benchmark"),
	TEXT("Runs the IR sensor benchmark sweep during play. Usage: IR.Benchmark [MeasuredFrames=300] [WarmupFrames=60]. Results: Saved/IRBenchmarks/."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&RunBenchmarkCommand));
} // namespace

bool UIRBenchmarkSubsystem::StartBenchmark(int32 InMeasuredFrames, int32 InWarmupFrames)
{
	if (bRunning)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: a sweep is already running."));
		return false;
	}

	UIRSensorComponent* Found = nullptr;
	for (TObjectIterator<UIRSensorComponent> It; It; ++It)
	{
		if (IsValid(*It) && It->GetWorld() == GetWorld() && !It->IsTemplate())
		{
			Found = *It;
			break;
		}
	}
	if (!Found)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: no IR sensor in this world."));
		return false;
	}
	Sensor = Found;

	MeasuredFrames = FMath::Max(1, InMeasuredFrames);
	WarmupFrames = FMath::Max(0, InWarmupFrames);

	Configs.Reset();
	for (const FIntPoint& Resolution : BenchmarkResolutions)
	{
		Configs.Add({ Resolution, false });
		Configs.Add({ Resolution, true });
	}
	Samples.Reset();
	Samples.SetNum(Configs.Num());
	SummaryRows.Reset();

	OriginalResolution = Sensor->GetSensorResolution();
	bOriginalTrim = Sensor->IsCaptureTrimmed();
	OriginalRotation = Sensor->GetComponentRotation();
	bOriginalRenderEveryTick = Sensor->IsRenderingEveryTick();

	// The sensor normally renders only when its frame index advances (docs/design.md section
	// 5.1); the benchmark measures the capture, so it renders one on every engine frame.
	Sensor->SetRenderEveryTick(true);

	// Frame-rate caps would flatten frame times; GPU time is unaffected, but both are logged.
	if (IConsoleVariable* MaxFps = FindCVar(TEXT("t.MaxFPS")))
	{
		OriginalMaxFps = MaxFps->GetFloat();
		MaxFps->Set(0.0f, ECVF_SetByConsole);
	}
	if (IConsoleVariable* VSync = FindCVar(TEXT("r.VSync")))
	{
		OriginalVSync = VSync->GetInt();
		VSync->Set(0, ECVF_SetByConsole);
	}

	RunId = FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S"));
	bRunning = true;
	ApplyConfig(0);

	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Benchmark: %d configurations, %d warm-up and %d measured frames each."), Configs.Num(), WarmupFrames, MeasuredFrames);
	return true;
}

void UIRBenchmarkSubsystem::ApplyConfig(int32 Index)
{
	ConfigIndex = Index;
	FrameInConfig = 0;
	if (UIRSensorComponent* Target = Sensor.Get())
	{
		Target->SetSensorResolution(Configs[Index].Detector);
		Target->SetTrimCapture(Configs[Index].bTrimmed);
	}
}

void UIRBenchmarkSubsystem::Tick(float DeltaTime)
{
	if (!bRunning)
	{
		return;
	}

	UIRSensorComponent* Target = Sensor.Get();
	if (!Target)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: the sensor was destroyed; sweep aborted."));
		FinishBenchmark(false);
		return;
	}

	// Engine timings describe the previous frame. Frames after the warm-up belong to this
	// configuration; the warm-up also absorbs the few frames of GPU timing latency.
	const int32 FramesPerConfig = WarmupFrames + MeasuredFrames;
	if (FrameInConfig > WarmupFrames && FrameInConfig <= FramesPerConfig)
	{
		RecordPreviousFrame();
	}

	if (FrameInConfig > FramesPerConfig)
	{
		FinishConfig();
		if (ConfigIndex + 1 < Configs.Num())
		{
			ApplyConfig(ConfigIndex + 1);
		}
		else
		{
			FinishBenchmark(true);
			return;
		}
	}

	// One full yaw revolution per configuration, stepped per frame (not per second), so every
	// configuration renders the same sequence of views whatever its frame rate.
	const double Turn = static_cast<double>(FrameInConfig) / static_cast<double>(FramesPerConfig);
	Target->SetWorldRotation(OriginalRotation + FRotator(0.0, 360.0 * Turn, 0.0));
	++FrameInConfig;
}

void UIRBenchmarkSubsystem::RecordPreviousFrame()
{
	FIRBenchmarkSamples& Config = Samples[ConfigIndex];
	Config.FrameMs.Add(FApp::GetDeltaTime() * 1000.0);
	Config.GameMs.Add(CyclesToMs(GGameThreadTime));
	Config.RenderMs.Add(CyclesToMs(GRenderThreadTime));
	Config.GpuMs.Add(CyclesToMs(RHIGetGPUFrameCycles(0)));
}

void UIRBenchmarkSubsystem::FinishConfig()
{
	const FIRBenchmarkConfig& Config = Configs[ConfigIndex];
	const FIRBenchmarkSamples& Data = Samples[ConfigIndex];
	const double MedianFrame = Percentile(Data.FrameMs, 0.5);
	const double MedianGpu = Percentile(Data.GpuMs, 0.5);
	SummaryRows.Add(FString::Printf(TEXT("%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f"),
		ConfigIndex, Config.Detector.X, Config.Detector.Y, Config.bTrimmed ? 1 : 0, Data.GpuMs.Num(),
		MedianFrame, Percentile(Data.GameMs, 0.5), Percentile(Data.RenderMs, 0.5), MedianGpu, Percentile(Data.GpuMs, 0.95)));
	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Benchmark: %dx%d %s: median frame %.2f ms, median GPU %.2f ms"),
		Config.Detector.X, Config.Detector.Y, Config.bTrimmed ? TEXT("trimmed") : TEXT("untrimmed"), MedianFrame, MedianGpu);
}

void UIRBenchmarkSubsystem::FinishBenchmark(bool bCompleted)
{
	bRunning = false;

	if (UIRSensorComponent* Target = Sensor.Get())
	{
		Target->SetSensorResolution(OriginalResolution);
		Target->SetTrimCapture(bOriginalTrim);
		Target->SetWorldRotation(OriginalRotation);
		Target->SetRenderEveryTick(bOriginalRenderEveryTick);
	}
	if (IConsoleVariable* MaxFps = FindCVar(TEXT("t.MaxFPS")))
	{
		MaxFps->Set(OriginalMaxFps, ECVF_SetByConsole);
	}
	if (IConsoleVariable* VSync = FindCVar(TEXT("r.VSync")))
	{
		VSync->Set(OriginalVSync, ECVF_SetByConsole);
	}

	if (bCompleted)
	{
		WriteResults();
	}
}

void UIRBenchmarkSubsystem::WriteResults() const
{
	const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("IRBenchmarks"));
	const FString Base = FPaths::Combine(Dir, FString::Printf(TEXT("IRBenchmark_%s"), *RunId));

	FString Frames = TEXT("config,detector_x,detector_y,trimmed,frame,frame_ms,game_ms,render_ms,gpu_ms\n");
	for (int32 Index = 0; Index < Configs.Num(); ++Index)
	{
		const FIRBenchmarkConfig& Config = Configs[Index];
		const FIRBenchmarkSamples& Data = Samples[Index];
		for (int32 Frame = 0; Frame < Data.GpuMs.Num(); ++Frame)
		{
			Frames += FString::Printf(TEXT("%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f\n"),
				Index, Config.Detector.X, Config.Detector.Y, Config.bTrimmed ? 1 : 0, Frame,
				Data.FrameMs[Frame], Data.GameMs[Frame], Data.RenderMs[Frame], Data.GpuMs[Frame]);
		}
	}

	FString Summary = TEXT("config,detector_x,detector_y,trimmed,frames,median_frame_ms,median_game_ms,median_render_ms,median_gpu_ms,p95_gpu_ms\n");
	for (const FString& Row : SummaryRows)
	{
		Summary += Row + TEXT("\n");
	}

	FIntPoint ViewportSize = FIntPoint::ZeroValue;
	if (const UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
	{
		if (Viewport->Viewport)
		{
			ViewportSize = Viewport->Viewport->GetSizeXY();
		}
	}
	const FString Info = FString::Printf(
		TEXT("run=%s\nengine=%s\nrhi=%s\nmap=%s\nviewport=%dx%d\nwarmup_frames=%d\nmeasured_frames=%d\npower_mode=record manually\n"),
		*RunId, *FEngineVersion::Current().ToString(), GDynamicRHI ? GDynamicRHI->GetName() : TEXT("unknown"),
		*GetWorld()->GetMapName(), ViewportSize.X, ViewportSize.Y, WarmupFrames, MeasuredFrames);

	FFileHelper::SaveStringToFile(Frames, *(Base + TEXT("_frames.csv")));
	FFileHelper::SaveStringToFile(Summary, *(Base + TEXT("_summary.csv")));
	FFileHelper::SaveStringToFile(Info, *(Base + TEXT("_info.txt")));
	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Benchmark: results written to %s_*"), *Base);
}

TStatId UIRBenchmarkSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UIRBenchmarkSubsystem, STATGROUP_Tickables);
}

void UIRBenchmarkSubsystem::Deinitialize()
{
	if (bRunning)
	{
		FinishBenchmark(false);
	}
	Super::Deinitialize();
}

bool UIRBenchmarkSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}
