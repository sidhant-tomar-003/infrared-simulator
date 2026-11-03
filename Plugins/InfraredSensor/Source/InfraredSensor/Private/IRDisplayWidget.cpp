#include "IRDisplayWidget.h"
#include "IRContent.h"
#include "IRSensorComponent.h"
#include "InfraredSensorModule.h"

#include "Components/Image.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "MaterialTypes.h" // FHashedMaterialParameterInfo
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "UObject/UObjectIterator.h"

UIRDisplayWidget::UIRDisplayWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> DefaultDisplayMaterial(FIRAssetPaths::DisplayMaterial);
	DisplayMaterial = DefaultDisplayMaterial.Object;
}

void UIRDisplayWidget::NativeConstruct()
{
	Super::NativeConstruct();

	EnsureMaterial();
	if (!Sensor.IsValid())
	{
		SetSensor(FindSensorByTag());
	}
}

void UIRDisplayWidget::NativeDestruct()
{
	SetSensor(nullptr);
	Super::NativeDestruct();
}

void UIRDisplayWidget::SetSensor(UIRSensorComponent* NewSensor)
{
	if (UIRSensorComponent* Old = Sensor.Get())
	{
		Old->RemoveFrameSink(this);
	}

	Sensor = NewSensor;
	BindTexture(nullptr);

	if (NewSensor)
	{
		NewSensor->AddFrameSink(this);

		// The target exists once the sensor has begun play; otherwise the first frame binds it.
		BindTexture(NewSensor->GetDisplayTarget());
	}
}

UIRSensorComponent* UIRDisplayWidget::GetSensor() const
{
	return Sensor.Get();
}

void UIRDisplayWidget::SetFilter(EIRDisplayFilter NewFilter)
{
	Filter = NewFilter;
	ApplyFilter();
}

void UIRDisplayWidget::OnSensorFrame(const FIRSensorFrame& Frame)
{
	BindTexture(Frame.DisplayTarget);
}

UIRSensorComponent* UIRDisplayWidget::FindSensorByTag() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	for (TObjectIterator<UIRSensorComponent> It; It; ++It)
	{
		UIRSensorComponent* Candidate = *It;
		if (!IsValid(Candidate) || Candidate->GetWorld() != World || Candidate->IsTemplate())
		{
			continue;
		}
		const AActor* Owner = Candidate->GetOwner();
		if (SensorTag.IsNone() || (Owner && Owner->ActorHasTag(SensorTag)))
		{
			return Candidate;
		}
	}

	UE_LOG(LogInfraredSensor, Warning, TEXT("%s: no IR sensor found%s."), *GetName(), SensorTag.IsNone() ? TEXT("") : *FString::Printf(TEXT(" with actor tag '%s'"), *SensorTag.ToString()));
	return nullptr;
}

void UIRDisplayWidget::EnsureMaterial()
{
	if (DisplayMID || !DisplayMaterial || !SensorImage)
	{
		return;
	}

	DisplayMID = UMaterialInstanceDynamic::Create(DisplayMaterial.Get(), this);
	SensorImage->SetBrushFromMaterial(DisplayMID);
	ApplyFilter();
}

void UIRDisplayWidget::ApplyFilter()
{
	if (DisplayMID)
	{
		DisplayMID->SetScalarParameterValue(FIRMaterialParams::NearestFilter, Filter == EIRDisplayFilter::Nearest ? 1.0f : 0.0f);
	}
}

void UIRDisplayWidget::BindTexture(UTexture* Texture)
{
	EnsureMaterial();
	if (!DisplayMID)
	{
		return;
	}

	UTexture* Current = nullptr;
	DisplayMID->GetTextureParameterValue(FHashedMaterialParameterInfo(FName(FIRMaterialParams::Display)), Current);
	if (Texture && Texture != Current)
	{
		DisplayMID->SetTextureParameterValue(FIRMaterialParams::Display, Texture);
	}
	SensorImage->SetVisibility(Sensor.IsValid() ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Hidden);
}
