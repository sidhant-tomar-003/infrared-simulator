#include "IRSensorInputComponent.h"
#include "IRContent.h"
#include "InfraredSensorModule.h"
#include "IRMath.h"
#include "IRSensorComponent.h"

#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "UObject/UObjectIterator.h"

namespace
{
/** Soft reference to a default input asset (loaded at BeginPlay). */
template <typename T>
TSoftObjectPtr<T> DefaultInputAsset(const TCHAR* Name)
{
	return TSoftObjectPtr<T>(FSoftObjectPath(FIRAssetPaths::InputAsset(Name)));
}

/** Direction of an axis or digital action value: +1, -1, or 0. */
float Direction(const FInputActionValue& Value)
{
	return FMath::Sign(Value.Get<float>());
}

/** Number of entries of a UENUM, without the hidden _MAX entry. */
template <typename TEnum>
int32 EnumCount()
{
	return StaticEnum<TEnum>()->NumEnums() - 1;
}
} // namespace

UIRSensorInputComponent::UIRSensorInputComponent()
{
	PrimaryComponentTick.bCanEverTick = false;

	MappingContext = DefaultInputAsset<UInputMappingContext>(FIRAssetPaths::InputMappingContext);
	ZoomAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::ZoomAction);
	GainAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::GainAction);
	LevelAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::LevelAction);
	PaletteAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::PaletteAction);
	ProviderAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::ProviderAction);
	NextSensorAction = DefaultInputAsset<UInputAction>(FIRAssetPaths::NextSensorAction);
}

void UIRSensorInputComponent::BeginPlay()
{
	Super::BeginPlay();

	APlayerController* Controller = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	const ULocalPlayer* LocalPlayer = Controller ? Controller->GetLocalPlayer() : nullptr;
	if (!LocalPlayer)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no local player; IR sensor controls are off."), *GetReadableName());
		return;
	}

	LoadedMappingContext = MappingContext.LoadSynchronous();
	UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (LoadedMappingContext && Subsystem)
	{
		Subsystem->AddMappingContext(LoadedMappingContext, MappingPriority);
	}
	else
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: mapping context %s not found; IR sensor controls have no keys."), *GetReadableName(), *MappingContext.ToString());
	}

	// An input component of our own, pushed on the controller's stack, works whatever the owner
	// is: a placed actor, a pawn (whose own input component exists only while possessed), or the
	// controller itself.
	Input = NewObject<UEnhancedInputComponent>(GetOwner(), NAME_None, RF_Transient);
	Input->RegisterComponent();
	BindAction(ZoomAction, &UIRSensorInputComponent::HandleZoom);
	BindAction(GainAction, &UIRSensorInputComponent::HandleGain);
	BindAction(LevelAction, &UIRSensorInputComponent::HandleLevel);
	BindAction(PaletteAction, &UIRSensorInputComponent::HandlePalette);
	BindAction(ProviderAction, &UIRSensorInputComponent::HandleProvider);
	BindAction(NextSensorAction, &UIRSensorInputComponent::HandleNextSensor);
	Controller->PushInputComponent(Input);
	BoundController = Controller;

	ResolveActiveSensor();
}

void UIRSensorInputComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (APlayerController* Controller = BoundController.Get())
	{
		if (Input)
		{
			Controller->PopInputComponent(Input);
		}
		const ULocalPlayer* LocalPlayer = Controller->GetLocalPlayer();
		UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
		if (Subsystem && LoadedMappingContext)
		{
			Subsystem->RemoveMappingContext(LoadedMappingContext);
		}
	}
	if (Input)
	{
		Input->DestroyComponent();
		Input = nullptr;
	}
	LoadedActions.Reset();
	BoundController = nullptr;

	Super::EndPlay(EndPlayReason);
}

void UIRSensorInputComponent::BindAction(const TSoftObjectPtr<UInputAction>& Action, void (UIRSensorInputComponent::*Handler)(const FInputActionValue&))
{
	UInputAction* Loaded = Action.LoadSynchronous();
	if (!Loaded)
	{
		UE_LOG(LogInfraredSensor, Warning, TEXT("%s: input action %s not found; that control is off."), *GetReadableName(), *Action.ToString());
		return;
	}
	LoadedActions.Add(Loaded);
	Input->BindAction(Loaded, ETriggerEvent::Triggered, this, Handler);
}

TArray<UIRSensorComponent*> UIRSensorInputComponent::GetWorldSensors() const
{
	TArray<UIRSensorComponent*> Sensors;
	const UWorld* World = GetWorld();
	for (TObjectIterator<UIRSensorComponent> It; It; ++It)
	{
		if (IsValid(*It) && !It->IsTemplate() && It->GetWorld() == World)
		{
			Sensors.Add(*It);
		}
	}
	Sensors.Sort([](const UIRSensorComponent& A, const UIRSensorComponent& B)
		{ return A.GetPathName() < B.GetPathName(); });
	return Sensors;
}

UIRSensorComponent* UIRSensorInputComponent::ResolveActiveSensor()
{
	if (!ActiveSensor.IsValid())
	{
		for (UIRSensorComponent* Sensor : GetWorldSensors())
		{
			const AActor* Owner = Sensor->GetOwner();
			if (SensorTag.IsNone() || (Owner && Owner->ActorHasTag(SensorTag)))
			{
				SetActiveSensor(Sensor);
				break;
			}
		}
	}
	return ActiveSensor.Get();
}

void UIRSensorInputComponent::SetActiveSensor(UIRSensorComponent* Sensor)
{
	if (Sensor != ActiveSensor.Get())
	{
		ActiveSensor = Sensor;
		OnActiveSensorChanged.Broadcast(Sensor);
	}
}

UIRSensorComponent* UIRSensorInputComponent::GetActiveSensor() const
{
	return ActiveSensor.Get();
}

void UIRSensorInputComponent::CycleActiveSensor()
{
	const TArray<UIRSensorComponent*> Sensors = GetWorldSensors();
	if (Sensors.Num() == 0)
	{
		return;
	}
	const int32 Current = Sensors.IndexOfByKey(ActiveSensor.Get());
	SetActiveSensor(Sensors[FIRStep::Cycle(Current == INDEX_NONE ? -1 : Current, Sensors.Num(), 1)]);
}

void UIRSensorInputComponent::HandleZoom(const FInputActionValue& Value)
{
	if (UIRSensorComponent* Sensor = ResolveActiveSensor())
	{
		Sensor->SetZoom(FIRStep::Multiplicative(Sensor->GetZoom(), Direction(Value), ZoomStepFactor, UIRSensorComponent::MinZoom));
	}
}

void UIRSensorInputComponent::HandleGain(const FInputActionValue& Value)
{
	if (UIRSensorComponent* Sensor = ResolveActiveSensor())
	{
		// A floor of 0.01 lets gain recover after being set to 0.
		Sensor->SetGain(FIRStep::Multiplicative(Sensor->GetGain(), Direction(Value), GainStepFactor, 0.01f));
	}
}

void UIRSensorInputComponent::HandleLevel(const FInputActionValue& Value)
{
	if (UIRSensorComponent* Sensor = ResolveActiveSensor())
	{
		Sensor->SetLevel(Sensor->GetLevel() + Direction(Value) * LevelStep);
	}
}

void UIRSensorInputComponent::HandlePalette(const FInputActionValue& Value)
{
	if (UIRSensorComponent* Sensor = ResolveActiveSensor())
	{
		const int32 Next = FIRStep::Cycle(static_cast<int32>(Sensor->GetPalette()), EnumCount<EIRPalette>(), 1);
		Sensor->SetPalette(static_cast<EIRPalette>(Next));
	}
}

void UIRSensorInputComponent::HandleProvider(const FInputActionValue& Value)
{
	if (UIRSensorComponent* Sensor = ResolveActiveSensor())
	{
		const int32 Next = FIRStep::Cycle(static_cast<int32>(Sensor->GetProviderMode()), EnumCount<EIRProviderMode>(), 1);
		Sensor->SetProviderMode(static_cast<EIRProviderMode>(Next));
	}
}

void UIRSensorInputComponent::HandleNextSensor(const FInputActionValue& Value)
{
	CycleActiveSensor();
}
