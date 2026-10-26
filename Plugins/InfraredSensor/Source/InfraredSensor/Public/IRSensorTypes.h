#pragma once

#include "CoreMinimal.h"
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

/**
 * One rendered sensor frame, passed to every frame sink (docs/design.md section 6.3). The
 * targets are the sensor's own and are overwritten by the next frame, so a sink that keeps
 * data must copy or read it back before then. The parameter snapshot arrives with the disk
 * sink (Phase 5).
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
};
