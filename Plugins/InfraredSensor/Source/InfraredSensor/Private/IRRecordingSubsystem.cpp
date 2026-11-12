#include "IRRecordingSubsystem.h"
#include "InfraredSensorModule.h"
#include "IRBenchmarkSubsystem.h"
#include "IRDiskSink.h"
#include "IREncoding.h"
#include "IRFixedStepTimeStep.h"
#include "IRSensorComponent.h"
#include "IRSensorSettings.h"

#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "LevelSequence.h"
#include "LevelSequenceActor.h"
#include "LevelSequencePlayer.h"
#include "Misc/PackageName.h"
#include "MovieSceneSequencePlaybackSettings.h"
#include "UObject/UObjectIterator.h"

namespace IRRecordingSubsystemPrivate
{
/** Tolerance when converting a sequence's duration to whole output frames, in frames. */
constexpr double FrameCountTolerance = 1.0e-6;

FString FidelityName(EIRFidelity Fidelity)
{
	return StaticEnum<EIRFidelity>()->GetNameStringByValue(static_cast<int64>(Fidelity));
}

/** Stops a player the recording will not use (removing what it spawned) and destroys its actor. */
void DiscardPlayer(ULevelSequencePlayer* Player, ALevelSequenceActor* Actor)
{
	if (Player)
	{
		Player->Stop();
	}
	if (Actor)
	{
		Actor->Destroy();
	}
}
} // namespace IRRecordingSubsystemPrivate

TArray<UIRSensorComponent*> UIRRecordingSubsystem::GatherSensors() const
{
	TArray<UIRSensorComponent*> Sensors;
	for (TObjectIterator<UIRSensorComponent> It; It; ++It)
	{
		if (IsValid(*It) && It->GetWorld() == GetWorld() && !It->IsTemplate() && It->HasBegunPlay())
		{
			Sensors.Add(*It);
		}
	}
	return Sensors;
}

bool UIRRecordingSubsystem::StartRecording(const FIRRecordOptions& Options)
{
	UWorld* World = GetWorld();
	if (IsRecording() || IsCapturing())
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: a recording or capture is already running in this world."));
		return false;
	}
	if (!World || !World->HasBegunPlay())
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: recording runs during play (Play-in-Editor or a game)."));
		return false;
	}
	const UIRBenchmarkSubsystem* Benchmark = World->GetSubsystem<UIRBenchmarkSubsystem>();
	if (Benchmark && Benchmark->IsRunning())
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: the benchmark is running; record after it ends."));
		return false;
	}

	// The sequence plays from a player the recorder owns, which never advances on its own: each
	// step sets its time explicitly. It is placed on its first frame before the sensors are
	// gathered, so sensors the sequence spawns (Take Recorder records actors as spawnables by
	// default) are recorded too.
	ALevelSequenceActor* NewSequenceActor = nullptr;
	ULevelSequencePlayer* NewPlayer = nullptr;
	if (Options.Sequence)
	{
		NewPlayer = ULevelSequencePlayer::CreateLevelSequencePlayer(World, Options.Sequence, FMovieSceneSequencePlaybackSettings(), NewSequenceActor);
		if (!NewPlayer)
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: no player could be created for %s."), *Options.Sequence->GetPathName());
			return false;
		}
		NewPlayer->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(NewPlayer->GetStartTime().Time, EUpdatePositionMethod::Jump));
	}

	const TArray<UIRSensorComponent*> Sensors = GatherSensors();
	if (Sensors.Num() == 0)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: no IR sensor in this world has begun play; nothing to record."));
		IRRecordingSubsystemPrivate::DiscardPlayer(NewPlayer, NewSequenceActor);
		return false;
	}

	// Output rate: as asked, or the fastest sensor's, so every sensor frame falls on a step.
	double FastestHz = 0.0;
	for (const UIRSensorComponent* Sensor : Sensors)
	{
		FastestHz = FMath::Max(FastestHz, static_cast<double>(FMath::Clamp(Sensor->GetFrameRateHz(), UIRSensorComponent::MinFrameRateHz, UIRSensorComponent::MaxFrameRateHz)));
	}
	const double RateHz = FMath::Clamp(Options.RateHz > 0.0f ? static_cast<double>(Options.RateHz) : FastestHz, UIRFixedStepTimeStep::MinRateHz, UIRFixedStepTimeStep::MaxRateHz);
	if (RateHz < FastestHz * (1.0 - 1.0e-6))
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: output rate %.3f Hz is below the fastest sensor's %.3f Hz; that sensor skips frames."), RateHz, FastestHz);
	}

	int64 Frames = FMath::Max(1, Options.FrameCount);
	if (NewPlayer)
	{
		const double DurationSeconds = NewPlayer->GetDuration().AsSeconds();
		Frames = FMath::FloorToInt64(DurationSeconds * RateHz + IRRecordingSubsystemPrivate::FrameCountTolerance);
		if (Frames < 1)
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: %s lasts %.3f s, shorter than one frame at %.3f Hz."), *Options.Sequence->GetPathName(), DurationSeconds, RateHz);
			IRRecordingSubsystemPrivate::DiscardPlayer(NewPlayer, NewSequenceActor);
			return false;
		}
	}

	UIRFixedStepTimeStep* TimeStep = UIRFixedStepTimeStep::Install(RateHz);
	if (!TimeStep)
	{
		IRRecordingSubsystemPrivate::DiscardPlayer(NewPlayer, NewSequenceActor);
		return false;
	}
	// The recorder counts the steps: one per tick of this world's actors (OnWorldPreActorTick).
	TimeStep->SetManualStepping(true);

	// From here on the recording owns the state it changes, and FinishRecording restores it.
	RecordTimeStep = TimeStep;
	RecordRateHz = TimeStep->GetRateHz();
	TotalFrames = Frames;
	WarmupFramesLeft = Options.WarmupFrames >= 0 ? Options.WarmupFrames : FMath::Max(0, GetDefault<UIRSensorSettings>()->WarmupFrames);
	RecordSequence = Options.Sequence;
	SequenceActor = NewSequenceActor;
	SequencePlayer = NewPlayer;
	RecordSource = Options.Sequence ? Options.Sequence->GetPathName() : FString();
	RecordLabel = !Options.Label.IsEmpty() ? Options.Label : (Options.Sequence ? Options.Sequence->GetName() : FString(TEXT("Record")));
	RecordOutputRoot = Options.OutputRoot;
	bRecordEncode = Options.bEncode;

	RecordSensors.Reset();
	SavedSupersampleFactors.Reset();
	for (UIRSensorComponent* Sensor : Sensors)
	{
		RecordSensors.Add(Sensor);
		SavedSupersampleFactors.Add(Sensor->GetSupersampleFactor());
		if (Options.Fidelity != EIRFidelity::Custom)
		{
			Sensor->SetFidelity(Options.Fidelity);
		}
	}

	SavedDisableWorldRendering.Reset();
	if (!Options.bBeautyView)
	{
		if (UGameViewportClient* Viewport = World->GetGameViewport())
		{
			SavedDisableWorldRendering = Viewport->bDisableWorldRendering != 0;
			Viewport->bDisableWorldRendering = true;
		}
	}

	if (SequencePlayer)
	{
		SequenceStart = SequencePlayer->GetStartTime().Time;
		SequenceRate = SequencePlayer->GetFrameRate();
		// Warm-up runs on the sequence's first frame.
		SetSequenceStep(0);
	}

	Phase = EIRRecordPhase::WarmUp;
	PreActorTickHandle = FWorldDelegates::OnWorldPreActorTick.AddUObject(this, &UIRRecordingSubsystem::OnWorldPreActorTick);

	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Record: %s, %lld frames at %.3f Hz after %d warm-up frames; %d sensors, fidelity %s, beauty view %s."),
		RecordSource.IsEmpty() ? *RecordLabel : *RecordSource, TotalFrames, RecordRateHz, WarmupFramesLeft, RecordSensors.Num(),
		*IRRecordingSubsystemPrivate::FidelityName(Options.Fidelity), Options.bBeautyView ? TEXT("on") : TEXT("off"));
	return true;
}

void UIRRecordingSubsystem::OnWorldPreActorTick(UWorld* World, ELevelTick TickType, float DeltaSeconds)
{
	if (World != GetWorld() || Phase == EIRRecordPhase::Idle)
	{
		return;
	}
	if (!RecordTimeStep || UIRFixedStepTimeStep::GetActive() != RecordTimeStep)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: fixed-step time was replaced or removed during the recording; stopping."));
		FinishRecording(false);
		return;
	}
	// One step per tick of this world's actors. Counted here rather than per engine frame, so a
	// frame in which the world does not tick its actors (paused, for example) does not consume a
	// step that no sensor renders.
	RecordTimeStep->AdvanceStep();

	if (Phase == EIRRecordPhase::WarmUp)
	{
		if (WarmupFramesLeft > 0)
		{
			--WarmupFramesLeft;
			return;
		}
		if (!BeginWriting())
		{
			FinishRecording(false);
			return;
		}
	}

	// The sensors render this step later in the frame (they tick after the actors).
	const int64 Step = RecordTimeStep->GetStepIndex();

	if (Step >= TotalFrames)
	{
		FinishRecording(true);
		return;
	}
	SetSequenceStep(Step);
}

bool UIRRecordingSubsystem::BeginWriting()
{
	// This frame is step 0 of the recording, whatever ran before it.
	RecordTimeStep->RestartAtZero();

	TArray<UIRSensorComponent*> Sensors;
	for (const TWeakObjectPtr<UIRSensorComponent>& Weak : RecordSensors)
	{
		if (UIRSensorComponent* Sensor = Weak.Get())
		{
			Sensor->ResetFrameCadence();
			Sensors.Add(Sensor);
		}
	}

	const UIRSensorSettings* Settings = GetDefault<UIRSensorSettings>();
	FIRDiskSinkOptions SinkOptions;
	SinkOptions.Label = RecordLabel;
	SinkOptions.Source = RecordSource;
	SinkOptions.OutputRoot = RecordOutputRoot;
	SinkOptions.Mode = EIRRecordingMode::FixedStep;
	SinkOptions.OutputRateHz = RecordRateHz;
	SinkOptions.bRadiometric = Settings->bWriteRadiometric;
	SinkOptions.FramesInFlight = Settings->FramesInFlight;

	UIRDiskSink* Sink = NewObject<UIRDiskSink>(this);
	if (!Sink->Begin(SinkOptions, Sensors))
	{
		return false;
	}
	ActiveSink = Sink;
	Phase = EIRRecordPhase::Writing;
	return true;
}

void UIRRecordingSubsystem::SetSequenceStep(int64 Step)
{
	if (!SequencePlayer)
	{
		return;
	}
	// Step n is at n / rate seconds from the start of the playback range. The first position is
	// a jump; later ones play from the previous step, so event keys in between fire.
	const FFrameTime Position = SequenceStart + SequenceRate.AsFrameTime(static_cast<double>(Step) / RecordRateHz);
	const EUpdatePositionMethod Method = Step == 0 ? EUpdatePositionMethod::Jump : EUpdatePositionMethod::Play;
	SequencePlayer->SetPlaybackPosition(FMovieSceneSequencePlaybackParams(Position, Method));
}

void UIRRecordingSubsystem::FinishRecording(bool bComplete)
{
	if (Phase == EIRRecordPhase::Idle)
	{
		return;
	}
	Phase = EIRRecordPhase::Idle;
	FWorldDelegates::OnWorldPreActorTick.Remove(PreActorTickHandle);
	PreActorTickHandle.Reset();

	// Files first, while the frames in flight can still be read back.
	LastRecordingFolder.Reset();
	LastRecordingSummary = FIRRecordingSummary();
	if (ActiveSink)
	{
		ActiveSink->End(bComplete ? TEXT("complete") : TEXT("stopped"));
		LastRecordingFolder = ActiveSink->GetSessionFolder();
		LastRecordingSummary = ActiveSink->GetSummary();
		ActiveSink = nullptr;
	}

	if (RecordTimeStep)
	{
		RecordTimeStep->SetManualStepping(false);
		RecordTimeStep->Uninstall();
		RecordTimeStep = nullptr;
	}

	for (int32 Index = 0; Index < RecordSensors.Num(); ++Index)
	{
		UIRSensorComponent* Sensor = RecordSensors[Index].Get();
		if (Sensor && SavedSupersampleFactors.IsValidIndex(Index) && Sensor->GetSupersampleFactor() != SavedSupersampleFactors[Index])
		{
			Sensor->SetSupersampleFactor(SavedSupersampleFactors[Index]);
		}
	}
	RecordSensors.Reset();
	SavedSupersampleFactors.Reset();

	UWorld* World = GetWorld();
	if (SavedDisableWorldRendering.IsSet())
	{
		if (UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr)
		{
			Viewport->bDisableWorldRendering = SavedDisableWorldRendering.GetValue();
		}
		SavedDisableWorldRendering.Reset();
	}

	// The sequence's actors keep their last evaluated state.
	if (SequencePlayer && World && !World->bIsTearingDown)
	{
		SequencePlayer->StopAtCurrentTime();
	}
	if (SequenceActor && World && !World->bIsTearingDown)
	{
		SequenceActor->Destroy();
	}
	SequencePlayer = nullptr;
	SequenceActor = nullptr;
	RecordSequence = nullptr;

	UE_LOG(LogInfraredSensor, Display, TEXT("IR.Record: %s%s%s"), bComplete ? TEXT("complete") : TEXT("stopped"), LastRecordingFolder.IsEmpty() ? TEXT("; nothing written") : TEXT(", in "), *LastRecordingFolder);
	// Encoding runs in the background and adds its outcome to the manifest when done.
	int64 FramesWritten = 0;
	for (const FIRSensorRecordingSummary& Sensor : LastRecordingSummary.Sensors)
	{
		FramesWritten += Sensor.FramesWritten;
	}
	if (bRecordEncode && FramesWritten > 0)
	{
		FIREncoding::EncodeSessionAsync(LastRecordingFolder);
	}
	OnRecordingFinished.Broadcast(LastRecordingFolder, bComplete);
}

FString UIRRecordingSubsystem::StopRecording()
{
	if (!IsRecording())
	{
		return FString();
	}
	FinishRecording(false);
	return LastRecordingFolder;
}

bool UIRRecordingSubsystem::IsRecording() const
{
	return Phase != EIRRecordPhase::Idle;
}

bool UIRRecordingSubsystem::StartCapture(const FString& Label)
{
	if (IsRecording() || IsCapturing())
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Capture: a recording or capture is already running in this world."));
		return false;
	}

	const UIRSensorSettings* Settings = GetDefault<UIRSensorSettings>();
	const UIRFixedStepTimeStep* FixedStep = UIRFixedStepTimeStep::GetActive();
	FIRDiskSinkOptions Options;
	Options.Label = Label.IsEmpty() ? FString(TEXT("Capture")) : Label;
	Options.Mode = FixedStep ? EIRRecordingMode::FixedStep : EIRRecordingMode::Live;
	Options.OutputRateHz = FixedStep ? FixedStep->GetRateHz() : 0.0;
	Options.bRadiometric = Settings->bWriteRadiometric;
	Options.FramesInFlight = Settings->FramesInFlight;

	UIRDiskSink* Sink = NewObject<UIRDiskSink>(this);
	if (!Sink->Begin(Options, GatherSensors()))
	{
		return false;
	}
	ActiveSink = Sink;
	return true;
}

FString UIRRecordingSubsystem::StopCapture()
{
	if (!IsCapturing())
	{
		return FString();
	}
	UIRDiskSink* Sink = ActiveSink;
	ActiveSink = nullptr;
	Sink->End();
	return Sink->GetSessionFolder();
}

bool UIRRecordingSubsystem::IsCapturing() const
{
	return !IsRecording() && ActiveSink && ActiveSink->IsRecording();
}

void UIRRecordingSubsystem::Tick(float DeltaTime)
{
	if (ActiveSink)
	{
		ActiveSink->Tick();
	}
}

TStatId UIRRecordingSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UIRRecordingSubsystem, STATGROUP_Tickables);
}

void UIRRecordingSubsystem::Deinitialize()
{
	// Play ended with a session running: finish its files and restore what the recording changed.
	StopRecording();
	StopCapture();
	Super::Deinitialize();
}

bool UIRRecordingSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

namespace IRRecordingSubsystemPrivate
{
UIRRecordingSubsystem* FindRecording(UWorld* World, const TCHAR* Command)
{
	UIRRecordingSubsystem* Recording = World ? World->GetSubsystem<UIRRecordingSubsystem>() : nullptr;
	if (!Recording)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: recording runs during play (Play-in-Editor or a game)."), Command);
	}
	return Recording;
}

/** IR.Capture Start [Label] | Stop; with no argument, reports whether a capture is running. */
void HandleCaptureCommand(const TArray<FString>& Args, UWorld* World)
{
	UIRRecordingSubsystem* Recording = FindRecording(World, TEXT("IR.Capture"));
	if (!Recording)
	{
		return;
	}
	const FString Verb = Args.Num() > 0 ? Args[0] : FString();
	if (Verb.Equals(TEXT("Start"), ESearchCase::IgnoreCase))
	{
		Recording->StartCapture(Args.Num() > 1 ? Args[1] : FString());
	}
	else if (Verb.Equals(TEXT("Stop"), ESearchCase::IgnoreCase))
	{
		if (Recording->StopCapture().IsEmpty())
		{
			UE_LOG(LogInfraredSensor, Display, TEXT("IR.Capture: no capture is running."));
		}
	}
	else if (Recording->IsCapturing())
	{
		UE_LOG(LogInfraredSensor, Display, TEXT("IR.Capture: recording to %s."), *Recording->GetActiveSink()->GetSessionFolder());
	}
	else
	{
		UE_LOG(LogInfraredSensor, Display, TEXT("IR.Capture: no capture is running. Usage: IR.Capture Start [Label] | Stop"));
	}
}

/**
 * Loads a level sequence from an object path (/Game/Cinematics/LS_Flight.LS_Flight), a package
 * path (/Game/Cinematics/LS_Flight), or a reference copied from the Content Browser
 * (/Script/LevelSequence.LevelSequence'/Game/Cinematics/LS_Flight.LS_Flight').
 */
ULevelSequence* LoadSequence(const FString& Text)
{
	FString Path = FPackageName::ExportTextPathToObjectPath(Text.TrimQuotes());
	if (!Path.Contains(TEXT(".")))
	{
		Path += TEXT(".") + FPackageName::GetShortName(Path);
	}
	return LoadObject<ULevelSequence>(nullptr, *Path);
}

constexpr const TCHAR* RecordUsage = TEXT("IR.Record [<Sequence>] [Frames=N] [Rate=Hz] [Fidelity=Preview|Standard|Reference|Custom] [BeautyView=0|1] [Warmup=N] [Label=Name] [Encode=0|1] | Stop");

/** IR.Record: starts a render-mode recording, IR.Record Stop ends one early, no argument reports. */
void HandleRecordCommand(const TArray<FString>& Args, UWorld* World)
{
	UIRRecordingSubsystem* Recording = FindRecording(World, TEXT("IR.Record"));
	if (!Recording)
	{
		return;
	}
	if (Args.Num() == 0)
	{
		UE_LOG(LogInfraredSensor, Display, TEXT("IR.Record: %s. Usage: %s"), Recording->IsRecording() ? TEXT("recording") : TEXT("not recording"), RecordUsage);
		return;
	}
	if (Args.Num() == 1 && Args[0].Equals(TEXT("Stop"), ESearchCase::IgnoreCase))
	{
		if (!Recording->IsRecording())
		{
			UE_LOG(LogInfraredSensor, Display, TEXT("IR.Record: no recording is running."));
		}
		Recording->StopRecording();
		return;
	}

	FIRRecordOptions Options;
	for (const FString& Arg : Args)
	{
		FString Key;
		FString Value;
		if (!Arg.Split(TEXT("="), &Key, &Value))
		{
			if (Options.Sequence)
			{
				UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: more than one sequence given (%s). Usage: %s"), *Arg, RecordUsage);
				return;
			}
			Options.Sequence = LoadSequence(Arg);
			if (!Options.Sequence)
			{
				UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: no level sequence at %s."), *Arg);
				return;
			}
		}
		else if (Key.Equals(TEXT("Frames"), ESearchCase::IgnoreCase))
		{
			Options.FrameCount = FCString::Atoi(*Value);
		}
		else if (Key.Equals(TEXT("Rate"), ESearchCase::IgnoreCase))
		{
			Options.RateHz = FCString::Atof(*Value);
		}
		else if (Key.Equals(TEXT("Warmup"), ESearchCase::IgnoreCase))
		{
			Options.WarmupFrames = FMath::Max(0, FCString::Atoi(*Value));
		}
		else if (Key.Equals(TEXT("BeautyView"), ESearchCase::IgnoreCase))
		{
			Options.bBeautyView = FCString::Atoi(*Value) != 0;
		}
		else if (Key.Equals(TEXT("Encode"), ESearchCase::IgnoreCase))
		{
			Options.bEncode = FCString::Atoi(*Value) != 0;
		}
		else if (Key.Equals(TEXT("Label"), ESearchCase::IgnoreCase))
		{
			Options.Label = Value;
		}
		else if (Key.Equals(TEXT("Fidelity"), ESearchCase::IgnoreCase))
		{
			const int64 Fidelity = StaticEnum<EIRFidelity>()->GetValueByNameString(Value);
			if (Fidelity == INDEX_NONE)
			{
				UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: unknown fidelity %s (Preview, Standard, Reference, or Custom)."), *Value);
				return;
			}
			Options.Fidelity = static_cast<EIRFidelity>(Fidelity);
		}
		else
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Record: unknown option %s. Usage: %s"), *Arg, RecordUsage);
			return;
		}
	}
	Recording->StartRecording(Options);
}

FAutoConsoleCommandWithWorldAndArgs CaptureCommand(
	TEXT("IR.Capture"),
	TEXT("IR.Capture Start [Label] | Stop: record every IR sensor in the play world to disk on the current clock (Saved/IRRecordings by default)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleCaptureCommand));

FAutoConsoleCommandWithWorldAndArgs RecordCommand(
	TEXT("IR.Record"),
	TEXT("IR.Record [<Sequence>] [Frames=N] [Rate=Hz] [Fidelity=...] [BeautyView=0|1] [Warmup=N] [Label=Name] [Encode=0|1] | Stop: render every IR sensor in the play world to disk in fixed-step time, driven by a level sequence or for N frames, then encode the display sequences."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleRecordCommand));
} // namespace IRRecordingSubsystemPrivate
