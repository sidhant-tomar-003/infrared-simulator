#pragma once

#include "CoreMinimal.h"
#include "IRSensorTypes.h"

/**
 * One row of a sensor's frames.csv: the frame's identity and pose plus the sensor's parameter
 * snapshot (docs/design.md section 6.4).
 */
struct FIRFrameRecord
{
	int64 FrameIndex = 0;
	double SimTimeSeconds = 0.0;
	FTransform Pose;
	FIRSensorSnapshot Settings;
};

/** Per-sensor totals of a recording session, for the manifest. */
struct FIRSensorRecordingSummary
{
	/** Folder and file-name prefix of the sensor's output. */
	FString Name;

	/** Owning actor's name. */
	FString ActorName;

	/** Parameters when the session started; per-frame values are in frames.csv. */
	FIRSensorSnapshot StartSettings;

	int64 FramesWritten = 0;
	int64 FramesDropped = 0;

	/** First and last written frame index; -1 when none was written. */
	int64 FirstFrame = -1;
	int64 LastFrame = -1;
};

/** A recording session, for manifest.json (docs/design.md section 6.4). */
struct FIRRecordingSummary
{
	/** "recording" while the session runs, "complete" when it ended normally. */
	FString Status;

	/** "live" (realtime clock, frames may drop) or "fixed-step" (every frame written). */
	FString Mode;

	/** What was recorded: a sequence path, or a label for a live capture. */
	FString Source;

	FString PluginVersion;
	FString EngineVersion;

	/** Output rate of fixed-step time in hertz; 0 for live captures. */
	double OutputRateHz = 0.0;

	bool bRadiometric = true;
	int32 FramesInFlight = 0;

	FDateTime StartedUtc;
	FDateTime FinishedUtc;

	/** Wall-clock duration of the session in seconds; 0 while it runs. */
	double WallClockSeconds = 0.0;

	TArray<FIRSensorRecordingSummary> Sensors;
};

/**
 * Text formats of a recording (docs/design.md section 6.4), kept free of engine state so they
 * are unit-tested: file and folder names, the frames.csv header and rows, the 8-bit display
 * value, and manifest.json.
 */
struct INFRAREDSENSOR_API FIRRecordingFormat
{
	/** The manifest's format version; raised when a field changes meaning. */
	static constexpr int32 ManifestVersion = 1;

	/** Keeps letters, digits, '_' and '-'; replaces anything else with '_'. Empty input gives "Unnamed". */
	static FString SanitizeName(const FString& Name);

	/** Session folder name: "<YYYYMMDD-HHMMSS>_<Label>", the label sanitized. */
	static FString SessionFolderName(const FDateTime& Time, const FString& Label);

	/** Frame file name: "<Sensor>_<FrameIndex, at least 6 digits>.<Extension>". */
	static FString FrameFileName(const FString& SensorName, int64 FrameIndex, const TCHAR* Extension);

	/** The frames.csv header line (no line break). */
	static FString CsvHeader();

	/** One frames.csv line (no line break). Non-finite numbers are written as empty fields. */
	static FString CsvRow(const FIRFrameRecord& Record);

	/** 8-bit grey value of a display value in [0, 1] (clamped, rounded to nearest). */
	static uint8 DisplayToByte(float Value);

	/** Name of a palette or provider as written to the CSV and manifest. */
	static FString PaletteName(EIRPalette Palette);
	static FString ProviderName(EIRProviderMode Provider);

	/** manifest.json for a session (pretty-printed JSON). */
	static FString ManifestJson(const FIRRecordingSummary& Summary);
};
