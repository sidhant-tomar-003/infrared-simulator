#include "InfraredSensorActor.h"
#include "InfraredSensorMath.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"

AInfraredSensor::AInfraredSensor()
{
	PrimaryActorTick.bCanEverTick = true;

	CaptureComponent = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("CaptureComponent"));
	RootComponent = CaptureComponent;

	// Final Color (LDR) so the IR post-process material is applied and the output is opaque.
	CaptureComponent->CaptureSource = CaptureSource;
	CaptureComponent->bCaptureEveryFrame = true;
	CaptureComponent->bCaptureOnMovement = false;
}

void AInfraredSensor::BeginPlay()
{
	Super::BeginPlay();

	EnsureRenderTarget();
	ApplyMaterialToCapture();
	UpdateParameterCollection();
}

void AInfraredSensor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	TimeSeconds += DeltaSeconds;

	EnsureRenderTarget();

	CaptureComponent->CaptureSource = CaptureSource;
	CaptureComponent->bCaptureEveryFrame = bCaptureEveryFrame;
	CaptureComponent->FOVAngle = FInfraredSensorMath::ComputeFOV(BaseFOV, Zoom, ZoomMin, ZoomMax);

	UpdateParameterCollection();
}

void AInfraredSensor::EnsureRenderTarget()
{
	const int32 Width = FMath::Max(1, SensorResolution.X);
	const int32 Height = FMath::Max(1, SensorResolution.Y);

	if (RenderTarget)
	{
		if (RenderTarget->SizeX != Width || RenderTarget->SizeY != Height)
		{
			RenderTarget->ResizeTarget(Width, Height);
		}
	}
	else
	{
		RenderTarget = UKismetRenderingLibrary::CreateRenderTarget2D(this, Width, Height, RTF_RGBA16f);
	}

	if (CaptureComponent->TextureTarget != RenderTarget)
	{
		CaptureComponent->TextureTarget = RenderTarget;
	}
}

void AInfraredSensor::ApplyMaterialToCapture()
{
	CaptureComponent->PostProcessSettings.WeightedBlendables.Array.Empty();
	if (PostProcessMaterial)
	{
		CaptureComponent->PostProcessSettings.AddBlendable(PostProcessMaterial.Get(), 1.0f);
	}
}

void AInfraredSensor::UpdateParameterCollection()
{
	if (!ParameterCollection)
	{
		return;
	}

	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Time"), TimeSeconds);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("NETD"), NETD);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("PaletteIndex"), static_cast<float>(PaletteIndex));
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Gain"), Gain);
	UKismetMaterialLibrary::SetScalarParameterValue(this, ParameterCollection, TEXT("Level"), Level);
}
