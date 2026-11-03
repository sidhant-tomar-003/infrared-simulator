#pragma once

#include "CoreMinimal.h"

/**
 * Names of the plugin content the C++ depends on (docs/asset-reference.md). Each name is
 * written once, here; the code uses these constants and the InfraredSensor.Assets tests check
 * the assets against them, so renaming an asset or a material parameter on one side only
 * fails the gate instead of producing a silently wrong image.
 */

/** Object paths of the assets the C++ references by default. */
struct FIRAssetPaths
{
	static constexpr const TCHAR* SignalMaterial = TEXT("/InfraredSensor/M_IRSignal.M_IRSignal");
	static constexpr const TCHAR* SensorStageMaterial = TEXT("/InfraredSensor/M_IRSensorStage.M_IRSensorStage");
	static constexpr const TCHAR* DisplayMaterial = TEXT("/InfraredSensor/M_IRDisplayUI.M_IRDisplayUI");
	static constexpr const TCHAR* WorldParameters = TEXT("/InfraredSensor/MPC_IRWorld.MPC_IRWorld");
	static constexpr const TCHAR* ForestScenario = TEXT("/InfraredSensor/Scenarios/DT_Scenario_Forest.DT_Scenario_Forest");
	static constexpr const TCHAR* SensorPresets = TEXT("/InfraredSensor/Sensors/DT_SensorPresets.DT_SensorPresets");

	/** Folder of the default input assets; each asset's object path is Folder/Name.Name. */
	static constexpr const TCHAR* InputFolder = TEXT("/InfraredSensor/Input");
	static constexpr const TCHAR* InputMappingContext = TEXT("IMC_IRSensorDefault");
	static constexpr const TCHAR* ZoomAction = TEXT("IA_IRZoom");
	static constexpr const TCHAR* GainAction = TEXT("IA_IRGain");
	static constexpr const TCHAR* LevelAction = TEXT("IA_IRLevel");
	static constexpr const TCHAR* PaletteAction = TEXT("IA_IRPaletteCycle");
	static constexpr const TCHAR* ProviderAction = TEXT("IA_IRProviderCycle");
	static constexpr const TCHAR* NextSensorAction = TEXT("IA_IRNextSensor");

	/** Object path of an input asset in InputFolder. */
	static FString InputAsset(const TCHAR* Name)
	{
		return FString::Printf(TEXT("%s/%s.%s"), InputFolder, Name, Name);
	}
};

/** Parameter names the C++ sets on the plugin's materials and collection. */
struct FIRMaterialParams
{
	// Stage 1, M_IRSignal (docs/asset-reference.md section 2.1).
	static constexpr const TCHAR* TanHalfFovX = TEXT("TanHalfFovX");
	static constexpr const TCHAR* TanHalfFovY = TEXT("TanHalfFovY");
	static constexpr const TCHAR* ProviderMode = TEXT("ProviderMode");
	static constexpr const TCHAR* ThermalSpan = TEXT("ThermalSpan");
	static constexpr const TCHAR* NumClasses = TEXT("NumClasses");
	static constexpr const TCHAR* ClassLUT = TEXT("ClassLUT");

	// Stage 2, M_IRSensorStage (section 2.2); ThermalSpan is shared with stage 1.
	static constexpr const TCHAR* Signal = TEXT("Signal");
	static constexpr const TCHAR* DetectorX = TEXT("DetectorX");
	static constexpr const TCHAR* DetectorY = TEXT("DetectorY");
	static constexpr const TCHAR* SupersampleFactor = TEXT("SupersampleFactor");
	static constexpr const TCHAR* FrameIndex = TEXT("FrameIndex");
	static constexpr const TCHAR* NoiseSeed = TEXT("NoiseSeed");
	static constexpr const TCHAR* NETD = TEXT("NETD");
	static constexpr const TCHAR* Gain = TEXT("Gain");
	static constexpr const TCHAR* Level = TEXT("Level");
	static constexpr const TCHAR* PaletteIndex = TEXT("PaletteIndex");
	static constexpr const TCHAR* OutputMode = TEXT("OutputMode");

	// Display widget material, M_IRDisplayUI (section 4.1).
	static constexpr const TCHAR* Display = TEXT("Display");
	static constexpr const TCHAR* NearestFilter = TEXT("NearestFilter");

	// World collection, MPC_IRWorld (section 1).
	static constexpr const TCHAR* AmbientTemp = TEXT("AmbientTemp");

	// Complete parameter sets of each asset: the tests require exactly these, no more, no fewer.
	static constexpr const TCHAR* SignalScalars[] = { TanHalfFovX, TanHalfFovY, ProviderMode, ThermalSpan, NumClasses };
	static constexpr const TCHAR* SignalTextures[] = { ClassLUT };
	static constexpr const TCHAR* StageScalars[] = { DetectorX, DetectorY, SupersampleFactor, FrameIndex, NoiseSeed, NETD, Gain, Level, ThermalSpan, PaletteIndex, OutputMode };
	static constexpr const TCHAR* StageTextures[] = { Signal };
	static constexpr const TCHAR* DisplayScalars[] = { NearestFilter };
	static constexpr const TCHAR* DisplayTextures[] = { Display };
	static constexpr const TCHAR* WorldScalars[] = { AmbientTemp };
};
