#include "IRBenchmarkSubsystem.h"

#include "IRFixedStepTimeStep.h"
#include "IRSensorComponent.h"
#include "IRSensorSettings.h"
#include "IRSensorTypes.h"
#include "InfraredSensorModule.h"

#include "CoreGlobals.h"
#include "DynamicRHI.h"
#include "Engine/DataTable.h"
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
#include "RHIStats.h"
#include "UnrealClient.h"

namespace
{
/**
 * Detector resolutions of the resolution sweep, at k = 1. Kept as in the checkpoint 2 baseline
 * so runs stay comparable; 2560x2048 has the render pixels of 1280x1024 at k = 2.
 */
const FIntPoint BenchmarkResolutions[] = {
	FIntPoint(640, 512),
	FIntPoint(1280, 1024),
	FIntPoint(2560, 2048),
};

/** Fidelity presets of the preset sweep (docs/design.md section 9.2). */
const EIRFidelity BenchmarkFidelities[] = { EIRFidelity::Preview, EIRFidelity::Standard, EIRFidelity::Reference };

/** Texture memory the RHI reports (streaming plus non-streaming, render targets included), in MB. */
double TextureMemoryMB()
{
	FTextureMemoryStats Stats;
	RHIGetTextureMemoryStats(Stats);
	return static_cast<double>(Stats.StreamingMemorySize + Stats.NonStreamingMemorySize) / (1024.0 * 1024.0);
}

/** Dedicated video memory of the adapter in MB, or -1 when the RHI does not know it. */
double DedicatedVideoMB()
{
	FTextureMemoryStats Stats;
	RHIGetTextureMemoryStats(Stats);
	return Stats.DedicatedVideoMemory < 0 ? -1.0 : static_cast<double>(Stats.DedicatedVideoMemory) / (1024.0 * 1024.0);
}

/** Fidelity name for a supersample factor, for the CSV. */
const TCHAR* FidelityName(int32 K)
{
	switch (FIRFidelity::FromSupersampleFactor(K))
	{
		case EIRFidelity::Preview:
			return TEXT("Preview");
		case EIRFidelity::Standard:
			return TEXT("Standard");
		case EIRFidelity::Reference:
			return TEXT("Reference");
		default:
			return TEXT("Custom");
	}
}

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
	// An optional leading "Presets" selects the preset sweep; the numbers follow it.
	const bool bPresets = Args.Num() > 0 && Args[0].Equals(TEXT("Presets"), ESearchCase::IgnoreCase);
	const int32 First = bPresets ? 1 : 0;
	const int32 Measured = Args.Num() > First ? FMath::Max(1, FCString::Atoi(*Args[First])) : 300;
	const int32 Warmup = Args.Num() > First + 1 ? FMath::Max(0, FCString::Atoi(*Args[First + 1])) : 60;
	Benchmark->StartBenchmark(bPresets ? EIRBenchmarkMode::Presets : EIRBenchmarkMode::Resolution, Measured, Warmup);
}

FAutoConsoleCommandWithWorldAndArgs GIRBenchmarkCommand(
	TEXT("IR.Benchmark"),
	TEXT("Runs an IR sensor benchmark sweep during play. Usage: IR.Benchmark [Presets] [MeasuredFrames=300] [WarmupFrames=60]. Without Presets: detector resolutions, untrimmed and trimmed. With Presets: every sensor preset at Preview, Standard, and Reference fidelity. Results: Saved/IRBenchmarks/."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&RunBenchmarkCommand));
} // namespace

bool UIRBenchmarkSubsystem::StartBenchmark(EIRBenchmarkMode InMode, int32 InMeasuredFrames, int32 InWarmupFrames)
{
	if (bRunning)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: a sweep is already running."));
		return false;
	}
	if (UIRFixedStepTimeStep::GetActive())
	{
		// Frame times come from the engine's delta time, which fixed-step time replaces with the
		// fixed interval, so every frame would read as exactly one interval.
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: fixed-step time is installed, so frame times would read as the fixed interval. Run IR.FixedStep 0 first."));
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

	Mode = InMode;
	Configs.Reset();
	if (Mode == EIRBenchmarkMode::Presets)
	{
		const UDataTable* Table = GetDefault<UIRSensorSettings>()->LoadSensorPresetTable();
		if (!Table || Table->GetRowNames().Num() == 0)
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Benchmark: the sensor preset table is missing or empty (Project Settings, Plugins, IR Sensor)."));
			return false;
		}
		for (const FName& Preset : Table->GetRowNames())
		{
			for (const EIRFidelity Fidelity : BenchmarkFidelities)
			{
				FIRBenchmarkConfig Config;
				Config.Preset = Preset;
				Config.SupersampleFactor = FIRFidelity::SupersampleFactor(Fidelity);
				Config.bTrimmed = true;
				Configs.Add(Config);
			}
		}
	}
	else
	{
		for (const FIntPoint& Resolution : BenchmarkResolutions)
		{
			for (const bool bTrimmed : { false, true })
			{
				FIRBenchmarkConfig Config;
				Config.Detector = Resolution;
				Config.bTrimmed = bTrimmed;
				Configs.Add(Config);
			}
		}
	}
	Samples.Reset();
	Samples.SetNum(Configs.Num());
	SummaryRows.Reset();

	OriginalPreset = Sensor->GetSensorPreset();
	OriginalResolution = Sensor->GetSensorResolution();
	OriginalSupersampleFactor = Sensor->GetSupersampleFactor();
	OriginalFrameRateHz = Sensor->GetFrameRateHz();
	OriginalNETD = Sensor->GetNETD();
	OriginalBaseFOV = Sensor->GetBaseFOV();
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
	UIRSensorComponent* Target = Sensor.Get();
	if (!Target)
	{
		return;
	}

	FIRBenchmarkConfig& Config = Configs[Index];
	if (!Config.Preset.IsNone())
	{
		Target->ApplySensorPreset(Config.Preset);
		Config.Detector = Target->GetSensorResolution();
	}
	else
	{
		Target->SetSensorResolution(Config.Detector);
	}
	Target->SetSupersampleFactor(Config.SupersampleFactor);
	Target->SetTrimCapture(Config.bTrimmed);
	Config.EffectiveSupersampleFactor = Target->GetEffectiveSupersampleFactor();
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
	const int32 K = Config.EffectiveSupersampleFactor;
	const double RenderMP = static_cast<double>(Config.Detector.X) * Config.Detector.Y * K * K / 1000000.0;

	// Sampled while this configuration's targets still exist; the differences between
	// configurations show what the sensor and its scene textures add.
	const double TextureMB = TextureMemoryMB();

	SummaryRows.Add(FString::Printf(TEXT("%d,%s,%s,%d,%d,%d,%d,%.2f,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.1f"),
		ConfigIndex, *Config.Preset.ToString(), FidelityName(Config.SupersampleFactor), Config.SupersampleFactor, K,
		Config.Detector.X, Config.Detector.Y, RenderMP, Config.bTrimmed ? 1 : 0, Data.GpuMs.Num(),
		MedianFrame, Percentile(Data.GameMs, 0.5), Percentile(Data.RenderMs, 0.5), MedianGpu, Percentile(Data.GpuMs, 0.95), TextureMB));
	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Benchmark: %s %dx%d k=%d %s: median frame %.2f ms, median GPU %.2f ms, textures %.0f MB"),
		Config.Preset.IsNone() ? TEXT("-") : *Config.Preset.ToString(), Config.Detector.X, Config.Detector.Y, K,
		Config.bTrimmed ? TEXT("trimmed") : TEXT("untrimmed"), MedianFrame, MedianGpu, TextureMB);
}

void UIRBenchmarkSubsystem::FinishBenchmark(bool bCompleted)
{
	bRunning = false;

	if (UIRSensorComponent* Target = Sensor.Get())
	{
		// The preset first (it sets several values and the preset name), then each value as it was.
		if (!OriginalPreset.IsNone())
		{
			Target->ApplySensorPreset(OriginalPreset);
		}
		Target->SetSensorResolution(OriginalResolution);
		Target->SetSupersampleFactor(OriginalSupersampleFactor);
		Target->SetFrameRateHz(OriginalFrameRateHz);
		Target->SetNETD(OriginalNETD);
		Target->SetBaseFOV(OriginalBaseFOV);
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

	FString Frames = TEXT("config,preset,k_effective,detector_x,detector_y,trimmed,frame,frame_ms,game_ms,render_ms,gpu_ms\n");
	for (int32 Index = 0; Index < Configs.Num(); ++Index)
	{
		const FIRBenchmarkConfig& Config = Configs[Index];
		const FIRBenchmarkSamples& Data = Samples[Index];
		for (int32 Frame = 0; Frame < Data.GpuMs.Num(); ++Frame)
		{
			Frames += FString::Printf(TEXT("%d,%s,%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f\n"),
				Index, *Config.Preset.ToString(), Config.EffectiveSupersampleFactor, Config.Detector.X, Config.Detector.Y,
				Config.bTrimmed ? 1 : 0, Frame, Data.FrameMs[Frame], Data.GameMs[Frame], Data.RenderMs[Frame], Data.GpuMs[Frame]);
		}
	}

	FString Summary = TEXT("config,preset,fidelity,k_requested,k_effective,detector_x,detector_y,render_mp,trimmed,frames,median_frame_ms,median_game_ms,median_render_ms,median_gpu_ms,p95_gpu_ms,texture_mb\n");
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
		TEXT("run=%s\nmode=%s\nengine=%s\nrhi=%s\nmap=%s\nviewport=%dx%d\nwarmup_frames=%d\nmeasured_frames=%d\nmax_render_megapixels=%.2f\ndedicated_video_mb=%.0f\npower_mode=record manually\n"),
		*RunId, Mode == EIRBenchmarkMode::Presets ? TEXT("presets") : TEXT("resolution"), *FEngineVersion::Current().ToString(),
		GDynamicRHI ? GDynamicRHI->GetName() : TEXT("unknown"), *GetWorld()->GetMapName(), ViewportSize.X, ViewportSize.Y,
		WarmupFrames, MeasuredFrames, GetDefault<UIRSensorSettings>()->MaxRenderMegapixels, DedicatedVideoMB());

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
