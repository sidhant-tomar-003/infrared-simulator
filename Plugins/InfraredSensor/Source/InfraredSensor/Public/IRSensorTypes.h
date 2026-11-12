#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"      // FTableRowBase
#include "InfraredScenarioTypes.h" // EIRProviderMode
#include "IRSensorTypes.generated.h"

class UIRSensorComponent;
class UTextureRenderTarget2D;

/** How a display widget upscales the detector image (FR-25). */
UENUM(BlueprintType)
enum class EIRDisplayFilter : uint8
{
	/** Each detector is a sharp square, the raw sensor look. */
	Nearest UMETA(DisplayName = "Nearest"),
	/** Bilinear interpolation between detectors. */
	Bilinear UMETA(DisplayName = "Bilinear")
};

/** Display palette (docs/design.md section 4.7). Ironbow arrives in Phase 8. */
UENUM(BlueprintType)
enum class EIRPalette : uint8
{
	WhiteHot = 0 UMETA(DisplayName = "White-hot"),
	BlackHot = 1 UMETA(DisplayName = "Black-hot")
};

/**
 * Fidelity preset (docs/design.md section 9.2): a named supersample factor, chosen
 * independently of the sensor preset. Custom is reported for factors no preset uses.
 */
UENUM(BlueprintType)
enum class EIRFidelity : uint8
{
	Preview UMETA(DisplayName = "Preview (k = 1)"),
	Standard UMETA(DisplayName = "Standard (k = 2)"),
	Reference UMETA(DisplayName = "Reference (k = 4)"),
	Custom UMETA(DisplayName = "Custom")
};

/** Pure mapping between fidelity presets and supersample factors, unit-tested. */
struct FIRFidelity
{
	/** Supersample factor of a preset; Custom has none and returns 0. */
	static int32 SupersampleFactor(EIRFidelity Fidelity)
	{
		switch (Fidelity)
		{
			case EIRFidelity::Preview:
				return 1;
			case EIRFidelity::Standard:
				return 2;
			case EIRFidelity::Reference:
				return 4;
			default:
				return 0;
		}
	}

	/** Preset whose factor is K, or Custom. */
	static EIRFidelity FromSupersampleFactor(int32 K)
	{
		switch (K)
		{
			case 1:
				return EIRFidelity::Preview;
			case 2:
				return EIRFidelity::Standard;
			case 4:
				return EIRFidelity::Reference;
			default:
				return EIRFidelity::Custom;
		}
	}
};

/**
 * One sensor preset (docs/design.md section 9.1), from a camera datasheet. Authored in the
 * committed CSV Data/Sensors/SensorPresets.csv and imported into Sensors/DT_SensorPresets;
 * the CSV is the source of truth. Column names match the property names.
 */
USTRUCT(BlueprintType)
struct INFRAREDSENSOR_API FIRSensorPresetRow : public FTableRowBase
{
	GENERATED_BODY()

	/** Detector columns. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	int32 DetectorX = 640;

	/** Detector rows. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	int32 DetectorY = 512;

	/** Pixel pitch in micrometres. Carried for the optics model (Phase 8); not used yet. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	float PixelPitchUm = 12.0f;

	/** Output frame rate in Hz. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	float FrameRateHz = 30.0f;

	/** Noise-equivalent temperature difference in kelvin (the datasheet's upper bound). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	float NETD_K = 0.03f;

	/** Horizontal field of view in degrees. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	float HFOVDeg = 50.0f;

	/** Datasheet the values come from, for review. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Preset")
	FString Source;
};

/**
 * The parameters a sensor frame was rendered with (docs/design.md section 6.4, FR-35): the
 * values written to each row of a recording's frames.csv and to its manifest.
 */
USTRUCT(BlueprintType)
struct INFRAREDSENSOR_API FIRSensorSnapshot
{
	GENERATED_BODY()

	/** Sensor preset last applied (a row of the preset table). */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	FName SensorPreset;

	/** Detector resolution. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	FIntPoint Detector = FIntPoint(640, 512);

	/** Supersample factor actually rendered (after the render-pixel cap). */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	int32 SupersampleFactor = 1;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float FrameRateHz = 30.0f;

	/** Effective horizontal field of view in degrees (BaseFOV / Zoom). */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float HorizontalFovDeg = 50.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	EIRProviderMode Provider = EIRProviderMode::Stencil;

	/** Name of the environment's scenario profile; empty when there is no environment or profile. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	FString Profile;

	/** Ambient temperature in degrees Celsius; NaN when the world has no environment. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float AmbientC = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float NETD = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float Gain = 1.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float Level = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float ThermalSpan = 60.0f;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	EIRPalette Palette = EIRPalette::WhiteHot;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	int32 NoiseSeed = 0;

	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	bool bTrimCapture = true;
};

/**
 * One rendered sensor frame, passed to every frame sink (docs/design.md section 6.3). The
 * targets are the sensor's own and are overwritten by the next frame, so a sink that keeps
 * data must copy or read it back before then (the disk sink enqueues its read-back right
 * after the frame's draws).
 */
USTRUCT(BlueprintType)
struct INFRAREDSENSOR_API FIRSensorFrame
{
	GENERATED_BODY()

	/** Sensor that rendered the frame. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	TObjectPtr<UIRSensorComponent> Sensor;

	/** Frame index on the sensor's own clock (docs/design.md section 5.1). */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	int64 FrameIndex = 0;

	/** Simulation time of the frame, in seconds. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	double SimTimeSeconds = 0.0;

	/** Sensor pose in world space when the frame was captured. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	FTransform Pose;

	/** Horizontal field of view of the frame, in degrees. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	float HorizontalFovDeg = 0.0f;

	/** Display output: palette applied, detector resolution. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	TObjectPtr<UTextureRenderTarget2D> DisplayTarget;

	/** Radiometric output: R apparent temperature (K), G class ID, B range (m), detector resolution. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	TObjectPtr<UTextureRenderTarget2D> RadiometricTarget;

	/** Parameters the frame was rendered with. */
	UPROPERTY(BlueprintReadOnly, Category = "IR Sensor|Frame")
	FIRSensorSnapshot Settings;
};
