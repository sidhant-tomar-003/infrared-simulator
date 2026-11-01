#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "IRSensorInputComponent.generated.h"

class APlayerController;
class UEnhancedInputComponent;
class UInputAction;
class UInputMappingContext;
class UIRSensorComponent;
struct FInputActionValue;

/**
 * Default live controls for IR sensors (docs/design.md section 7.3, FR-29). Add it to any actor
 * in the level (the IR Sensor actor, a pawn, a player controller). At BeginPlay it adds the
 * mapping context to the first local player and pushes its own input component, so it works
 * whatever the owner is. Each action calls the active sensor's validated API: zoom, gain, and
 * level step; palette and provider cycle; the next action makes the next sensor in the world
 * active. Bindings are rebindable in the mapping context asset; the assets are referenced
 * softly and loaded at BeginPlay, so a missing one only disables its control. Gain-control and
 * recording actions join in Phases 8 and 5.
 */
UCLASS(ClassGroup = (InfraredSensor), meta = (BlueprintSpawnableComponent, DisplayName = "IR Sensor Input"))
class INFRAREDSENSOR_API UIRSensorInputComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UIRSensorInputComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Raised when the active sensor changes, so a display can follow it (UIRDisplayWidget::SetSensor). */
	DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnIRActiveSensorChanged, UIRSensorComponent*, Sensor);

	UPROPERTY(BlueprintAssignable, Category = "IR Sensor Input")
	FOnIRActiveSensorChanged OnActiveSensorChanged;

	/** Makes this sensor the one the controls act on. */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor Input")
	void SetActiveSensor(UIRSensorComponent* Sensor);

	UFUNCTION(BlueprintPure, Category = "IR Sensor Input")
	UIRSensorComponent* GetActiveSensor() const;

	/** Makes the next sensor in the world active (ordered by name, wrapping around). */
	UFUNCTION(BlueprintCallable, Category = "IR Sensor Input")
	void CycleActiveSensor();

protected:
	/** Actor tag of the sensor to control first; empty takes the first sensor in the world. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Input")
	FName SensorTag;

	/** Mapping context with the default keys (Input/IMC_IRSensorDefault). */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputMappingContext> MappingContext;

	/** Priority of the mapping context; higher wins over the project's own contexts. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	int32 MappingPriority = 1;

	/** Axis 1D: positive zooms in, negative zooms out; one step per trigger. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> ZoomAction;

	/** Axis 1D: positive raises gain, negative lowers it; one step per trigger. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> GainAction;

	/** Axis 1D: positive raises level, negative lowers it; one step per trigger. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> LevelAction;

	/** Digital: next palette. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> PaletteAction;

	/** Digital: next temperature provider. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> ProviderAction;

	/** Digital: next sensor in the world. */
	UPROPERTY(EditAnywhere, Category = "IR Sensor Input|Assets")
	TSoftObjectPtr<UInputAction> NextSensorAction;

	/** Zoom factor per step (multiplicative, so steps feel even across the zoom range). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Input|Steps", meta = (ClampMin = "1.01", ClampMax = "4.0"))
	float ZoomStepFactor = 1.1f;

	/** Gain factor per step (multiplicative). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Input|Steps", meta = (ClampMin = "1.01", ClampMax = "4.0"))
	float GainStepFactor = 1.1f;

	/** Level change per step, in display units (the display range is 0 to 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Sensor Input|Steps", meta = (ClampMin = "0.001", ClampMax = "0.5"))
	float LevelStep = 0.02f;

private:
	UPROPERTY(Transient)
	TObjectPtr<UEnhancedInputComponent> Input;

	/** Mapping context as loaded, so EndPlay removes the same object it added. */
	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> LoadedMappingContext;

	/** Actions as loaded, kept referenced while bound. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInputAction>> LoadedActions;

	TWeakObjectPtr<UIRSensorComponent> ActiveSensor;
	TWeakObjectPtr<APlayerController> BoundController;

	/** Sensors in this world, ordered by path name so cycling is stable. */
	TArray<UIRSensorComponent*> GetWorldSensors() const;
	UIRSensorComponent* ResolveActiveSensor();
	void BindAction(const TSoftObjectPtr<UInputAction>& Action, void (UIRSensorInputComponent::*Handler)(const FInputActionValue&));

	void HandleZoom(const FInputActionValue& Value);
	void HandleGain(const FInputActionValue& Value);
	void HandleLevel(const FInputActionValue& Value);
	void HandlePalette(const FInputActionValue& Value);
	void HandleProvider(const FInputActionValue& Value);
	void HandleNextSensor(const FInputActionValue& Value);
};
