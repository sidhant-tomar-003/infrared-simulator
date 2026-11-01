#if WITH_DEV_AUTOMATION_TESTS

#include "IRSensorComponent.h"
#include "IRSensorTypes.h"
#include "Misc/AutomationTest.h"

#include "Engine/DataTable.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRFidelityMappingTest, "InfraredSensor.Presets.Fidelity", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRFidelityMappingTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Preview is k = 1"), FIRFidelity::SupersampleFactor(EIRFidelity::Preview), 1);
	TestEqual(TEXT("Standard is k = 2"), FIRFidelity::SupersampleFactor(EIRFidelity::Standard), 2);
	TestEqual(TEXT("Reference is k = 4"), FIRFidelity::SupersampleFactor(EIRFidelity::Reference), 4);
	TestEqual(TEXT("Custom has no factor"), FIRFidelity::SupersampleFactor(EIRFidelity::Custom), 0);
	TestTrue(TEXT("k = 2 reads as Standard"), FIRFidelity::FromSupersampleFactor(2) == EIRFidelity::Standard);
	TestTrue(TEXT("k = 3 reads as Custom"), FIRFidelity::FromSupersampleFactor(3) == EIRFidelity::Custom);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRSensorSettersTest, "InfraredSensor.Params.Setters", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRSensorSettersTest::RunTest(const FString& Parameters)
{
	// Setters only validate and store, so a component outside any world is enough.
	UIRSensorComponent* Sensor = NewObject<UIRSensorComponent>();
	const float NaN = std::numeric_limits<float>::quiet_NaN();

	Sensor->SetSensorResolution(FIntPoint(1, 99999));
	TestEqual(TEXT("resolution clamps per axis"), Sensor->GetSensorResolution(), FIntPoint(UIRSensorComponent::MinDetectorSize, UIRSensorComponent::MaxDetectorSize));

	Sensor->SetSupersampleFactor(9);
	TestEqual(TEXT("supersample factor clamps to 4"), Sensor->GetSupersampleFactor(), 4);
	Sensor->SetFidelity(EIRFidelity::Standard);
	TestEqual(TEXT("Standard fidelity sets k = 2"), Sensor->GetSupersampleFactor(), 2);
	Sensor->SetSupersampleFactor(3);
	TestTrue(TEXT("k = 3 reads as Custom fidelity"), Sensor->GetFidelity() == EIRFidelity::Custom);
	Sensor->SetFidelity(EIRFidelity::Custom);
	TestEqual(TEXT("Custom fidelity leaves k unchanged"), Sensor->GetSupersampleFactor(), 3);

	Sensor->SetFrameRateHz(0.0f);
	TestEqual(TEXT("frame rate clamps to 1 Hz"), Sensor->GetFrameRateHz(), UIRSensorComponent::MinFrameRateHz);
	Sensor->SetFrameRateHz(NaN);
	TestEqual(TEXT("NaN frame rate is ignored"), Sensor->GetFrameRateHz(), UIRSensorComponent::MinFrameRateHz);

	Sensor->SetZoomLimits(1.0f, 10.0f);
	Sensor->SetZoom(50.0f);
	TestEqual(TEXT("zoom clamps to ZoomMax"), Sensor->GetZoom(), 10.0f);
	Sensor->SetZoomLimits(5.0f, 2.0f);
	TestEqual(TEXT("an inverted zoom range collapses to the minimum"), Sensor->GetZoom(), 5.0f);
	TestEqual(TEXT("effective FOV is BaseFOV / Zoom"), Sensor->GetEffectiveFOV(), Sensor->GetBaseFOV() / 5.0f, 1e-4f);

	Sensor->SetBaseFOV(500.0f);
	TestEqual(TEXT("BaseFOV clamps to 170"), Sensor->GetBaseFOV(), UIRSensorComponent::MaxBaseFOV);

	Sensor->SetNETD(5.0f);
	TestEqual(TEXT("NETD clamps to 1 K"), Sensor->GetNETD(), UIRSensorComponent::MaxNETD);
	Sensor->SetNETD(std::numeric_limits<float>::infinity());
	TestEqual(TEXT("infinite NETD is ignored"), Sensor->GetNETD(), UIRSensorComponent::MaxNETD);

	Sensor->SetNoiseSeed(-4);
	TestEqual(TEXT("noise seed clamps to 0"), Sensor->GetNoiseSeed(), 0);
	Sensor->SetGain(-2.0f);
	TestEqual(TEXT("gain clamps to 0"), Sensor->GetGain(), 0.0f);
	Sensor->SetLevel(3.0f);
	TestEqual(TEXT("level clamps to 1"), Sensor->GetLevel(), UIRSensorComponent::MaxLevel);
	Sensor->SetThermalSpan(-1.0f);
	TestEqual(TEXT("thermal span clamps to its minimum"), Sensor->GetThermalSpan(), UIRSensorComponent::MinThermalSpan);

	Sensor->SetPalette(EIRPalette::BlackHot);
	TestTrue(TEXT("palette is set"), Sensor->GetPalette() == EIRPalette::BlackHot);
	return true;
}

#if WITH_EDITOR

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRSensorPresetCsvTest, "InfraredSensor.Presets.Csv", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRSensorPresetCsvTest::RunTest(const FString& Parameters)
{
	// The committed CSV is the source of truth (docs/design.md section 9.1); this parses it the
	// way the DataTable import does, without needing the imported asset.
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("InfraredSensor"));
	if (!TestTrue(TEXT("plugin found"), Plugin.IsValid()))
	{
		return false;
	}
	const FString CsvPath = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Data/Sensors/SensorPresets.csv"));
	FString Csv;
	if (!TestTrue(TEXT("SensorPresets.csv loads"), FFileHelper::LoadFileToString(Csv, *CsvPath)))
	{
		return false;
	}

	UDataTable* Table = NewObject<UDataTable>();
	Table->RowStruct = FIRSensorPresetRow::StaticStruct();
	const TArray<FString> Problems = Table->CreateTableFromCSVString(Csv);
	TestEqual(TEXT("CSV imports without problems"), Problems.Num(), 0);
	for (const FString& Problem : Problems)
	{
		AddError(Problem);
	}

	const TArray<FName> Expected = { TEXT("Lepton35"), TEXT("BosonPlus640_50"), TEXT("ZenmuseH30T") };
	TestEqual(TEXT("three presets"), Table->GetRowNames().Num(), Expected.Num());

	for (const FName& Name : Expected)
	{
		const FIRSensorPresetRow* Row = Table->FindRow<FIRSensorPresetRow>(Name, TEXT("Presets.Csv"), false);
		if (!TestNotNull(*FString::Printf(TEXT("row %s exists"), *Name.ToString()), Row))
		{
			continue;
		}
		// Every value must lie in the range the sensor accepts, so applying a preset never clamps.
		TestTrue(*FString::Printf(TEXT("%s detector in range"), *Name.ToString()), Row->DetectorX >= UIRSensorComponent::MinDetectorSize && Row->DetectorX <= UIRSensorComponent::MaxDetectorSize && Row->DetectorY >= UIRSensorComponent::MinDetectorSize && Row->DetectorY <= UIRSensorComponent::MaxDetectorSize);
		TestTrue(*FString::Printf(TEXT("%s frame rate in range"), *Name.ToString()), Row->FrameRateHz >= UIRSensorComponent::MinFrameRateHz && Row->FrameRateHz <= UIRSensorComponent::MaxFrameRateHz);
		TestTrue(*FString::Printf(TEXT("%s NETD in range"), *Name.ToString()), Row->NETD_K > 0.0f && Row->NETD_K <= UIRSensorComponent::MaxNETD);
		TestTrue(*FString::Printf(TEXT("%s HFOV in range"), *Name.ToString()), Row->HFOVDeg >= UIRSensorComponent::MinBaseFOV && Row->HFOVDeg <= UIRSensorComponent::MaxBaseFOV);
		TestFalse(*FString::Printf(TEXT("%s cites a source"), *Name.ToString()), Row->Source.IsEmpty());
	}

	// The component's C++ defaults are the default preset (NFR-8: defaults are the C++ initializers).
	const UIRSensorComponent* Defaults = GetDefault<UIRSensorComponent>();
	const FIRSensorPresetRow* DefaultRow = Table->FindRow<FIRSensorPresetRow>(Defaults->GetSensorPreset(), TEXT("Presets.Csv"), false);
	if (TestNotNull(TEXT("default preset is a row"), DefaultRow))
	{
		TestEqual(TEXT("default resolution matches the default preset"), Defaults->GetSensorResolution(), FIntPoint(DefaultRow->DetectorX, DefaultRow->DetectorY));
		TestEqual(TEXT("default frame rate matches the default preset"), Defaults->GetFrameRateHz(), DefaultRow->FrameRateHz);
		TestEqual(TEXT("default NETD matches the default preset"), Defaults->GetNETD(), DefaultRow->NETD_K);
		TestEqual(TEXT("default BaseFOV matches the default preset"), Defaults->GetBaseFOV(), DefaultRow->HFOVDeg);
	}
	return true;
}

#endif // WITH_EDITOR

#endif // WITH_DEV_AUTOMATION_TESTS
