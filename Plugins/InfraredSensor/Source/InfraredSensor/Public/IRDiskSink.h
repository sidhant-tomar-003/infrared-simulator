#pragma once

#include "CoreMinimal.h"
#include "IRFrameSink.h"
#include "IRRecordingFormat.h"
#include "UObject/Object.h"
#include "IRDiskSink.generated.h"

class UIRSensorComponent;

/** How a recording treats a full read-back queue (docs/design.md section 6.3). */
UENUM(BlueprintType)
enum class EIRRecordingMode : uint8
{
	/** Realtime clock: when every read-back slot of a sensor is busy, the frame is dropped and counted. */
	Live,
	/** Fixed-step clock: a full queue holds the frame until a slot frees, so no frame is dropped. */
	FixedStep
};

/** Options of one recording session. */
struct FIRDiskSinkOptions
{
	/** Session folder suffix, and the manifest's "source" when Source is empty. */
	FString Label = TEXT("Capture");

	/** The manifest's "source": the recorded sequence's path; empty uses Label. */
	FString Source;

	/** Folder that receives the session folder; empty uses UIRSensorSettings (Saved/IRRecordings by default). */
	FString OutputRoot;

	EIRRecordingMode Mode = EIRRecordingMode::Live;

	/** Output rate of fixed-step time, recorded in the manifest; 0 for live captures. */
	double OutputRateHz = 0.0;

	/** Write the radiometric EXR as well as the display PNG. */
	bool bRadiometric = true;

	/** Read-back slots per sensor: frames copied from the GPU but not yet written. */
	int32 FramesInFlight = 4;
};

/**
 * Writes sensor frames to disk (docs/design.md sections 6.3 and 6.4, FR-35, FR-37). Registered
 * as a frame sink on each recorded sensor; for every frame it enqueues a GPU read-back of the
 * display and radiometric targets right after the frame's draws, and once the copy is done
 * writes an 8-bit PNG and a 32-bit float EXR through the engine's image write queue and
 * appends a row to the sensor's frames.csv. A session writes manifest.json when it starts and
 * again when it ends. Layout:
 *
 *   <OutputRoot>/<YYYYMMDD-HHMMSS>_<Label>/manifest.json
 *   <OutputRoot>/<YYYYMMDD-HHMMSS>_<Label>/<Sensor>/frames.csv
 *   <OutputRoot>/<YYYYMMDD-HHMMSS>_<Label>/<Sensor>/display/<Sensor>_000000.png
 *   <OutputRoot>/<YYYYMMDD-HHMMSS>_<Label>/<Sensor>/radiometric/<Sensor>_000000.exr
 *
 * Game thread only. The owner calls Tick once per frame and End when the session is over.
 */
UCLASS()
class INFRAREDSENSOR_API UIRDiskSink : public UObject, public IIRFrameSink
{
	GENERATED_BODY()

public:
	/** Starts a session for Sensors: creates the folders, CSVs, and manifest and registers as their frame sink. False, with nothing created, when no sensor is valid or a folder cannot be created. */
	bool Begin(const FIRDiskSinkOptions& InOptions, const TArray<UIRSensorComponent*>& Sensors);

	/** Writes the frames whose read-back has completed. */
	void Tick();

	/**
	 * Stops taking frames, writes every frame still in flight, waits for the files, and completes
	 * the manifest with Status: "complete" when the session ran to its end, "stopped" when it was
	 * cut short (docs/design.md section 6.4).
	 */
	void End(const FString& Status = TEXT("complete"));

	bool IsRecording() const
	{
		return bRecording;
	}

	/** Absolute path of the session folder; empty before Begin. */
	const FString& GetSessionFolder() const
	{
		return SessionFolder;
	}

	/** The session as the manifest records it (frame counts are current while recording). */
	FIRRecordingSummary GetSummary() const;

	// IIRFrameSink
	virtual void OnSensorFrame(const FIRSensorFrame& Frame) override;

	// UObject
	virtual void BeginDestroy() override;

private:
	struct FReadbackSlot;
	struct FSensorState;

	FIRDiskSinkOptions Options;
	FString SessionFolder;
	FIRRecordingSummary Summary;
	// Shared pointers, so the header needs no definition of the private structs.
	TArray<TSharedPtr<FSensorState>> SensorStates;

	/** Per-sensor totals kept after End releases the sensor states. */
	TArray<FIRSensorRecordingSummary> FinalSensors;
	double StartWallSeconds = 0.0;
	bool bRecording = false;

	FSensorState* FindState(const UIRSensorComponent* Sensor) const;
	TSharedPtr<FReadbackSlot, ESPMode::ThreadSafe> AcquireSlot(FSensorState& State);
	void EnqueuePoll();
	void ProcessReadySlots();
	void WriteFrame(FSensorState& State, FReadbackSlot& Slot);

	/** Polls until every frame in flight is written or TimeoutSeconds pass; returns false on timeout. */
	bool Drain(double TimeoutSeconds);
	void WriteManifest();
};
