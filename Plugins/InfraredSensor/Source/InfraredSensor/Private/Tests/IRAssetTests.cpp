// Load-and-assert asset tests (docs/phase-4-plan.md checkpoint 2, docs/asset-reference.md
// section 9). The plugin's binary assets cannot be reviewed as text, so these tests check them
// against the names and values the C++ and the committed CSVs define: a renamed asset or
// parameter, an unsaved CSV re-import, or a wrong Custom node include fails here instead of
// producing a plausible but wrong image. Editor only: they read editor-only material data.

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "InfraredScenarioTypes.h"
#include "IRContent.h"
#include "IRDisplayWidget.h"
#include "IRSensorSettings.h"
#include "IRSensorTypes.h"
#include "Misc/AutomationTest.h"

#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Image.h"
#include "Engine/DataTable.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "InputTriggers.h"
#include "Interfaces/IPluginManager.h"
#include "MaterialCachedData.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UnrealType.h"

namespace IRAssetTests
{
/** Generated class of the display widget Blueprint. Not referenced by the C++, so not in IRContent.h. */
constexpr const TCHAR* DisplayWidgetClassPath = TEXT("/InfraredSensor/WBP_IRDisplay.WBP_IRDisplay_C");

template <typename T>
T* LoadAsset(FAutomationTestBase& Test, const FString& Path)
{
	T* Asset = LoadObject<T>(nullptr, *Path);
	if (!Asset)
	{
		Test.AddError(FString::Printf(TEXT("%s does not load as %s."), *Path, *T::StaticClass()->GetName()));
	}
	return Asset;
}

/** Requires Actual to equal Expected as sets, reporting missing and unexpected names. */
void ExpectNameSet(FAutomationTestBase& Test, const FString& What, const TSet<FName>& Actual, TConstArrayView<const TCHAR*> Expected)
{
	TSet<FName> ExpectedSet;
	for (const TCHAR* Name : Expected)
	{
		ExpectedSet.Add(FName(Name));
	}
	for (const FName& Name : ExpectedSet.Difference(Actual))
	{
		Test.AddError(FString::Printf(TEXT("%s: missing '%s'."), *What, *Name.ToString()));
	}
	for (const FName& Name : Actual.Difference(ExpectedSet))
	{
		Test.AddError(FString::Printf(TEXT("%s: unexpected '%s' (not set by the C++; stale or misnamed?)."), *What, *Name.ToString()));
	}
}

TSet<FName> ScalarParameterNames(const UMaterialInterface* Material)
{
	TArray<FMaterialParameterInfo> Infos;
	TArray<FGuid> Ids;
	Material->GetAllScalarParameterInfo(Infos, Ids);
	TSet<FName> Names;
	for (const FMaterialParameterInfo& Info : Infos)
	{
		Names.Add(Info.Name);
	}
	return Names;
}

TSet<FName> TextureParameterNames(const UMaterialInterface* Material)
{
	TArray<FMaterialParameterInfo> Infos;
	TArray<FGuid> Ids;
	Material->GetAllTextureParameterInfo(Infos, Ids);
	TSet<FName> Names;
	for (const FMaterialParameterInfo& Info : Infos)
	{
		Names.Add(Info.Name);
	}
	return Names;
}

/**
 * Requires exactly one Custom node, including exactly IncludePath (in Include File Paths, not
 * in the code, where it would land inside the generated function and break compilation).
 */
void ExpectCustomNodeInclude(FAutomationTestBase& Test, const UMaterial* Material, const TCHAR* IncludePath)
{
	TArray<const UMaterialExpressionCustom*> Customs;
	for (const UMaterialExpression* Expression : Material->GetExpressions())
	{
		if (const UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(Expression))
		{
			Customs.Add(Custom);
		}
	}
	if (Customs.Num() != 1)
	{
		Test.AddError(FString::Printf(TEXT("%s: expected one Custom node, found %d."), *Material->GetName(), Customs.Num()));
		return;
	}
	const UMaterialExpressionCustom* Custom = Customs[0];
	Test.TestTrue(*FString::Printf(TEXT("%s: Custom node includes %s"), *Material->GetName(), IncludePath),
		Custom->IncludeFilePaths.Num() == 1 && Custom->IncludeFilePaths[0] == IncludePath);
	Test.TestFalse(*FString::Printf(TEXT("%s: Custom node code has no #include (it belongs in Include File Paths)"), *Material->GetName()),
		Custom->Code.Contains(TEXT("#include")));

	// The engine drops an include it cannot resolve when the material loads (the virtual shader
	// path not mapped yet). The include's file hash is part of the shader map key, so a dropped
	// include means edits to the .ush file no longer rebuild the material's shaders.
	const TSharedPtr<FMaterialCachedExpressionEditorOnlyData>& CachedEditorOnly = Material->GetCachedExpressionData().EditorOnlyData;
	Test.TestTrue(*FString::Printf(TEXT("%s: cached expression data keeps %s (the shader path was mapped when it loaded)"), *Material->GetName(), IncludePath),
		CachedEditorOnly.IsValid() && CachedEditorOnly->ExpressionIncludeFilePaths.Contains(FString(IncludePath)));
}

/** Collections referenced by Collection Parameter nodes. */
TSet<const UMaterialParameterCollection*> ReferencedCollections(const UMaterial* Material)
{
	TSet<const UMaterialParameterCollection*> Collections;
	for (const UMaterialExpression* Expression : Material->GetExpressions())
	{
		if (const UMaterialExpressionCollectionParameter* Parameter = Cast<UMaterialExpressionCollectionParameter>(Expression))
		{
			Collections.Add(Parameter->Collection);
		}
	}
	return Collections;
}

/**
 * Compares a DataTable with its source CSV field by field. The CSV is parsed with the table's
 * own row struct, as an import would, so float formatting cannot cause a false difference.
 */
void ExpectTableMatchesCsv(FAutomationTestBase& Test, const UDataTable* Table, const FString& CsvRelativeToPlugin)
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("InfraredSensor"));
	if (!Test.TestTrue(TEXT("plugin found"), Plugin.IsValid()))
	{
		return;
	}
	const FString CsvPath = FPaths::Combine(Plugin->GetBaseDir(), CsvRelativeToPlugin);
	FString Csv;
	if (!Test.TestTrue(*FString::Printf(TEXT("%s loads"), *CsvRelativeToPlugin), FFileHelper::LoadFileToString(Csv, *CsvPath)))
	{
		return;
	}

	UDataTable* FromCsv = NewObject<UDataTable>();
	FromCsv->RowStruct = Table->RowStruct;
	for (const FString& Problem : FromCsv->CreateTableFromCSVString(Csv))
	{
		Test.AddError(FString::Printf(TEXT("%s: %s"), *CsvRelativeToPlugin, *Problem));
	}

	const UScriptStruct* RowStruct = Table->RowStruct;
	TSet<FName> AssetRows(Table->GetRowNames());
	TSet<FName> CsvRows(FromCsv->GetRowNames());
	for (const FName& Row : CsvRows.Difference(AssetRows))
	{
		Test.AddError(FString::Printf(TEXT("%s: row '%s' is in the CSV but not the asset (re-import the CSV)."), *Table->GetName(), *Row.ToString()));
	}
	for (const FName& Row : AssetRows.Difference(CsvRows))
	{
		Test.AddError(FString::Printf(TEXT("%s: row '%s' is in the asset but not the CSV."), *Table->GetName(), *Row.ToString()));
	}
	for (const FName& Row : AssetRows.Intersect(CsvRows))
	{
		const uint8* AssetRow = Table->FindRowUnchecked(Row);
		const uint8* CsvRow = FromCsv->FindRowUnchecked(Row);
		for (TFieldIterator<FProperty> It(RowStruct); It; ++It)
		{
			const FProperty* Property = *It;
			const void* A = Property->ContainerPtrToValuePtr<void>(AssetRow);
			const void* B = Property->ContainerPtrToValuePtr<void>(CsvRow);
			if (!Property->Identical(A, B))
			{
				FString AssetText;
				FString CsvText;
				Property->ExportTextItem_Direct(AssetText, A, nullptr, nullptr, PPF_None);
				Property->ExportTextItem_Direct(CsvText, B, nullptr, nullptr, PPF_None);
				Test.AddError(FString::Printf(TEXT("%s, row '%s', %s: asset %s, CSV %s (re-import the CSV)."),
					*Table->GetName(), *Row.ToString(), *Property->GetName(), *AssetText, *CsvText));
			}
		}
	}
}

// The tests are inside the namespace too: a file-scope using-directive would leak into the other
// files of a unity build.

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetDefaultPathsTest, "InfraredSensor.Assets.DefaultPaths", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetDefaultPathsTest::RunTest(const FString& Parameters)
{
	// Every asset the C++ references by default exists with the expected type.
	LoadAsset<UMaterialInterface>(*this, FIRAssetPaths::SignalMaterial);
	LoadAsset<UMaterialInterface>(*this, FIRAssetPaths::SensorStageMaterial);
	LoadAsset<UMaterialInterface>(*this, FIRAssetPaths::DisplayMaterial);
	LoadAsset<UMaterialParameterCollection>(*this, FIRAssetPaths::WorldParameters);
	LoadAsset<UDataTable>(*this, FIRAssetPaths::ForestScenario);
	LoadAsset<UDataTable>(*this, FIRAssetPaths::SensorPresets);
	LoadAsset<UInputMappingContext>(*this, FIRAssetPaths::InputAsset(FIRAssetPaths::InputMappingContext));
	for (const TCHAR* Action : { FIRAssetPaths::ZoomAction, FIRAssetPaths::GainAction, FIRAssetPaths::LevelAction, FIRAssetPaths::PaletteAction, FIRAssetPaths::ProviderAction, FIRAssetPaths::NextSensorAction })
	{
		LoadAsset<UInputAction>(*this, FIRAssetPaths::InputAsset(Action));
	}
	TestEqual(TEXT("settings point at the preset table"), GetDefault<UIRSensorSettings>()->SensorPresetTable.ToSoftObjectPath(), FSoftObjectPath(FIRAssetPaths::SensorPresets));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetWorldCollectionTest, "InfraredSensor.Assets.WorldCollection", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetWorldCollectionTest::RunTest(const FString& Parameters)
{
	const UMaterialParameterCollection* Collection = LoadAsset<UMaterialParameterCollection>(*this, FIRAssetPaths::WorldParameters);
	if (!Collection)
	{
		return false;
	}
	TSet<FName> Scalars;
	for (const FCollectionScalarParameter& Parameter : Collection->ScalarParameters)
	{
		Scalars.Add(Parameter.ParameterName);
	}
	ExpectNameSet(*this, TEXT("MPC_IRWorld scalars"), Scalars, FIRMaterialParams::WorldScalars);
	TestEqual(TEXT("MPC_IRWorld has no vector parameters"), Collection->VectorParameters.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetSignalMaterialTest, "InfraredSensor.Assets.SignalMaterial", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetSignalMaterialTest::RunTest(const FString& Parameters)
{
	const UMaterial* Material = LoadAsset<UMaterial>(*this, FIRAssetPaths::SignalMaterial);
	if (!Material)
	{
		return false;
	}
	TestTrue(TEXT("M_IRSignal domain is Post Process"), Material->MaterialDomain == MD_PostProcess);
	TestTrue(TEXT("M_IRSignal blendable location is Replacing the Tonemapper"), Material->BlendableLocation == BL_ReplacingTonemapper);
	// Without it the engine clamps the emissive output at zero, so every class colder than
	// ambient (a negative offset) reads as ambient (MATERIAL_ALLOW_NEGATIVE_EMISSIVECOLOR).
	TestTrue(TEXT("M_IRSignal allows negative emissive colour"), Material->bAllowNegativeEmissiveColor != 0);
	ExpectNameSet(*this, TEXT("M_IRSignal scalar parameters"), ScalarParameterNames(Material), FIRMaterialParams::SignalScalars);
	ExpectNameSet(*this, TEXT("M_IRSignal texture parameters"), TextureParameterNames(Material), FIRMaterialParams::SignalTextures);
	ExpectCustomNodeInclude(*this, Material, TEXT("/Plugin/InfraredSensor/IRSignal.ush"));
	TestEqual(TEXT("M_IRSignal references no parameter collection"), ReferencedCollections(Material).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetSensorStageMaterialTest, "InfraredSensor.Assets.SensorStageMaterial", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetSensorStageMaterialTest::RunTest(const FString& Parameters)
{
	const UMaterial* Material = LoadAsset<UMaterial>(*this, FIRAssetPaths::SensorStageMaterial);
	const UMaterialParameterCollection* World = LoadAsset<UMaterialParameterCollection>(*this, FIRAssetPaths::WorldParameters);
	if (!Material || !World)
	{
		return false;
	}
	TestTrue(TEXT("M_IRSensorStage domain is Surface"), Material->MaterialDomain == MD_Surface);
	TestTrue(TEXT("M_IRSensorStage shading model is Unlit only"), Material->GetShadingModels().HasOnlyShadingModel(MSM_Unlit));
	TestTrue(TEXT("M_IRSensorStage blend mode is Opaque"), Material->BlendMode == BLEND_Opaque);
	ExpectNameSet(*this, TEXT("M_IRSensorStage scalar parameters"), ScalarParameterNames(Material), FIRMaterialParams::StageScalars);
	ExpectNameSet(*this, TEXT("M_IRSensorStage texture parameters"), TextureParameterNames(Material), FIRMaterialParams::StageTextures);
	ExpectCustomNodeInclude(*this, Material, TEXT("/Plugin/InfraredSensor/IRSensor.ush"));
	const TSet<const UMaterialParameterCollection*> Collections = ReferencedCollections(Material);
	TestTrue(TEXT("M_IRSensorStage references MPC_IRWorld and no other collection"), Collections.Num() == 1 && Collections.Contains(World));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetDisplayMaterialTest, "InfraredSensor.Assets.DisplayMaterial", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetDisplayMaterialTest::RunTest(const FString& Parameters)
{
	const UMaterial* Material = LoadAsset<UMaterial>(*this, FIRAssetPaths::DisplayMaterial);
	if (!Material)
	{
		return false;
	}
	TestTrue(TEXT("M_IRDisplayUI domain is User Interface"), Material->MaterialDomain == MD_UI);
	TestTrue(TEXT("M_IRDisplayUI blend mode is Opaque"), Material->BlendMode == BLEND_Opaque);
	ExpectNameSet(*this, TEXT("M_IRDisplayUI scalar parameters"), ScalarParameterNames(Material), FIRMaterialParams::DisplayScalars);
	ExpectNameSet(*this, TEXT("M_IRDisplayUI texture parameters"), TextureParameterNames(Material), FIRMaterialParams::DisplayTextures);
	ExpectCustomNodeInclude(*this, Material, TEXT("/Plugin/InfraredSensor/IRDisplay.ush"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetDisplayWidgetTest, "InfraredSensor.Assets.DisplayWidget", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetDisplayWidgetTest::RunTest(const FString& Parameters)
{
	const UWidgetBlueprintGeneratedClass* WidgetClass = LoadAsset<UWidgetBlueprintGeneratedClass>(*this, DisplayWidgetClassPath);
	if (!WidgetClass)
	{
		return false;
	}
	TestTrue(TEXT("WBP_IRDisplay derives from UIRDisplayWidget"), WidgetClass->IsChildOf(UIRDisplayWidget::StaticClass()));
	const UWidgetTree* Tree = WidgetClass->GetWidgetTreeArchetype();
	const UWidget* Image = Tree ? Tree->FindWidget(FName(TEXT("SensorImage"))) : nullptr;
	TestTrue(TEXT("WBP_IRDisplay has an Image named SensorImage"), Image && Image->IsA<UImage>());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetScenarioTableTest, "InfraredSensor.Assets.ScenarioTable", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetScenarioTableTest::RunTest(const FString& Parameters)
{
	const UDataTable* Table = LoadAsset<UDataTable>(*this, FIRAssetPaths::ForestScenario);
	if (!Table)
	{
		return false;
	}
	if (!TestTrue(TEXT("DT_Scenario_Forest row struct is FIRScenarioClassRow"), Table->RowStruct == FIRScenarioClassRow::StaticStruct()))
	{
		return false;
	}
	ExpectTableMatchesCsv(*this, Table, TEXT("Data/Scenarios/ScenarioForest.csv"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetSensorPresetTableTest, "InfraredSensor.Assets.SensorPresetTable", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetSensorPresetTableTest::RunTest(const FString& Parameters)
{
	const UDataTable* Table = LoadAsset<UDataTable>(*this, FIRAssetPaths::SensorPresets);
	if (!Table)
	{
		return false;
	}
	if (!TestTrue(TEXT("DT_SensorPresets row struct is FIRSensorPresetRow"), Table->RowStruct == FIRSensorPresetRow::StaticStruct()))
	{
		return false;
	}
	ExpectTableMatchesCsv(*this, Table, TEXT("Data/Sensors/SensorPresets.csv"));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetInputActionsTest, "InfraredSensor.Assets.InputActions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetInputActionsTest::RunTest(const FString& Parameters)
{
	// Value types from docs/asset-reference.md section 4.2; the handlers read a float, which a
	// digital action provides as 0 or 1.
	const TPair<const TCHAR*, EInputActionValueType> Expected[] = {
		{ FIRAssetPaths::ZoomAction, EInputActionValueType::Axis1D },
		{ FIRAssetPaths::GainAction, EInputActionValueType::Axis1D },
		{ FIRAssetPaths::LevelAction, EInputActionValueType::Axis1D },
		{ FIRAssetPaths::PaletteAction, EInputActionValueType::Boolean },
		{ FIRAssetPaths::ProviderAction, EInputActionValueType::Boolean },
		{ FIRAssetPaths::NextSensorAction, EInputActionValueType::Boolean },
	};
	for (const TPair<const TCHAR*, EInputActionValueType>& Entry : Expected)
	{
		if (const UInputAction* Action = LoadAsset<UInputAction>(*this, FIRAssetPaths::InputAsset(Entry.Key)))
		{
			TestTrue(*FString::Printf(TEXT("%s value type is %s"), Entry.Key, *UEnum::GetValueAsString(Entry.Value)), Action->ValueType == Entry.Value);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FIRAssetInputMappingTest, "InfraredSensor.Assets.InputMappingContext", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FIRAssetInputMappingTest::RunTest(const FString& Parameters)
{
	const UInputMappingContext* Context = LoadAsset<UInputMappingContext>(*this, FIRAssetPaths::InputAsset(FIRAssetPaths::InputMappingContext));
	if (!Context)
	{
		return false;
	}

	// Each mapping as "action | key | modifier | trigger"; the expected set is the key table of
	// docs/asset-reference.md section 4.2.
	auto Describe = [](const FEnhancedActionKeyMapping& Mapping)
	{
		const bool bNegate = Mapping.Modifiers.ContainsByPredicate([](const UInputModifier* Modifier)
			{ return Modifier && Modifier->IsA<UInputModifierNegate>(); });
		FString Trigger = TEXT("none");
		if (Mapping.Triggers.Num() == 1 && Mapping.Triggers[0])
		{
			if (const UInputTriggerPulse* Pulse = Cast<UInputTriggerPulse>(Mapping.Triggers[0]))
			{
				Trigger = FString::Printf(TEXT("pulse(%.2f,%s)"), Pulse->Interval, Pulse->bTriggerOnStart ? TEXT("start") : TEXT("nostart"));
			}
			else if (Mapping.Triggers[0]->IsA<UInputTriggerPressed>())
			{
				Trigger = TEXT("pressed");
			}
			else
			{
				Trigger = Mapping.Triggers[0]->GetClass()->GetName();
			}
		}
		else if (Mapping.Triggers.Num() > 1)
		{
			Trigger = FString::Printf(TEXT("%d triggers"), Mapping.Triggers.Num());
		}
		return FString::Printf(TEXT("%s | %s | %s | %s"), Mapping.Action ? *Mapping.Action->GetName() : TEXT("(none)"),
			*Mapping.Key.GetFName().ToString(), bNegate ? TEXT("negate") : TEXT("-"), *Trigger);
	};
	auto Entry = [](const TCHAR* Action, const FKey& Key, bool bNegate, const TCHAR* Trigger)
	{
		return FString::Printf(TEXT("%s | %s | %s | %s"), Action, *Key.GetFName().ToString(), bNegate ? TEXT("negate") : TEXT("-"), Trigger);
	};
	const TCHAR* Pulse = TEXT("pulse(1.00,start)");
	const TSet<FString> Expected = {
		Entry(FIRAssetPaths::ZoomAction, EKeys::MouseWheelAxis, false, TEXT("none")),
		Entry(FIRAssetPaths::ZoomAction, EKeys::Equals, false, Pulse),
		Entry(FIRAssetPaths::ZoomAction, EKeys::Hyphen, true, Pulse),
		Entry(FIRAssetPaths::GainAction, EKeys::RightBracket, false, Pulse),
		Entry(FIRAssetPaths::GainAction, EKeys::LeftBracket, true, Pulse),
		Entry(FIRAssetPaths::LevelAction, EKeys::Period, false, Pulse),
		Entry(FIRAssetPaths::LevelAction, EKeys::Comma, true, Pulse),
		Entry(FIRAssetPaths::PaletteAction, EKeys::P, false, TEXT("pressed")),
		Entry(FIRAssetPaths::ProviderAction, EKeys::O, false, TEXT("pressed")),
		Entry(FIRAssetPaths::NextSensorAction, EKeys::N, false, TEXT("pressed")),
	};

	TSet<FString> Actual;
	for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
	{
		Actual.Add(Describe(Mapping));
	}
	for (const FString& Missing : Expected.Difference(Actual))
	{
		AddError(FString::Printf(TEXT("IMC_IRSensorDefault: missing mapping %s"), *Missing));
	}
	for (const FString& Extra : Actual.Difference(Expected))
	{
		AddError(FString::Printf(TEXT("IMC_IRSensorDefault: unexpected mapping %s"), *Extra));
	}
	TestEqual(TEXT("IMC_IRSensorDefault mapping count"), Context->GetMappings().Num(), Expected.Num());
	return true;
}
} // namespace IRAssetTests

#endif // WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
