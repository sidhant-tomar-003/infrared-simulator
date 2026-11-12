#include "IRRecordingFormat.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace IRRecordingFormatPrivate
{
/** A number with 4, 6, or 9 decimals, or an empty field when it is not finite. */
FString Number(double Value, int32 Decimals)
{
	if (!FMath::IsFinite(Value))
	{
		return FString();
	}
	switch (Decimals)
	{
		case 4:
			return FString::Printf(TEXT("%.4f"), Value);
		case 9:
			return FString::Printf(TEXT("%.9f"), Value);
		default:
			return FString::Printf(TEXT("%.6f"), Value);
	}
}

TSharedRef<FJsonObject> SnapshotJson(const FIRSensorSnapshot& Settings)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("preset"), Settings.SensorPreset.ToString());
	Json->SetNumberField(TEXT("detector_x"), Settings.Detector.X);
	Json->SetNumberField(TEXT("detector_y"), Settings.Detector.Y);
	Json->SetNumberField(TEXT("supersample_k"), Settings.SupersampleFactor);
	Json->SetNumberField(TEXT("frame_rate_hz"), Settings.FrameRateHz);
	Json->SetNumberField(TEXT("hfov_deg"), Settings.HorizontalFovDeg);
	Json->SetStringField(TEXT("provider"), FIRRecordingFormat::ProviderName(Settings.Provider));
	Json->SetStringField(TEXT("profile"), Settings.Profile);
	if (FMath::IsFinite(Settings.AmbientC))
	{
		Json->SetNumberField(TEXT("ambient_c"), Settings.AmbientC);
	}
	Json->SetNumberField(TEXT("netd_k"), Settings.NETD);
	Json->SetNumberField(TEXT("gain"), Settings.Gain);
	Json->SetNumberField(TEXT("level"), Settings.Level);
	Json->SetNumberField(TEXT("thermal_span_k"), Settings.ThermalSpan);
	Json->SetStringField(TEXT("palette"), FIRRecordingFormat::PaletteName(Settings.Palette));
	Json->SetNumberField(TEXT("seed"), Settings.NoiseSeed);
	Json->SetBoolField(TEXT("trimmed_capture"), Settings.bTrimCapture);
	return Json;
}
} // namespace IRRecordingFormatPrivate

FString FIRRecordingFormat::SanitizeName(const FString& Name)
{
	FString Result;
	Result.Reserve(Name.Len());
	for (const TCHAR Char : Name)
	{
		const bool bKeep = (Char >= TEXT('a') && Char <= TEXT('z')) || (Char >= TEXT('A') && Char <= TEXT('Z')) || (Char >= TEXT('0') && Char <= TEXT('9')) || Char == TEXT('_') || Char == TEXT('-');
		Result.AppendChar(bKeep ? Char : TEXT('_'));
	}
	return Result.IsEmpty() ? FString(TEXT("Unnamed")) : Result;
}

FString FIRRecordingFormat::SessionFolderName(const FDateTime& Time, const FString& Label)
{
	return FString::Printf(TEXT("%04d%02d%02d-%02d%02d%02d_%s"), Time.GetYear(), Time.GetMonth(), Time.GetDay(), Time.GetHour(), Time.GetMinute(), Time.GetSecond(), *SanitizeName(Label));
}

FString FIRRecordingFormat::FrameFileName(const FString& SensorName, int64 FrameIndex, const TCHAR* Extension)
{
	return FString::Printf(TEXT("%s_%06lld.%s"), *SensorName, FrameIndex, Extension);
}

FString FIRRecordingFormat::CsvHeader()
{
	return TEXT("frame_index,sim_time_s,pos_x_cm,pos_y_cm,pos_z_cm,pitch_deg,yaw_deg,roll_deg,hfov_deg,detector_x,detector_y,supersample_k,frame_rate_hz,provider,profile,ambient_c,netd_k,gain,level,thermal_span_k,palette,seed");
}

FString FIRRecordingFormat::CsvRow(const FIRFrameRecord& Record)
{
	const FVector Location = Record.Pose.GetLocation();
	const FRotator Rotation = Record.Pose.Rotator();
	const FIRSensorSnapshot& S = Record.Settings;
	TArray<FString> Fields = {
		FString::Printf(TEXT("%lld"), Record.FrameIndex),
		IRRecordingFormatPrivate::Number(Record.SimTimeSeconds, 9),
		IRRecordingFormatPrivate::Number(Location.X, 4),
		IRRecordingFormatPrivate::Number(Location.Y, 4),
		IRRecordingFormatPrivate::Number(Location.Z, 4),
		IRRecordingFormatPrivate::Number(Rotation.Pitch, 6),
		IRRecordingFormatPrivate::Number(Rotation.Yaw, 6),
		IRRecordingFormatPrivate::Number(Rotation.Roll, 6),
		IRRecordingFormatPrivate::Number(S.HorizontalFovDeg, 6),
		FString::FromInt(S.Detector.X),
		FString::FromInt(S.Detector.Y),
		FString::FromInt(S.SupersampleFactor),
		IRRecordingFormatPrivate::Number(S.FrameRateHz, 6),
		ProviderName(S.Provider),
		SanitizeName(S.Profile.IsEmpty() ? FString(TEXT("none")) : S.Profile),
		IRRecordingFormatPrivate::Number(S.AmbientC, 6),
		IRRecordingFormatPrivate::Number(S.NETD, 6),
		IRRecordingFormatPrivate::Number(S.Gain, 6),
		IRRecordingFormatPrivate::Number(S.Level, 6),
		IRRecordingFormatPrivate::Number(S.ThermalSpan, 6),
		PaletteName(S.Palette),
		FString::FromInt(S.NoiseSeed),
	};
	return FString::Join(Fields, TEXT(","));
}

uint8 FIRRecordingFormat::DisplayToByte(float Value)
{
	const float Clamped = FMath::IsFinite(Value) ? FMath::Clamp(Value, 0.0f, 1.0f) : 0.0f;
	return static_cast<uint8>(FMath::RoundToInt(Clamped * 255.0f));
}

FString FIRRecordingFormat::PaletteName(EIRPalette Palette)
{
	switch (Palette)
	{
		case EIRPalette::WhiteHot:
			return TEXT("WhiteHot");
		case EIRPalette::BlackHot:
			return TEXT("BlackHot");
		default:
			return FString::Printf(TEXT("Palette%d"), static_cast<int32>(Palette));
	}
}

FString FIRRecordingFormat::ProviderName(EIRProviderMode Provider)
{
	switch (Provider)
	{
		case EIRProviderMode::Stencil:
			return TEXT("Stencil");
		case EIRProviderMode::Material:
			return TEXT("Material");
		case EIRProviderMode::ZeroTouch:
			return TEXT("ZeroTouch");
		default:
			return FString::Printf(TEXT("Provider%d"), static_cast<int32>(Provider));
	}
}

FString FIRRecordingFormat::ManifestJson(const FIRRecordingSummary& Summary)
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("manifest_version"), ManifestVersion);
	Root->SetStringField(TEXT("status"), Summary.Status);
	Root->SetStringField(TEXT("mode"), Summary.Mode);
	Root->SetStringField(TEXT("source"), Summary.Source);
	Root->SetStringField(TEXT("plugin_version"), Summary.PluginVersion);
	Root->SetStringField(TEXT("engine_version"), Summary.EngineVersion);
	Root->SetNumberField(TEXT("output_rate_hz"), Summary.OutputRateHz);
	Root->SetBoolField(TEXT("radiometric"), Summary.bRadiometric);
	Root->SetNumberField(TEXT("frames_in_flight"), Summary.FramesInFlight);
	Root->SetStringField(TEXT("started_utc"), Summary.StartedUtc.ToIso8601());
	if (Summary.WallClockSeconds > 0.0)
	{
		Root->SetStringField(TEXT("finished_utc"), Summary.FinishedUtc.ToIso8601());
	}

	int64 TotalWritten = 0;
	TArray<TSharedPtr<FJsonValue>> SensorValues;
	for (const FIRSensorRecordingSummary& Sensor : Summary.Sensors)
	{
		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("name"), Sensor.Name);
		Json->SetStringField(TEXT("actor"), Sensor.ActorName);
		Json->SetObjectField(TEXT("start_settings"), IRRecordingFormatPrivate::SnapshotJson(Sensor.StartSettings));
		Json->SetNumberField(TEXT("frames_written"), static_cast<double>(Sensor.FramesWritten));
		Json->SetNumberField(TEXT("frames_dropped"), static_cast<double>(Sensor.FramesDropped));
		Json->SetNumberField(TEXT("first_frame"), static_cast<double>(Sensor.FirstFrame));
		Json->SetNumberField(TEXT("last_frame"), static_cast<double>(Sensor.LastFrame));
		SensorValues.Add(MakeShared<FJsonValueObject>(Json));
		TotalWritten += Sensor.FramesWritten;
	}
	Root->SetArrayField(TEXT("sensors"), SensorValues);

	Root->SetNumberField(TEXT("frames_written"), static_cast<double>(TotalWritten));
	Root->SetNumberField(TEXT("wall_clock_s"), Summary.WallClockSeconds);
	// Frames written per wall-clock second across all sensors (NFR-3's recording figure).
	Root->SetNumberField(TEXT("throughput_fps"), Summary.WallClockSeconds > 0.0 ? static_cast<double>(TotalWritten) / Summary.WallClockSeconds : 0.0);

	FString Text;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
	FJsonSerializer::Serialize(Root, Writer);
	return Text;
}
