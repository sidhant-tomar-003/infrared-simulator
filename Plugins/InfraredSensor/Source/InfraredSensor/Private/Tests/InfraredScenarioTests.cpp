#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InfraredScenarioTypes.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRScenarioBuildLUTTest, "InfraredSensor.Scenario.BuildClassLUT",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRScenarioBuildLUTTest::RunTest(const FString& Parameters)
{
	// A forest-like set authored out of order, with a gap at stencils 2 and 3.
	TArray<FIRScenarioClassRow> Rows;
	auto Add = [&Rows](int32 S, float D, float E)
	{
		FIRScenarioClassRow Row;
		Row.Stencil = S;
		Row.DeltaTFromAmbient = D;
		Row.Emissivity = E;
		Rows.Add(Row);
	};
	Add(5, 80.0f, 0.90f);
	Add(0, 6.0f, 0.92f);
	Add(4, 12.0f, 0.98f);
	Add(1, 0.0f, 0.96f);

	TArray<FVector4f> Lut;
	FIRScenarioProfile::BuildClassLUT(Rows, Lut);

	TestEqual(TEXT("LUT sized to max stencil + 1"), Lut.Num(), 6);
	TestEqual(TEXT("class 5 delta-T at index 5"), Lut[5].X, 80.0f);
	TestEqual(TEXT("class 4 emissivity at index 4"), Lut[4].Y, 0.98f);
	TestEqual(TEXT("class 0 background delta-T at index 0"), Lut[0].X, 6.0f);
	// Gaps (stencils 2 and 3) fall back to the stencil-0 background row.
	TestEqual(TEXT("gap index 2 uses background delta-T"), Lut[2].X, 6.0f);
	TestEqual(TEXT("gap index 3 uses background emissivity"), Lut[3].Y, 0.92f);
	// The B and A channels are reserved and zero until the time-of-day terms.
	TestEqual(TEXT("reserved B channel is zero"), Lut[5].Z, 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRScenarioEmptyLUTTest, "InfraredSensor.Scenario.BuildClassLUTEmpty",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRScenarioEmptyLUTTest::RunTest(const FString& Parameters)
{
	TArray<FIRScenarioClassRow> Rows;
	TArray<FVector4f> Lut;

	FIRScenarioProfile::BuildClassLUT(Rows, Lut);
	TestEqual(TEXT("empty profile yields an empty LUT"), Lut.Num(), 0);

	// Rows with a negative stencil are skipped.
	FIRScenarioClassRow Bad;
	Bad.Stencil = -1;
	Bad.DeltaTFromAmbient = 99.0f;
	Rows.Add(Bad);
	FIRScenarioProfile::BuildClassLUT(Rows, Lut);
	TestEqual(TEXT("only negative stencils yields an empty LUT"), Lut.Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
