#include "IRRecordingSubsystem.h"
#include "InfraredSensorModule.h"
#include "IRDiskSink.h"
#include "IRFixedStepTimeStep.h"
#include "IRSensorComponent.h"
#include "IRSensorSettings.h"

#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"

bool UIRRecordingSubsystem::StartCapture(const FString& Label)
{
	if (IsCapturing())
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Capture: a session is already running in %s."), *ActiveSink->GetSessionFolder());
		return false;
	}

	TArray<UIRSensorComponent*> Sensors;
	for (TObjectIterator<UIRSensorComponent> It; It; ++It)
	{
		if (IsValid(*It) && It->GetWorld() == GetWorld() && !It->IsTemplate() && It->HasBegunPlay())
		{
			Sensors.Add(*It);
		}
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
	if (!Sink->Begin(Options, Sensors))
	{
		return false;
	}
	ActiveSink = Sink;
	return true;
}

FString UIRRecordingSubsystem::StopCapture()
{
	if (!ActiveSink)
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
	return ActiveSink && ActiveSink->IsRecording();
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
	// Play ended with a session running: finish its files.
	StopCapture();
	Super::Deinitialize();
}

bool UIRRecordingSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

namespace IRRecordingSubsystemPrivate
{
/** IR.Capture Start [Label] | Stop; with no argument, reports whether a capture is running. */
void HandleCaptureCommand(const TArray<FString>& Args, UWorld* World)
{
	UIRRecordingSubsystem* Recording = World ? World->GetSubsystem<UIRRecordingSubsystem>() : nullptr;
	if (!Recording)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Capture: recording runs during play (Play-in-Editor or a game)."));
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

FAutoConsoleCommandWithWorldAndArgs CaptureCommand(
	TEXT("IR.Capture"),
	TEXT("IR.Capture Start [Label] | Stop: record every IR sensor in the play world to disk (Saved/IRRecordings by default)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HandleCaptureCommand));
} // namespace IRRecordingSubsystemPrivate
