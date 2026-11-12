// Encoding of display sequences (docs/design.md section 6.5): presets, argument expansion,
// reading the frame list from frames.csv, finding the encoder, and the manifest update. The
// encoder itself is not run: the gate does not assume one is installed.

#if WITH_DEV_AUTOMATION_TESTS

#include "IREncoding.h"
#include "IRRecordingFormat.h"
#include "Misc/AutomationTest.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace IREncodingTests
{
/** frames.csv lines for the given frame indices at RateHz, through the recorder's own formatting. */
TArray<FString> CsvLines(const TArray<int64>& FrameIndices, float RateHz)
{
	TArray<FString> Lines = { FIRRecordingFormat::CsvHeader() };
	for (const int64 FrameIndex : FrameIndices)
	{
		FIRFrameRecord Record;
		Record.FrameIndex = FrameIndex;
		Record.SimTimeSeconds = static_cast<double>(FrameIndex) / RateHz;
		Record.Settings.FrameRateHz = RateHz;
		Lines.Add(FIRRecordingFormat::CsvRow(Record));
	}
	return Lines;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIREncodingPresetsTest, "InfraredSensor.Encoding.Presets", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIREncodingPresetsTest::RunTest(const FString& Parameters)
{
	const EIREncodePreset Presets[] = { EIREncodePreset::H264, EIREncodePreset::H265, EIREncodePreset::FFV1 };
	for (const EIREncodePreset Preset : Presets)
	{
		const FString Arguments = FIREncoding::PresetArguments(Preset);
		const FString Name = FIREncoding::PresetName(Preset);
		for (const TCHAR* Token : { TEXT("{rate}"), TEXT("{start}"), TEXT("{frames}"), TEXT("{sensor}"), TEXT("{output}") })
		{
			TestTrue(*FString::Printf(TEXT("%s uses %s"), *Name, Token), Arguments.Contains(Token, ESearchCase::CaseSensitive));
		}
		TestTrue(*FString::Printf(TEXT("%s reads the display PNGs"), *Name), Arguments.Contains(TEXT("-i display/{sensor}_%06d.png"), ESearchCase::CaseSensitive));
		TestTrue(*FString::Printf(TEXT("%s starts at the first frame"), *Name), Arguments.Contains(TEXT("-start_number {start}"), ESearchCase::CaseSensitive));
		TestTrue(*FString::Printf(TEXT("%s reads no console input"), *Name), Arguments.StartsWith(TEXT("-nostdin "), ESearchCase::CaseSensitive));
	}
	TestTrue(TEXT("H.264 uses libx264 at 4:2:0 with even dimensions"), FIREncoding::PresetArguments(EIREncodePreset::H264).Contains(TEXT("-c:v libx264")) && FIREncoding::PresetArguments(EIREncodePreset::H264).Contains(TEXT("yuv420p")) && FIREncoding::PresetArguments(EIREncodePreset::H264).Contains(TEXT("pad=")));
	TestTrue(TEXT("H.265 uses libx265"), FIREncoding::PresetArguments(EIREncodePreset::H265).Contains(TEXT("-c:v libx265")));
	TestTrue(TEXT("FFV1 is lossless grey"), FIREncoding::PresetArguments(EIREncodePreset::FFV1).Contains(TEXT("-c:v ffv1")) && FIREncoding::PresetArguments(EIREncodePreset::FFV1).Contains(TEXT("-pix_fmt gray")));
	TestEqual(TEXT("H.264 extension"), FIREncoding::PresetExtension(EIREncodePreset::H264), FString(TEXT("mp4")));
	TestEqual(TEXT("H.265 extension"), FIREncoding::PresetExtension(EIREncodePreset::H265), FString(TEXT("mp4")));
	TestEqual(TEXT("FFV1 extension (MP4 cannot hold FFV1)"), FIREncoding::PresetExtension(EIREncodePreset::FFV1), FString(TEXT("mkv")));
	TestTrue(TEXT("Off and Custom have no built-in arguments"), FIREncoding::PresetArguments(EIREncodePreset::Off).IsEmpty() && FIREncoding::PresetArguments(EIREncodePreset::Custom).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIREncodingExpandTest, "InfraredSensor.Encoding.Expand", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIREncodingExpandTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("whole rate"), FIREncoding::FormatRate(30.0), FString(TEXT("30")));
	TestEqual(TEXT("decimal rate"), FIREncoding::FormatRate(8.7), FString(TEXT("8.7")));
	TestEqual(TEXT("single-precision rate from a sensor"), FIREncoding::FormatRate(static_cast<double>(8.7f)), FString(TEXT("8.7")));
	TestEqual(TEXT("NTSC-style rate"), FIREncoding::FormatRate(29.97), FString(TEXT("29.97")));
	TestEqual(TEXT("at most six decimals"), FIREncoding::FormatRate(1.0 / 3.0), FString(TEXT("0.333333")));

	FIREncodeInput Input;
	Input.Sensor = TEXT("Lepton_1");
	Input.RateHz = 8.7;
	Input.StartFrame = 12;
	Input.FrameCount = 44;
	TestEqual(TEXT("every token expands"), FIREncoding::ExpandArguments(TEXT("-framerate {rate} -start_number {start} -i display/{sensor}_%06d.png -frames:v {frames} {output}"), Input, TEXT("Lepton_1.mp4")),
		FString(TEXT("-framerate 8.7 -start_number 12 -i display/Lepton_1_%06d.png -frames:v 44 Lepton_1.mp4")));
	TestEqual(TEXT("a token may repeat"), FIREncoding::ExpandArguments(TEXT("{sensor}/{sensor}"), Input, TEXT("x")), FString(TEXT("Lepton_1/Lepton_1")));
	TestEqual(TEXT("other braces are kept"), FIREncoding::ExpandArguments(TEXT("-vf {unknown} {rate}"), Input, TEXT("x")), FString(TEXT("-vf {unknown} 8.7")));
	TestFalse(TEXT("the H.264 preset leaves no token unexpanded"), FIREncoding::ExpandArguments(FIREncoding::PresetArguments(EIREncodePreset::H264), Input, TEXT("Lepton_1.mp4")).Contains(TEXT("{")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIREncodingFrameListTest, "InfraredSensor.Encoding.FrameList", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIREncodingFrameListTest::RunTest(const FString& Parameters)
{
	FIREncodeInput Input;
	FString Error;
	if (TestTrue(TEXT("contiguous frames read"), FIREncoding::ReadFrameList(CsvLines({ 5, 6, 7, 8, 9 }, 8.7f), Input, Error)))
	{
		TestEqual(TEXT("first frame"), Input.StartFrame, static_cast<int64>(5));
		TestEqual(TEXT("frame count"), Input.FrameCount, static_cast<int64>(5));
		TestEqual(TEXT("frame rate from the first row"), FIREncoding::FormatRate(Input.RateHz), FString(TEXT("8.7")));
		TestEqual(TEXT("no gap"), Input.FirstGapAfter, static_cast<int64>(-1));
	}

	FIREncodeInput Gapped;
	if (TestTrue(TEXT("frames with a gap read"), FIREncoding::ReadFrameList(CsvLines({ 0, 1, 2, 5, 6, 9 }, 30.0f), Gapped, Error)))
	{
		TestEqual(TEXT("the first gap is after frame 2"), Gapped.FirstGapAfter, static_cast<int64>(2));
		TestEqual(TEXT("every row counts"), Gapped.FrameCount, static_cast<int64>(6));
	}

	TArray<FString> Blank = CsvLines({ 0, 1 }, 30.0f);
	Blank.Add(TEXT(""));
	FIREncodeInput WithBlank;
	TestTrue(TEXT("a trailing blank line is ignored"), FIREncoding::ReadFrameList(Blank, WithBlank, Error) && WithBlank.FrameCount == 2);

	FIREncodeInput Rejected;
	TestFalse(TEXT("an empty file is rejected"), FIREncoding::ReadFrameList({}, Rejected, Error));
	TestFalse(TEXT("a header without rows is rejected"), FIREncoding::ReadFrameList({ FIRRecordingFormat::CsvHeader() }, Rejected, Error));
	TestFalse(TEXT("a header without frame_index is rejected"), FIREncoding::ReadFrameList({ TEXT("a,b"), TEXT("1,2") }, Rejected, Error));
	TestFalse(TEXT("a malformed row is rejected"), FIREncoding::ReadFrameList({ FIRRecordingFormat::CsvHeader(), TEXT("x,1") }, Rejected, Error));
	TestFalse(TEXT("an unknown frame rate is rejected"), FIREncoding::ReadFrameList(CsvLines({ 0 }, 0.0f), Rejected, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIREncodingResolveTest, "InfraredSensor.Encoding.Resolve", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIREncodingResolveTest::RunTest(const FString& Parameters)
{
	const TSet<FString> Files = { TEXT("C:/Tools/ffmpeg/bin/ffmpeg.exe"), TEXT("/usr/bin/ffmpeg"), TEXT("D:/Encoders/ffmpeg7.exe") };
	const auto FileExists = [&Files](const FString& Path)
	{
		return Files.Contains(Path);
	};
	const FString WindowsPath = TEXT("C:/Windows;\"C:/Tools/ffmpeg/bin\";;C:/Other");

	TestEqual(TEXT("a bare name is found on PATH with .exe"), FIREncoding::ResolveExecutable(TEXT("ffmpeg"), WindowsPath, TEXT(";"), FileExists), FString(TEXT("C:/Tools/ffmpeg/bin/ffmpeg.exe")));
	TestEqual(TEXT("a bare name with its extension is found on PATH"), FIREncoding::ResolveExecutable(TEXT("ffmpeg.exe"), WindowsPath, TEXT(";"), FileExists), FString(TEXT("C:/Tools/ffmpeg/bin/ffmpeg.exe")));
	TestEqual(TEXT("backslashes in PATH become forward slashes"), FIREncoding::ResolveExecutable(TEXT("ffmpeg"), TEXT("C:\\Tools\\ffmpeg\\bin"), TEXT(";"), FileExists), FString(TEXT("C:/Tools/ffmpeg/bin/ffmpeg.exe")));
	TestEqual(TEXT("a colon-delimited PATH"), FIREncoding::ResolveExecutable(TEXT("ffmpeg"), TEXT("/bin:/usr/bin"), TEXT(":"), FileExists), FString(TEXT("/usr/bin/ffmpeg")));
	TestEqual(TEXT("a full path is used as it is"), FIREncoding::ResolveExecutable(TEXT("D:/Encoders/ffmpeg7.exe"), FString(), TEXT(";"), FileExists), FString(TEXT("D:/Encoders/ffmpeg7.exe")));
	TestEqual(TEXT("a full path without extension gains .exe"), FIREncoding::ResolveExecutable(TEXT(" \"D:/Encoders/ffmpeg7\" "), FString(), TEXT(";"), FileExists), FString(TEXT("D:/Encoders/ffmpeg7.exe")));
	TestTrue(TEXT("a full path that does not exist is not found"), FIREncoding::ResolveExecutable(TEXT("D:/Missing/ffmpeg.exe"), WindowsPath, TEXT(";"), FileExists).IsEmpty());
	TestTrue(TEXT("a name not on PATH is not found"), FIREncoding::ResolveExecutable(TEXT("x265"), WindowsPath, TEXT(";"), FileExists).IsEmpty());
	TestTrue(TEXT("an empty setting is not found"), FIREncoding::ResolveExecutable(TEXT("  "), WindowsPath, TEXT(";"), FileExists).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIREncodingManifestTest, "InfraredSensor.Encoding.Manifest", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIREncodingManifestTest::RunTest(const FString& Parameters)
{
	FIRRecordingSummary Summary;
	Summary.Status = TEXT("complete");
	Summary.Mode = TEXT("fixed-step");
	FIRSensorRecordingSummary SensorA;
	SensorA.Name = TEXT("SensorA");
	FIRSensorRecordingSummary SensorB;
	SensorB.Name = TEXT("SensorB");
	Summary.Sensors = { SensorA, SensorB };

	FIREncodeResult Encoded;
	Encoded.Sensor = TEXT("SensorA");
	Encoded.Status = TEXT("encoded");
	Encoded.Output = TEXT("SensorA.mp4");
	Encoded.Arguments = TEXT("-i display/SensorA_%06d.png SensorA.mp4");
	Encoded.Seconds = 2.5;

	FString Text;
	if (!TestTrue(TEXT("the encoding is added to a manifest"), FIREncoding::AddToManifest(FIRRecordingFormat::ManifestJson(Summary), TEXT("C:/Tools/ffmpeg.exe"), TEXT("H264"), { Encoded }, Text)))
	{
		return false;
	}
	TSharedPtr<FJsonObject> Json;
	if (!TestTrue(TEXT("the result is valid JSON"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) && Json.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("the session's fields are kept"), Json->GetStringField(TEXT("status")), FString(TEXT("complete")));
	const TSharedPtr<FJsonObject>* Encoder = nullptr;
	if (TestTrue(TEXT("encoder object"), Json->TryGetObjectField(TEXT("encoder"), Encoder) && Encoder))
	{
		TestEqual(TEXT("encoder executable"), (*Encoder)->GetStringField(TEXT("executable")), FString(TEXT("C:/Tools/ffmpeg.exe")));
		TestEqual(TEXT("encoder preset"), (*Encoder)->GetStringField(TEXT("preset")), FString(TEXT("H264")));
	}
	const TArray<TSharedPtr<FJsonValue>>& Sensors = Json->GetArrayField(TEXT("sensors"));
	if (TestEqual(TEXT("both sensors are kept"), Sensors.Num(), 2))
	{
		const TSharedPtr<FJsonObject>* Encoding = nullptr;
		if (TestTrue(TEXT("the encoded sensor has an encoding object"), Sensors[0]->AsObject()->TryGetObjectField(TEXT("encoding"), Encoding) && Encoding))
		{
			TestEqual(TEXT("status"), (*Encoding)->GetStringField(TEXT("status")), FString(TEXT("encoded")));
			TestEqual(TEXT("output"), (*Encoding)->GetStringField(TEXT("output")), FString(TEXT("SensorA.mp4")));
			TestEqual(TEXT("seconds"), (*Encoding)->GetNumberField(TEXT("seconds")), 2.5);
		}
		TestFalse(TEXT("a sensor without a result has no encoding object"), Sensors[1]->AsObject()->HasField(TEXT("encoding")));
	}
	FString Unused;
	TestFalse(TEXT("text that is not a manifest is rejected"), FIREncoding::AddToManifest(TEXT("{\"a\": 1}"), TEXT("x"), TEXT("H264"), {}, Unused));
	return true;
}
} // namespace IREncodingTests

#endif // WITH_DEV_AUTOMATION_TESTS
