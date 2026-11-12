// Text formats of a recording (docs/design.md section 6.4): names, frames.csv, the 8-bit
// display value, and manifest.json.

#if WITH_DEV_AUTOMATION_TESTS

#include "IRRecordingFormat.h"
#include "Misc/AutomationTest.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include <limits>

namespace IRRecordingFormatTests
{
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRRecordingNamesTest, "InfraredSensor.Recording.Names", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRRecordingNamesTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("unsafe characters become underscores"), FIRRecordingFormat::SanitizeName(TEXT("Sensor A/1.x")), FString(TEXT("Sensor_A_1_x")));
	TestEqual(TEXT("letters, digits, '_' and '-' are kept"), FIRRecordingFormat::SanitizeName(TEXT("IR_Sensor-2")), FString(TEXT("IR_Sensor-2")));
	TestEqual(TEXT("an empty name has a placeholder"), FIRRecordingFormat::SanitizeName(TEXT("")), FString(TEXT("Unnamed")));
	TestEqual(TEXT("session folder"), FIRRecordingFormat::SessionFolderName(FDateTime(2026, 11, 12, 9, 5, 7), TEXT("Take 3")), FString(TEXT("20261112-090507_Take_3")));
	TestEqual(TEXT("frame file, six digits"), FIRRecordingFormat::FrameFileName(TEXT("SensorA"), 7, TEXT("png")), FString(TEXT("SensorA_000007.png")));
	TestEqual(TEXT("frame file, more digits when needed"), FIRRecordingFormat::FrameFileName(TEXT("SensorA"), 1234567, TEXT("exr")), FString(TEXT("SensorA_1234567.exr")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRRecordingCsvTest, "InfraredSensor.Recording.Csv", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRRecordingCsvTest::RunTest(const FString& Parameters)
{
	TArray<FString> Header;
	FIRRecordingFormat::CsvHeader().ParseIntoArray(Header, TEXT(","), false);
	const TArray<FString> Expected = { TEXT("frame_index"), TEXT("sim_time_s"), TEXT("pos_x_cm"), TEXT("pos_y_cm"), TEXT("pos_z_cm"), TEXT("pitch_deg"), TEXT("yaw_deg"), TEXT("roll_deg"), TEXT("hfov_deg"), TEXT("detector_x"), TEXT("detector_y"), TEXT("supersample_k"), TEXT("frame_rate_hz"), TEXT("provider"), TEXT("profile"), TEXT("ambient_c"), TEXT("netd_k"), TEXT("gain"), TEXT("level"), TEXT("thermal_span_k"), TEXT("palette"), TEXT("seed") };
	TestEqual(TEXT("CSV header fields (docs/design.md section 6.4)"), FString::Join(Header, TEXT(",")), FString::Join(Expected, TEXT(",")));

	FIRFrameRecord Record;
	Record.FrameIndex = 42;
	Record.SimTimeSeconds = 1.4;
	Record.Pose = FTransform(FRotator(10.0, 20.0, 0.0), FVector(100.0, -2.5, 300.0));
	Record.Settings.Detector = FIntPoint(640, 512);
	Record.Settings.SupersampleFactor = 2;
	Record.Settings.FrameRateHz = 30.0f;
	Record.Settings.HorizontalFovDeg = 25.0f;
	Record.Settings.Provider = EIRProviderMode::Stencil;
	Record.Settings.Profile = TEXT("DT_Scenario_Forest");
	Record.Settings.AmbientC = 15.0f;
	Record.Settings.NETD = 0.05f;
	Record.Settings.Gain = 1.5f;
	Record.Settings.Level = 0.25f;
	Record.Settings.ThermalSpan = 60.0f;
	Record.Settings.Palette = EIRPalette::BlackHot;
	Record.Settings.NoiseSeed = 77;

	TArray<FString> Fields;
	FIRRecordingFormat::CsvRow(Record).ParseIntoArray(Fields, TEXT(","), false);
	if (!TestEqual(TEXT("one field per header column"), Fields.Num(), Expected.Num()))
	{
		return false;
	}
	TestEqual(TEXT("frame_index"), Fields[0], FString(TEXT("42")));
	TestEqual(TEXT("sim_time_s, nine decimals"), Fields[1], FString(TEXT("1.400000000")));
	TestEqual(TEXT("pos_x_cm"), FCString::Atod(*Fields[2]), 100.0, 1e-4);
	TestEqual(TEXT("pos_y_cm"), FCString::Atod(*Fields[3]), -2.5, 1e-4);
	TestEqual(TEXT("pos_z_cm"), FCString::Atod(*Fields[4]), 300.0, 1e-4);
	TestEqual(TEXT("pitch_deg"), FCString::Atod(*Fields[5]), 10.0, 1e-4);
	TestEqual(TEXT("yaw_deg"), FCString::Atod(*Fields[6]), 20.0, 1e-4);
	TestEqual(TEXT("roll_deg"), FCString::Atod(*Fields[7]), 0.0, 1e-4);
	const TArray<FString> Rest = { TEXT("25.000000"), TEXT("640"), TEXT("512"), TEXT("2"), TEXT("30.000000"), TEXT("Stencil"), TEXT("DT_Scenario_Forest"), TEXT("15.000000"), TEXT("0.050000"), TEXT("1.500000"), TEXT("0.250000"), TEXT("60.000000"), TEXT("BlackHot"), TEXT("77") };
	for (int32 Index = 0; Index < Rest.Num(); ++Index)
	{
		TestEqual(*Expected[8 + Index], Fields[8 + Index], Rest[Index]);
	}

	// Without an environment the ambient is unknown: an empty field, and "none" for the profile.
	Record.Settings.AmbientC = std::numeric_limits<float>::quiet_NaN();
	Record.Settings.Profile.Reset();
	FIRRecordingFormat::CsvRow(Record).ParseIntoArray(Fields, TEXT(","), false);
	TestEqual(TEXT("unknown ambient is an empty field"), Fields[15], FString());
	TestEqual(TEXT("no profile reads none"), Fields[14], FString(TEXT("none")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRRecordingDisplayByteTest, "InfraredSensor.Recording.DisplayByte", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRRecordingDisplayByteTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("0 is black"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(0.0f)), 0);
	TestEqual(TEXT("1 is white"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(1.0f)), 255);
	TestEqual(TEXT("0.5 rounds to 128"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(0.5f)), 128);
	TestEqual(TEXT("below 0 clamps"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(-1.0f)), 0);
	TestEqual(TEXT("above 1 clamps"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(2.0f)), 255);
	TestEqual(TEXT("NaN is black"), static_cast<int32>(FIRRecordingFormat::DisplayToByte(std::numeric_limits<float>::quiet_NaN())), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRRecordingManifestTest, "InfraredSensor.Recording.Manifest", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRRecordingManifestTest::RunTest(const FString& Parameters)
{
	FIRRecordingSummary Summary;
	Summary.Status = TEXT("complete");
	Summary.Mode = TEXT("fixed-step");
	Summary.Source = TEXT("/Game/Takes/Flight01");
	Summary.OutputRateHz = 30.0;
	Summary.StartedUtc = FDateTime(2026, 11, 12, 5, 0, 0);
	Summary.FinishedUtc = FDateTime(2026, 11, 12, 5, 1, 0);
	Summary.WallClockSeconds = 10.0;
	FIRSensorRecordingSummary SensorA;
	SensorA.Name = TEXT("SensorA");
	SensorA.FramesWritten = 60;
	SensorA.FramesDropped = 0;
	SensorA.FirstFrame = 0;
	SensorA.LastFrame = 59;
	SensorA.StartSettings.NoiseSeed = 5;
	FIRSensorRecordingSummary SensorB = SensorA;
	SensorB.Name = TEXT("SensorB");
	SensorB.FramesWritten = 40;
	Summary.Sensors = { SensorA, SensorB };

	TSharedPtr<FJsonObject> Json;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(FIRRecordingFormat::ManifestJson(Summary));
	if (!TestTrue(TEXT("manifest is valid JSON"), FJsonSerializer::Deserialize(Reader, Json) && Json.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("manifest_version"), static_cast<int32>(Json->GetNumberField(TEXT("manifest_version"))), FIRRecordingFormat::ManifestVersion);
	TestEqual(TEXT("status"), Json->GetStringField(TEXT("status")), FString(TEXT("complete")));
	TestEqual(TEXT("mode"), Json->GetStringField(TEXT("mode")), FString(TEXT("fixed-step")));
	TestEqual(TEXT("source"), Json->GetStringField(TEXT("source")), FString(TEXT("/Game/Takes/Flight01")));
	TestEqual(TEXT("frames_written is the sum over sensors"), Json->GetNumberField(TEXT("frames_written")), 100.0);
	TestEqual(TEXT("throughput is frames per wall-clock second"), Json->GetNumberField(TEXT("throughput_fps")), 10.0);
	const TArray<TSharedPtr<FJsonValue>>& Sensors = Json->GetArrayField(TEXT("sensors"));
	if (TestEqual(TEXT("one entry per sensor"), Sensors.Num(), 2))
	{
		const TSharedPtr<FJsonObject> First = Sensors[0]->AsObject();
		TestEqual(TEXT("sensor name"), First->GetStringField(TEXT("name")), FString(TEXT("SensorA")));
		TestEqual(TEXT("sensor seed"), static_cast<int32>(First->GetObjectField(TEXT("start_settings"))->GetNumberField(TEXT("seed"))), 5);
		TestEqual(TEXT("last frame"), static_cast<int64>(First->GetNumberField(TEXT("last_frame"))), static_cast<int64>(59));
	}
	return true;
}
} // namespace IRRecordingFormatTests

#endif // WITH_DEV_AUTOMATION_TESTS
