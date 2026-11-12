#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "IREncoding.generated.h"

/** Video encoding of a recording's display sequence (docs/design.md section 6.5, FR-36). */
UENUM(BlueprintType)
enum class EIREncodePreset : uint8
{
	/** No encoding; the image sequences are the only output. */
	Off,
	/** H.264 MP4 (libx264, CRF 18), the default. */
	H264 UMETA(DisplayName = "H.264 MP4"),
	/** H.265 MP4 (libx265, CRF 20). */
	H265 UMETA(DisplayName = "H.265 MP4"),
	/** Lossless FFV1 in Matroska, grey. */
	FFV1 UMETA(DisplayName = "FFV1 lossless MKV"),
	/** The CustomEncodeArguments setting. */
	Custom
};

/** One sensor's display sequence in a session folder, as frames.csv describes it. */
struct FIREncodeInput
{
	/** Sensor folder name, also the frame file prefix. */
	FString Sensor;

	/** Sensor frame rate of the first frame, in hertz: the video's frame rate. */
	double RateHz = 0.0;

	/** First frame index and number of frames. */
	int64 StartFrame = 0;
	int64 FrameCount = 0;

	/** Frame index after which the first gap occurs; -1 when the indices are contiguous. */
	int64 FirstGapAfter = -1;
};

/** The outcome of encoding one sensor, as recorded in manifest.json. */
struct FIREncodeResult
{
	FString Sensor;

	/** "encoded", "failed", "skipped" (frames not contiguous or unreadable), or "no-encoder". */
	FString Status;

	/** Output file name in the sensor folder; empty when nothing was encoded. */
	FString Output;

	/** Encoder arguments after expansion; empty when the encoder did not run. */
	FString Arguments;

	int32 ExitCode = 0;
	double Seconds = 0.0;

	/** Why the sensor was skipped or failed (the encoder's error output, shortened). */
	FString Message;
};

/**
 * Encoding of display sequences with an external encoder (docs/design.md section 6.5). The
 * text work (presets, argument expansion, reading frames.csv, finding the executable, updating
 * the manifest) is kept free of engine state and unit-tested; EncodeSession runs the encoder.
 *
 * Arguments are a template with these tokens, expanded per sensor; the encoder runs in the
 * sensor's folder, so paths are relative and free of spaces:
 *
 *   {rate}    the sensor's frame rate in hertz (shortest decimal form)
 *   {start}   the first frame index
 *   {frames}  the number of frames
 *   {sensor}  the sensor folder name, also the frame file prefix
 *   {output}  the output file name: <sensor>.<extension>
 */
struct INFRAREDSENSOR_API FIREncoding
{
	/** Argument template of a preset; empty for Off and Custom. */
	static FString PresetArguments(EIREncodePreset Preset);

	/** Output file extension of a preset, without a dot; empty for Off and Custom. */
	static FString PresetExtension(EIREncodePreset Preset);

	/** Name of a preset as written to the manifest and the log. */
	static FString PresetName(EIREncodePreset Preset);

	/** A frame rate in its shortest decimal form, at most six decimals: 30, 8.7, 29.97. */
	static FString FormatRate(double RateHz);

	/** Expands the tokens of Template for Input; other text, including unknown braces, is kept. */
	static FString ExpandArguments(const FString& Template, const FIREncodeInput& Input, const FString& Output);

	/**
	 * Reads a sensor's frame list from its frames.csv lines (header first). Fills StartFrame,
	 * FrameCount, RateHz, and FirstGapAfter. False, with OutError set, when the header does not
	 * name frame_index and frame_rate_hz, a row is malformed, or there are no rows.
	 */
	static bool ReadFrameList(const TArray<FString>& CsvLines, FIREncodeInput& InOut, FString& OutError);

	/**
	 * Finds the encoder executable. A setting with a directory is used as it is (with ".exe"
	 * added when the file has no extension and only that exists); a bare name is looked up in
	 * each directory of PathVariable, split at Delimiter, as it is and with ".exe". Returns the
	 * full path, or empty when nothing is found.
	 */
	static FString ResolveExecutable(const FString& Setting, const FString& PathVariable, const TCHAR* Delimiter, TFunctionRef<bool(const FString&)> FileExists);

	/**
	 * Adds the encoding to a session's manifest.json text: an "encoder" object (executable,
	 * preset) and an "encoding" object in each sensor whose name has a result. False when the
	 * text is not a manifest.
	 */
	static bool AddToManifest(const FString& ManifestText, const FString& Executable, const FString& Preset, const TArray<FIREncodeResult>& Results, FString& OutText);

	/**
	 * Encodes every sensor of a session folder on a background thread with the current settings
	 * (encoder from UIRSensorLocalSettings, preset from UIRSensorSettings), logs the outcome,
	 * and adds it to the manifest. Does nothing when the preset is Off. Call on the game thread.
	 * A missing encoder is a warning: the image sequences are the primary output.
	 */
	static void EncodeSessionAsync(const FString& SessionFolder);
};
