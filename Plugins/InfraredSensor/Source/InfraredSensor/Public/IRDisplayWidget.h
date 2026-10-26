#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "IRFrameSink.h"
#include "IRSensorTypes.h" // EIRDisplayFilter
#include "IRDisplayWidget.generated.h"

class UImage;
class UIRSensorComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UTexture;

/**
 * Display sink (docs/design.md section 6.3, FR-25): shows one sensor's display target in an
 * Image, upscaled with nearest or bilinear filtering. Base class of WBP_IRDisplay, whose Image
 * must be named SensorImage. The sensor is chosen with SetSensor, or else at construction: the
 * first sensor whose owning actor has SensorTag, or the first sensor in the world when the tag
 * is empty. The image is drawn through DisplayMaterial (M_IRDisplayUI), which ignores the
 * target's alpha.
 */
UCLASS(Abstract)
class INFRAREDSENSOR_API UIRDisplayWidget : public UUserWidget, public IIRFrameSink
{
	GENERATED_BODY()

public:
	UIRDisplayWidget(const FObjectInitializer& ObjectInitializer);

	/** Shows this sensor, replacing the current one. Null shows nothing. */
	UFUNCTION(BlueprintCallable, Category = "IR Display")
	void SetSensor(UIRSensorComponent* NewSensor);

	UFUNCTION(BlueprintPure, Category = "IR Display")
	UIRSensorComponent* GetSensor() const;

	/** Sets the upscaling filter; applies immediately. */
	UFUNCTION(BlueprintCallable, Category = "IR Display")
	void SetFilter(EIRDisplayFilter NewFilter);

	//~ IIRFrameSink
	virtual void OnSensorFrame(const FIRSensorFrame& Frame) override;

protected:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;

	/** Image the sensor is shown in. The widget Blueprint must contain an Image with this name. */
	UPROPERTY(meta = (BindWidget))
	TObjectPtr<UImage> SensorImage;

	/** Actor tag of the sensor to show when none is set; empty shows the first sensor in the world. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Display", meta = (ExposeOnSpawn = "true"))
	FName SensorTag;

	/** Upscaling filter. Nearest keeps detectors sharp, as a real display at integer zoom does. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Display", meta = (ExposeOnSpawn = "true"))
	EIRDisplayFilter Filter = EIRDisplayFilter::Nearest;

	/** User-interface material that samples the display target (M_IRDisplayUI). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Display")
	TObjectPtr<UMaterialInterface> DisplayMaterial;

private:
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> DisplayMID;

	TWeakObjectPtr<UIRSensorComponent> Sensor;

	UIRSensorComponent* FindSensorByTag() const;
	void EnsureMaterial();
	void ApplyFilter();
	void BindTexture(UTexture* Texture);
};
