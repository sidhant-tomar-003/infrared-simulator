#include "IRSensorSettings.h"
#include "IRContent.h"

#include "Engine/DataTable.h"
#include "Misc/Paths.h"

UIRSensorSettings::UIRSensorSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("IR Sensor");
	SensorPresetTable = TSoftObjectPtr<UDataTable>(FSoftObjectPath(FIRAssetPaths::SensorPresets));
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
