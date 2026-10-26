#pragma once

#include "CoreMinimal.h"
#include "Engine/DataTable.h"
#include "InfraredScenarioTypes.generated.h"

/** Temperature provider selection, a per-sensor parameter (the ProviderMode scalar of M_IRSignal, 0/1/2). */
UENUM(BlueprintType)
enum class EIRProviderMode : uint8
{
	Stencil UMETA(DisplayName = "Stencil class (default)"),
	Material UMETA(DisplayName = "Material-authored"),
	ZeroTouch UMETA(DisplayName = "Zero-touch GBuffer")
};

/**
 * One stencil class in a scenario profile. Authored as a committed CSV and imported into a
 * DataTable; the CSV is the source of truth (docs/design.md sections 3.2 and 13). The row
 * carries delta-T and emissivity; the solar and thermal-inertia fields arrive with the
 * time-of-day terms (docs/design.md section 3.5).
 */
USTRUCT(BlueprintType)
struct FIRScenarioClassRow : public FTableRowBase
{
	GENERATED_BODY()

	/** Custom Stencil integer this class is tagged with. Class 0 is the default background. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Scenario")
	int32 Stencil = 0;

	/** Human-readable class name, for authoring and review only. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Scenario")
	FName ClassName;

	/** Apparent temperature offset from ambient, in degrees. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Scenario")
	float DeltaTFromAmbient = 0.0f;

	/** Surface emissivity in [0,1]. Carried now; consumed by the radiance stage (docs/design.md section 3.6). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "IR Scenario", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Emissivity = 1.0f;
};

/**
 * Pure helpers for turning profile rows into the per-class lookup the post-process samples.
 * Kept free of engine-rendering state so the packing is unit-tested, mirroring the split used
 * by FInfraredSensorMath.
 */
struct FIRScenarioProfile
{
	/**
     * Pack class rows into a dense per-stencil lookup. The output is indexed by stencil value
     * (index i is stencil i), sized to (max stencil + 1). Each entry is
     * (DeltaTFromAmbient, Emissivity, 0, 0); the B and A channels are reserved for the time-of-day terms.
     * Indices with no row default to the stencil-0 background row when present, else zero, so a
     * gap in the class numbering still reads as background rather than undefined. Rows with a
     * negative stencil are skipped. An empty input yields an empty lookup.
     */
	static void BuildClassLUT(const TArray<FIRScenarioClassRow>& Rows, TArray<FVector4f>& OutLUT)
	{
		OutLUT.Reset();

		int32 MaxStencil = -1;
		const FIRScenarioClassRow* Background = nullptr;
		for (const FIRScenarioClassRow& Row : Rows)
		{
			if (Row.Stencil < 0)
			{
				continue;
			}
			MaxStencil = FMath::Max(MaxStencil, Row.Stencil);
			if (Row.Stencil == 0)
			{
				Background = &Row;
			}
		}

		if (MaxStencil < 0)
		{
			return;
		}

		const FVector4f Default = Background
									  ? FVector4f(Background->DeltaTFromAmbient, Background->Emissivity, 0.0f, 0.0f)
									  : FVector4f(0.0f, 0.0f, 0.0f, 0.0f);

		OutLUT.Init(Default, MaxStencil + 1);
		for (const FIRScenarioClassRow& Row : Rows)
		{
			if (Row.Stencil >= 0)
			{
				OutLUT[Row.Stencil] = FVector4f(Row.DeltaTFromAmbient, Row.Emissivity, 0.0f, 0.0f);
			}
		}
	}
};
