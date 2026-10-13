#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "InfraredSensorMath.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInfraredSensorComputeFOVTest, "InfraredSensor.Math.ComputeFOV",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInfraredSensorComputeFOVTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("zoom 1 gives base FOV"), FInfraredSensorMath::ComputeFOV(90.0f, 1.0f, 1.0f, 10.0f), 90.0f);
	TestEqual(TEXT("zoom 2 halves FOV"), FInfraredSensorMath::ComputeFOV(90.0f, 2.0f, 1.0f, 10.0f), 45.0f);
	TestEqual(TEXT("zoom above max clamps"), FInfraredSensorMath::ComputeFOV(90.0f, 100.0f, 1.0f, 10.0f), 9.0f);
	TestEqual(TEXT("zoom below min clamps"), FInfraredSensorMath::ComputeFOV(90.0f, 0.1f, 1.0f, 10.0f), 90.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInfraredSensorPaletteTest, "InfraredSensor.Math.Palette",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInfraredSensorPaletteTest::RunTest(const FString& Parameters)
{
	const float Samples[] = { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
	for (float Value : Samples)
	{
		const float White = FInfraredSensorMath::ApplyPalette(Value, 0);
		const float Black = FInfraredSensorMath::ApplyPalette(Value, 1);
		TestEqual(TEXT("white-hot is identity"), White, Value);
		TestEqual(TEXT("black-hot inverts white-hot"), Black, 1.0f - White);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FInfraredSensorGradeTest, "InfraredSensor.Math.Grade",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FInfraredSensorGradeTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("identity grade"), FInfraredSensorMath::ApplyGrade(0.5f, 1.0f, 0.0f), 0.5f);
	TestEqual(TEXT("grade clamps high"), FInfraredSensorMath::ApplyGrade(2.0f, 1.0f, 0.0f), 1.0f);
	TestEqual(TEXT("grade clamps low"), FInfraredSensorMath::ApplyGrade(-1.0f, 1.0f, 0.0f), 0.0f);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
