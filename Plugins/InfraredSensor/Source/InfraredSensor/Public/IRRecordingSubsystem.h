#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h" // ELevelTick
#include "IRRecordingFormat.h"      // FIRRecordingSummary
#include "IRSensorTypes.h"          // EIRFidelity
#include "Misc/FrameRate.h"
#include "Misc/FrameTime.h"
#include "Subsystems/WorldSubsystem.h"
#include "IRRecordingSubsystem.generated.h"

class ALevelSequenceActor;
class UIRDiskSink;
class UIRFixedStepTimeStep;
class UIRSensorComponent;
class ULevelSequence;
class ULevelSequencePlayer;

/** Options of a render-mode recording (docs/design.md section 6.2). */
USTRUCT(BlueprintType)
struct INFRAREDSENSOR_API FIRRecordOptions
{
	GENERATED_BODY()

	/**
	 * Sequence that drives the recording, from the first frame of its playback range to the
	 * last. Null records FrameCount frames of whatever the world does on its own.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	TObjectPtr<ULevelSequence> Sequence;

	/** Frames to record without a sequence. Ignored with one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording", meta = (ClampMin = "1"))
	int32 FrameCount = 300;

	/** Output rate in hertz; 0 uses the highest frame rate among the recorded sensors. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording", meta = (ClampMin = "0", ClampMax = "240"))
	float RateHz = 0.0f;

	/** Frames run before the first written frame; -1 uses the WarmupFrames setting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording", meta = (ClampMin = "-1", ClampMax = "600"))
	int32 WarmupFrames = -1;

	/** Fidelity applied to every recorded sensor for the recording; Custom keeps each sensor's supersample factor. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	EIRFidelity Fidelity = EIRFidelity::Custom;

	/** Keep rendering the game view during the recording. Off leaves the GPU to the sensors. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	bool bBeautyView = true;

	/** Session folder suffix; empty uses the sequence's name, or "Record" without a sequence. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	FString Label;

	/** Folder that receives the session folder; empty uses the OutputRoot setting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	FString OutputRoot;

	/**
	 * Encode each sensor's display sequence to video when the recording ends, in the background,
	 * with the encoding settings (docs/design.md section 6.5). Nothing is encoded when the
	 * EncodePreset setting is Off.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor|Recording")
	bool bEncode = true;
};

/** Phase of a render-mode recording. */
enum class EIRRecordPhase : uint8
{
	Idle,
	/** Fixed-step frames run, nothing is written. */
	WarmUp,
	/** One frame written per step. */
	Writing
};

/**
 * Recording in a play world (docs/design.md section 6). Owns the disk sink of the running
 * session and ticks it.
 *
 * - Render mode (StartRecording, IR.Record): installs fixed-step time at the output rate,
 *   applies a fidelity preset, optionally stops the game view rendering, runs warm-up frames,
 *   then restarts simulation time at 0 and records one frame per step, setting the sequence
 *   (if any) to each step's time before the world ticks. A step is a tick of this world's
 *   actors, counted by the recorder, so frames in which the world does not tick (the game
 *   paused) delay the recording rather than skip frames. At the end it restores the time step
 *   and settings and completes the files. The same sequence, presets, and seeds give the same
 *   frames (NFR-7).
 * - Live capture (StartCapture, IR.Capture, FR-37): records every sensor on the current clock
 *   until stopped. Under the realtime clock frames may drop (counted in the manifest); with
 *   fixed-step time installed (IR.FixedStep) every frame is written.
 *
 * One session at a time per world.
 */
UCLASS()
class INFRAREDSENSOR_API UIRRecordingSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Raised when a render-mode recording ends: its session folder (empty when nothing was written) and whether it ran to its end. */
	DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnIRRecordingFinished, const FString&, SessionFolder, bool, bComplete);

	UPROPERTY(BlueprintAssignable, Category = "IR Sensor|Recording")
	FOnIRRecordingFinished OnRecordingFinished;

	/**
	 * Starts a render-mode recording of every sensor in this world. Returns false, and changes
	 * nothing, when a session or the benchmark is running, no sensor can be recorded, or the
	 * sequence cannot be played. The recording runs over the following frames; OnRecordingFinished
	 * reports its end.
	 */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	bool StartRecording(const FIRRecordOptions& Options);

	/** Stops a render-mode recording early, keeping the frames written so far (manifest status "stopped"). Returns the session folder, or empty when none was written. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	FString StopRecording();

	/** Whether a render-mode recording is running (warming up or writing). */
	UFUNCTION(BlueprintPure, Category = "IR Sensor|Recording")
	bool IsRecording() const;

	/** Starts recording every sensor in this world on the current clock. False when a session is running or no sensor can be recorded. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	bool StartCapture(const FString& Label);

	/** Ends the running live capture, writing every frame still in flight. Returns the session folder, or empty when none was running. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor|Recording")
	FString StopCapture();

	UFUNCTION(BlueprintPure, Category = "IR Sensor|Recording")
	bool IsCapturing() const;

	/** The running session's sink; null when none is writing. */
	UIRDiskSink* GetActiveSink() const
	{
		return ActiveSink;
	}

	/** The last render-mode recording as its manifest records it; empty sensors before the first. */
	const FIRRecordingSummary& GetLastRecordingSummary() const
	{
		return LastRecordingSummary;
	}

	/** Session folder of the last render-mode recording; empty before the first. */
	const FString& GetLastRecordingFolder() const
	{
		return LastRecordingFolder;
	}

	// UTickableWorldSubsystem
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

protected:
	/** Recording runs in play worlds (Play-in-Editor or a game), never in the editor world. */
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	/** Sensors of this world that have begun play. */
	TArray<UIRSensorComponent*> GatherSensors() const;

	/** Runs before the world's actors tick: advances warm-up, starts writing, sets the sequence's time, and ends the recording. */
	void OnWorldPreActorTick(UWorld* World, ELevelTick TickType, float DeltaSeconds);

	/** Starts writing on the current frame, which becomes step 0. False when the sink cannot begin. */
	bool BeginWriting();

	/** Moves the sequence to the time of Step at the output rate. */
	void SetSequenceStep(int64 Step);

	/** Ends a render-mode recording: completes the files, then restores the time step, sensors, view, and sequence. */
	void FinishRecording(bool bComplete);

	UPROPERTY(Transient)
	TObjectPtr<UIRDiskSink> ActiveSink;

	// Render-mode recording state.
	EIRRecordPhase Phase = EIRRecordPhase::Idle;
	double RecordRateHz = 0.0;
	int32 WarmupFramesLeft = 0;
	int64 TotalFrames = 0;
	FString RecordLabel;
	FString RecordSource;
	FString RecordOutputRoot;
	bool bRecordEncode = true;
	FDelegateHandle PreActorTickHandle;
	TArray<TWeakObjectPtr<UIRSensorComponent>> RecordSensors;
	/** Supersample factor of each recorded sensor before the fidelity preset, restored at the end. */
	TArray<int32> SavedSupersampleFactors;
	/** Game view's bDisableWorldRendering before the recording, when the recorder changed it. */
	TOptional<bool> SavedDisableWorldRendering;
	FFrameTime SequenceStart;
	FFrameRate SequenceRate;

	/** The recording's sequence, kept loaded while it runs. */
	UPROPERTY(Transient)
	TObjectPtr<ULevelSequence> RecordSequence;

	UPROPERTY(Transient)
	TObjectPtr<ALevelSequenceActor> SequenceActor;

	UPROPERTY(Transient)
	TObjectPtr<ULevelSequencePlayer> SequencePlayer;

	UPROPERTY(Transient)
	TObjectPtr<UIRFixedStepTimeStep> RecordTimeStep;

	FIRRecordingSummary LastRecordingSummary;
	FString LastRecordingFolder;
};
