#include "IRSensorSettings.h"

#include "Engine/DataTable.h"

UIRSensorSettings::UIRSensorSettings()
{
	CategoryName = TEXT("Plugins");
	SectionName = TEXT("IR Sensor");
	SensorPresetTable = TSoftObjectPtr<UDataTable>(FSoftObjectPath(TEXT("/InfraredSensor/Sensors/DT_SensorPresets.DT_SensorPresets")));
}

int64 UIRSensorSettings::GetMaxRenderPixels() const
{
	return static_cast<int64>(FMath::Max(0.25f, MaxRenderMegapixels) * 1000000.0);
}

UDataTable* UIRSensorSettings::LoadSensorPresetTable() const
{
	return SensorPresetTable.LoadSynchronous();
}
