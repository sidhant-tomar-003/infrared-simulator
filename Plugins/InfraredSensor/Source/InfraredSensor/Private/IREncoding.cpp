#include "IREncoding.h"
#include "InfraredSensorModule.h"
#include "IRRecordingFormat.h"
#include "IRSensorLocalSettings.h"
#include "IRSensorSettings.h"

#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace IREncodingPrivate
{
/** Leading options of every preset: no console input, quiet unless something fails, overwrite the output. */
const TCHAR* const CommonInput = TEXT("-nostdin -hide_banner -loglevel error -y -framerate {rate} -start_number {start} -i display/{sensor}_%06d.png -frames:v {frames}");

/** 4:2:0 chroma needs even dimensions; a detector may have odd ones, so pad by one pixel. */
const TCHAR* const EvenPad = TEXT("-vf pad=ceil(iw/2)*2:ceil(ih/2)*2");

/** Longest encoder error output kept in the manifest and the log. */
constexpr int32 MaxMessageLength = 600;

/** Column index of Name in a CSV header, or INDEX_NONE. */
int32 ColumnOf(const TArray<FString>& Header, const TCHAR* Name)
{
	return Header.IndexOfByKey(FString(Name));
}

/** The last MaxMessageLength characters of Text, trimmed, on one line. */
FString ShortMessage(const FString& Text)
{
	FString Message = Text.TrimStartAndEnd().Replace(TEXT("\r"), TEXT("")).Replace(TEXT("\n"), TEXT(" | "));
	if (Message.Len() > MaxMessageLength)
	{
		Message = TEXT("...") + Message.Right(MaxMessageLength);
	}
	return Message;
}

/** The sensors of a session folder: each subfolder with a frames.csv, by name. */
TArray<FIREncodeInput> ScanSession(const FString& SessionFolder, TArray<FIREncodeResult>& OutUnreadable)
{
	TArray<FString> Folders;
	IFileManager::Get().FindFiles(Folders, *FPaths::Combine(SessionFolder, TEXT("*")), false, true);
	Folders.Sort();

	TArray<FIREncodeInput> Inputs;
	for (const FString& Folder : Folders)
	{
		const FString CsvPath = FPaths::Combine(SessionFolder, Folder, TEXT("frames.csv"));
		if (!FPaths::FileExists(CsvPath))
		{
			continue;
		}
		TArray<FString> Lines;
		FFileHelper::LoadFileToStringArray(Lines, *CsvPath);
		FIREncodeInput Input;
		Input.Sensor = Folder;
		FString Error;
		if (FIREncoding::ReadFrameList(Lines, Input, Error))
		{
			Inputs.Add(Input);
		}
		else
		{
			FIREncodeResult& Result = OutUnreadable.AddDefaulted_GetRef();
			Result.Sensor = Folder;
			Result.Status = TEXT("skipped");
			Result.Message = Error;
		}
	}
	return Inputs;
}

/**
 * Runs Executable with Arguments in WorkingDirectory without opening a window, collects its
 * output, and waits for it. Started neither detached nor shown: a console program gets a
 * console of its own, hidden, which a program it starts in turn inherits. ExecProcess starts
 * programs detached, without a console, so a launcher that starts the real encoder (the
 * Chocolatey ffmpeg shim, for example) made that encoder open a visible console window.
 */
bool RunHidden(const FString& Executable, const FString& Arguments, const FString& WorkingDirectory, int32& OutExitCode, FString& OutStdOut, FString& OutStdErr)
{
	void* StdOutRead = nullptr;
	void* StdOutWrite = nullptr;
	void* StdErrRead = nullptr;
	void* StdErrWrite = nullptr;
	if (!FPlatformProcess::CreatePipe(StdOutRead, StdOutWrite) || !FPlatformProcess::CreatePipe(StdErrRead, StdErrWrite))
	{
		FPlatformProcess::ClosePipe(StdOutRead, StdOutWrite);
		FPlatformProcess::ClosePipe(StdErrRead, StdErrWrite);
		return false;
	}

	constexpr bool bLaunchDetached = false;
	constexpr bool bLaunchHidden = true;
	constexpr bool bLaunchReallyHidden = true;
	FProcHandle Process = FPlatformProcess::CreateProc(*Executable, *Arguments, bLaunchDetached, bLaunchHidden, bLaunchReallyHidden, nullptr, 0, *WorkingDirectory, StdOutWrite, nullptr, StdErrWrite);
	const bool bStarted = Process.IsValid();
	if (bStarted)
	{
		// Drain both pipes while it runs, so a full pipe never blocks the encoder.
		while (FPlatformProcess::IsProcRunning(Process))
		{
			OutStdOut += FPlatformProcess::ReadPipe(StdOutRead);
			OutStdErr += FPlatformProcess::ReadPipe(StdErrRead);
			FPlatformProcess::Sleep(0.01f);
		}
		OutStdOut += FPlatformProcess::ReadPipe(StdOutRead);
		OutStdErr += FPlatformProcess::ReadPipe(StdErrRead);
		OutExitCode = -1;
		FPlatformProcess::GetProcReturnCode(Process, &OutExitCode);
		FPlatformProcess::CloseProc(Process);
	}
	FPlatformProcess::ClosePipe(StdOutRead, StdOutWrite);
	FPlatformProcess::ClosePipe(StdErrRead, StdErrWrite);
	return bStarted;
}

/** Encodes one sensor: runs the encoder in the sensor's folder and checks for the output file. */
FIREncodeResult EncodeSensor(const FString& SessionFolder, const FString& Executable, const FString& Template, const FString& Extension, const FIREncodeInput& Input)
{
	FIREncodeResult Result;
	Result.Sensor = Input.Sensor;
	if (Input.FirstGapAfter >= 0)
	{
		Result.Status = TEXT("skipped");
		Result.Message = FString::Printf(TEXT("frame indices are not contiguous after frame %lld (a live capture that dropped frames); an image-sequence encoder stops at the first gap"), Input.FirstGapAfter);
		return Result;
	}

	const FString SensorFolder = FPaths::Combine(SessionFolder, Input.Sensor);
	Result.Output = Input.Sensor + TEXT(".") + Extension;
	Result.Arguments = FIREncoding::ExpandArguments(Template, Input, Result.Output);

	const double Start = FPlatformTime::Seconds();
	FString StdOut;
	FString StdErr;
	const bool bRan = IREncodingPrivate::RunHidden(Executable, Result.Arguments, SensorFolder, Result.ExitCode, StdOut, StdErr);
	Result.Seconds = FPlatformTime::Seconds() - Start;

	const bool bWritten = IFileManager::Get().FileSize(*FPaths::Combine(SensorFolder, Result.Output)) > 0;
	if (bRan && Result.ExitCode == 0 && bWritten)
	{
		Result.Status = TEXT("encoded");
		return Result;
	}
	Result.Status = TEXT("failed");
	Result.Message = ShortMessage(StdErr.IsEmpty() ? StdOut : StdErr);
	if (!bRan)
	{
		Result.Message = TEXT("the encoder could not be started");
	}
	else if (Result.Message.IsEmpty())
	{
		Result.Message = bWritten ? FString::Printf(TEXT("exit code %d"), Result.ExitCode) : FString(TEXT("no output file was written"));
	}
	return Result;
}

/** Writes the results into the session's manifest.json, when there is one. */
void UpdateManifest(const FString& SessionFolder, const FString& Executable, const FString& Preset, const TArray<FIREncodeResult>& Results)
{
	const FString ManifestPath = FPaths::Combine(SessionFolder, TEXT("manifest.json"));
	FString Text;
	FString Updated;
	if (!FFileHelper::LoadFileToString(Text, *ManifestPath) || !FIREncoding::AddToManifest(Text, Executable, Preset, Results, Updated))
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR encode: %s has no readable manifest.json; the encoding is recorded in the log only."), *SessionFolder);
		return;
	}
	if (!FFileHelper::SaveStringToFile(Updated, *ManifestPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR encode: could not write %s."), *ManifestPath);
	}
}

/** The whole encoding of a session; runs on a background thread and touches no UObject. */
void EncodeSession(const FString& SessionFolder, const FString& Executable, const FString& Setting, const FString& Preset, const FString& Template, const FString& Extension)
{
	TArray<FIREncodeResult> Results;
	const TArray<FIREncodeInput> Inputs = IREncodingPrivate::ScanSession(SessionFolder, Results);
	for (const FIREncodeInput& Input : Inputs)
	{
		if (Executable.IsEmpty())
		{
			FIREncodeResult& Result = Results.AddDefaulted_GetRef();
			Result.Sensor = Input.Sensor;
			Result.Status = TEXT("no-encoder");
			Result.Message = FString::Printf(TEXT("encoder '%s' not found (UIRSensorLocalSettings, EncoderExecutable)"), *Setting);
			continue;
		}
		Results.Add(IREncodingPrivate::EncodeSensor(SessionFolder, Executable, Template, Extension, Input));
	}

	if (Executable.IsEmpty() && Inputs.Num() > 0)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR encode: encoder '%s' not found on this machine (Editor Preferences, Plugins, IR Sensor (Local)); %s keeps its image sequences."), *Setting, *SessionFolder);
	}
	for (const FIREncodeResult& Result : Results)
	{
		if (Result.Status == TEXT("encoded"))
		{
			UE_LOG(LogInfraredSensor, Display, TEXT("IR encode: %s: %s in %.1f s."), *Result.Sensor, *Result.Output, Result.Seconds);
		}
		else if (Result.Status != TEXT("no-encoder"))
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR encode: %s: %s: %s"), *Result.Sensor, *Result.Status, *Result.Message);
		}
	}
	IREncodingPrivate::UpdateManifest(SessionFolder, Executable, Preset, Results);
}
} // namespace IREncodingPrivate

FString FIREncoding::PresetArguments(EIREncodePreset Preset)
{
	const FString Common = IREncodingPrivate::CommonInput;
	switch (Preset)
	{
		case EIREncodePreset::H264:
			return Common + TEXT(" ") + IREncodingPrivate::EvenPad + TEXT(" -c:v libx264 -crf 18 -preset medium -pix_fmt yuv420p -movflags +faststart {output}");
		case EIREncodePreset::H265:
			return Common + TEXT(" ") + IREncodingPrivate::EvenPad + TEXT(" -c:v libx265 -crf 20 -preset medium -pix_fmt yuv420p -tag:v hvc1 -x265-params log-level=error -movflags +faststart {output}");
		case EIREncodePreset::FFV1:
			return Common + TEXT(" -c:v ffv1 -level 3 -pix_fmt gray {output}");
		default:
			return FString();
	}
}

FString FIREncoding::PresetExtension(EIREncodePreset Preset)
{
	switch (Preset)
	{
		case EIREncodePreset::H264:
		case EIREncodePreset::H265:
			return TEXT("mp4");
		case EIREncodePreset::FFV1:
			return TEXT("mkv");
		default:
			return FString();
	}
}

FString FIREncoding::PresetName(EIREncodePreset Preset)
{
	switch (Preset)
	{
		case EIREncodePreset::Off:
			return TEXT("Off");
		case EIREncodePreset::H264:
			return TEXT("H264");
		case EIREncodePreset::H265:
			return TEXT("H265");
		case EIREncodePreset::FFV1:
			return TEXT("FFV1");
		case EIREncodePreset::Custom:
			return TEXT("Custom");
		default:
			return FString::Printf(TEXT("Preset%d"), static_cast<int32>(Preset));
	}
}

FString FIREncoding::FormatRate(double RateHz)
{
	FString Text = FString::Printf(TEXT("%.6f"), RateHz);
	if (Text.Contains(TEXT(".")))
	{
		while (Text.EndsWith(TEXT("0")))
		{
			Text.LeftChopInline(1);
		}
		Text.RemoveFromEnd(TEXT("."));
	}
	return Text;
}

FString FIREncoding::ExpandArguments(const FString& Template, const FIREncodeInput& Input, const FString& Output)
{
	return Template.Replace(TEXT("{rate}"), *FormatRate(Input.RateHz))
		.Replace(TEXT("{start}"), *FString::Printf(TEXT("%lld"), Input.StartFrame))
		.Replace(TEXT("{frames}"), *FString::Printf(TEXT("%lld"), Input.FrameCount))
		.Replace(TEXT("{sensor}"), *Input.Sensor)
		.Replace(TEXT("{output}"), *Output);
}

bool FIREncoding::ReadFrameList(const TArray<FString>& CsvLines, FIREncodeInput& InOut, FString& OutError)
{
	if (CsvLines.Num() == 0)
	{
		OutError = TEXT("frames.csv is empty");
		return false;
	}
	TArray<FString> Header;
	CsvLines[0].ParseIntoArray(Header, TEXT(","), false);
	const int32 IndexColumn = IREncodingPrivate::ColumnOf(Header, TEXT("frame_index"));
	const int32 RateColumn = IREncodingPrivate::ColumnOf(Header, TEXT("frame_rate_hz"));
	if (IndexColumn == INDEX_NONE || RateColumn == INDEX_NONE)
	{
		OutError = TEXT("frames.csv has no frame_index or frame_rate_hz column");
		return false;
	}

	InOut.FrameCount = 0;
	InOut.FirstGapAfter = -1;
	int64 Previous = 0;
	for (int32 Line = 1; Line < CsvLines.Num(); ++Line)
	{
		if (CsvLines[Line].TrimStartAndEnd().IsEmpty())
		{
			continue;
		}
		TArray<FString> Fields;
		CsvLines[Line].ParseIntoArray(Fields, TEXT(","), false);
		if (!Fields.IsValidIndex(IndexColumn) || !Fields.IsValidIndex(RateColumn) || !Fields[IndexColumn].IsNumeric())
		{
			OutError = FString::Printf(TEXT("frames.csv line %d is malformed"), Line + 1);
			return false;
		}
		const int64 FrameIndex = FCString::Atoi64(*Fields[IndexColumn]);
		if (InOut.FrameCount == 0)
		{
			InOut.StartFrame = FrameIndex;
			InOut.RateHz = FCString::Atod(*Fields[RateColumn]);
		}
		else if (FrameIndex != Previous + 1 && InOut.FirstGapAfter < 0)
		{
			InOut.FirstGapAfter = Previous;
		}
		Previous = FrameIndex;
		++InOut.FrameCount;
	}
	if (InOut.FrameCount == 0)
	{
		OutError = TEXT("frames.csv has no frames");
		return false;
	}
	if (!(InOut.RateHz > 0.0))
	{
		OutError = TEXT("frames.csv has no valid frame rate in its first row");
		return false;
	}
	return true;
}

FString FIREncoding::ResolveExecutable(const FString& Setting, const FString& PathVariable, const TCHAR* Delimiter, TFunctionRef<bool(const FString&)> FileExists)
{
	const FString Name = Setting.TrimStartAndEnd().TrimQuotes();
	if (Name.IsEmpty())
	{
		return FString();
	}
	const bool bHasExtension = !FPaths::GetExtension(Name).IsEmpty();
	// Found paths use '/' throughout (PATH entries on Windows use '\'), as elsewhere in the log and manifest.
	const auto FindIn = [&FileExists, bHasExtension](const FString& Candidate) -> FString
	{
		FString Path = Candidate;
		FPaths::NormalizeFilename(Path);
		if (FileExists(Path))
		{
			return Path;
		}
		const FString WithExe = Path + TEXT(".exe");
		return (!bHasExtension && FileExists(WithExe)) ? WithExe : FString();
	};

	if (Name.Contains(TEXT("/")) || Name.Contains(TEXT("\\")))
	{
		return FindIn(Name);
	}
	TArray<FString> Directories;
	PathVariable.ParseIntoArray(Directories, Delimiter, true);
	for (const FString& Directory : Directories)
	{
		const FString Trimmed = Directory.TrimStartAndEnd().TrimQuotes();
		if (Trimmed.IsEmpty())
		{
			continue;
		}
		const FString Found = FindIn(FPaths::Combine(Trimmed, Name));
		if (!Found.IsEmpty())
		{
			return Found;
		}
	}
	return FString();
}

bool FIREncoding::AddToManifest(const FString& ManifestText, const FString& Executable, const FString& Preset, const TArray<FIREncodeResult>& Results, FString& OutText)
{
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ManifestText), Root) || !Root.IsValid() || !Root->HasTypedField<EJson::Array>(TEXT("sensors")))
	{
		return false;
	}

	TSharedRef<FJsonObject> Encoder = MakeShared<FJsonObject>();
	Encoder->SetStringField(TEXT("executable"), Executable);
	Encoder->SetStringField(TEXT("preset"), Preset);
	Root->SetObjectField(TEXT("encoder"), Encoder);

	for (const TSharedPtr<FJsonValue>& Value : Root->GetArrayField(TEXT("sensors")))
	{
		const TSharedPtr<FJsonObject>* Sensor = nullptr;
		if (!Value.IsValid() || !Value->TryGetObject(Sensor) || !Sensor || !(*Sensor).IsValid())
		{
			continue;
		}
		const FString Name = (*Sensor)->GetStringField(TEXT("name"));
		const FIREncodeResult* Result = nullptr;
		for (const FIREncodeResult& Candidate : Results)
		{
			if (Candidate.Sensor == Name)
			{
				Result = &Candidate;
				break;
			}
		}
		if (!Result)
		{
			continue;
		}
		TSharedRef<FJsonObject> Encoding = MakeShared<FJsonObject>();
		Encoding->SetStringField(TEXT("status"), Result->Status);
		Encoding->SetStringField(TEXT("output"), Result->Output);
		Encoding->SetStringField(TEXT("arguments"), Result->Arguments);
		Encoding->SetNumberField(TEXT("exit_code"), Result->ExitCode);
		Encoding->SetNumberField(TEXT("seconds"), Result->Seconds);
		Encoding->SetStringField(TEXT("message"), Result->Message);
		(*Sensor)->SetObjectField(TEXT("encoding"), Encoding);
	}

	OutText.Reset();
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutText);
	return FJsonSerializer::Serialize(Root.ToSharedRef(), Writer);
}

void FIREncoding::EncodeSessionAsync(const FString& SessionFolder)
{
	const UIRSensorSettings* Settings = GetDefault<UIRSensorSettings>();
	if (Settings->EncodePreset == EIREncodePreset::Off)
	{
		return;
	}
	const FString Setting = GetDefault<UIRSensorLocalSettings>()->EncoderExecutable;
	const auto FileExists = [](const FString& Path)
	{
		return FPaths::FileExists(Path);
	};
	const FString Executable = ResolveExecutable(Setting, FPlatformMisc::GetEnvironmentVariable(TEXT("PATH")), FPlatformMisc::GetPathVarDelimiter(), FileExists);
	const FString Preset = PresetName(Settings->EncodePreset);
	const FString Template = Settings->GetEncodeArguments();
	const FString Extension = Settings->GetEncodeExtension();

	UE_LOG(LogInfraredSensor, Display, TEXT("IR encode: %s with %s (%s), in the background."), *SessionFolder, Executable.IsEmpty() ? *Setting : *Executable, *Preset);
	// Captured by value: the encoder may outlive the play session that recorded the frames.
	const auto Encode = [SessionFolder, Executable, Setting, Preset, Template, Extension]()
	{
		IREncodingPrivate::EncodeSession(SessionFolder, Executable, Setting, Preset, Template, Extension);
	};
	Async(EAsyncExecution::Thread, Encode);
}

namespace IREncodingPrivate
{
/** IR.Encode [<SessionFolder>]: encodes a session again with the current settings; no argument picks the newest session. */
void HandleEncodeCommand(const TArray<FString>& Args)
{
	const FString Root = GetDefault<UIRSensorSettings>()->GetOutputRoot();
	FString Folder = Args.Num() > 0 ? FString::Join(Args, TEXT(" ")).TrimQuotes() : FString();
	if (Folder.IsEmpty())
	{
		TArray<FString> Sessions;
		IFileManager::Get().FindFiles(Sessions, *FPaths::Combine(Root, TEXT("*")), false, true);
		Sessions.Sort();
		if (Sessions.Num() == 0)
		{
			UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Encode: no session in %s."), *Root);
			return;
		}
		Folder = Sessions.Last(); // names start with YYYYMMDD-HHMMSS, so the last is the newest
	}
	if (FPaths::IsRelative(Folder))
	{
		Folder = FPaths::Combine(Root, Folder);
	}
	if (!FPaths::DirectoryExists(Folder))
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Encode: no session folder at %s."), *Folder);
		return;
	}
	if (GetDefault<UIRSensorSettings>()->EncodePreset == EIREncodePreset::Off)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("IR.Encode: the encode preset is Off (Project Settings, Plugins, IR Sensor)."));
		return;
	}
	FIREncoding::EncodeSessionAsync(Folder);
}

FAutoConsoleCommand EncodeCommand(
	TEXT("IR.Encode"),
	TEXT("IR.Encode [<SessionFolder>]: encode the display sequences of a recording session with the current encoder settings (default: the newest session; a relative folder is under the output root)."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&HandleEncodeCommand));
} // namespace IREncodingPrivate
