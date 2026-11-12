#include "IRSensorSettings.h"
#include "IRContent.h"
#include "IREncoding.h"

#include "Engine/DataTable.h"
#include "Misc/Paths.h"

UIRSensorSettings::UIRSensorSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("IR Sensor");
	SensorPresetTable = TSoftObjectPtr<UDataTable>(FSoftObjectPath(FIRAssetPaths::SensorPresets));
	CustomEncodeArguments = FIREncoding::PresetArguments(EIREncodePreset::H264);
}

FString UIRSensorSettings::GetEncodeArguments() const
{
	return EncodePreset == EIREncodePreset::Custom ? CustomEncodeArguments : FIREncoding::PresetArguments(EncodePreset);
}

FString UIRSensorSettings::GetEncodeExtension() const
{
	if (EncodePreset != EIREncodePreset::Custom)
	{
		return FIREncoding::PresetExtension(EncodePreset);
	}
	FString Extension = CustomEncodeExtension.TrimStartAndEnd();
	Extension.RemoveFromStart(TEXT("."));
	return Extension.IsEmpty() ? FString(TEXT("mp4")) : Extension;
}

int64 UIRSensorSettings::GetMaxRenderPixels() const
{
	return static_cast<int64>(FMath::Max(0.25f, MaxRenderMegapixels) * 1000000.0);
}

FString UIRSensorSettings::GetOutputRoot() const
{
	const FString Root = OutputRoot.TrimStartAndEnd();
	if (Root.IsEmpty())
	{
		return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("IRRecordings")));
	}
	return FPaths::IsRelative(Root) ? FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), Root)) : Root;
}

UDataTable* UIRSensorSettings::LoadSensorPresetTable() const
{
	return SensorPresetTable.LoadSynchronous();
}
