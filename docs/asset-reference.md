# As-Built Asset Reference

The binary `.uasset` assets cannot be read as text, so their configuration is recorded
here. This is the reference for understanding or reproducing them. Values driven at
runtime are marked as such; their authoritative source is the C++, not the asset. The
data-and-assets convention this follows is in `design.md` section 13.

Sections 1 to 7 describe the assets as built. Section 8 lists the planned asset changes.
Section 9 lists the load-and-assert checks.

## 1. MPC_IRSensor (Material Parameter Collection)

Scalar parameters: `Time`, `NETD`, `PaletteIndex`, `Gain`, `Level` (Phase 1), and
`ProviderMode`, `AmbientTemp`, `ThermalSpan` (Phase 2).

The asset only registers these names. Stored default values are not authoritative:
`AInfraredSensor` writes all of them to the collection every tick from its C++
properties, whose defaults are the source of truth (`InfraredSensorActor.h`):
`NETD = 0.03`, `Gain = 1.0`, `Level = 0.0`, `PaletteIndex = 0`, `ProviderMode = 0`
(Stencil), `AmbientTemp = 15.0`, `ThermalSpan = 60.0`; `Time` is accumulated seconds since
BeginPlay. The stored asset defaults mirror these values.

## 2. M_IRPostProcess (Material)

- Material Domain: Post Process. Blendable location: the default (after tonemapping).
- A single Custom node:
  - Output Type: CMOT Float 3.
  - Include File Paths: `/Plugin/InfraredSensor/IRPostProcess.ush` (a virtual shader
    path mapped by the plugin module to `Plugins/InfraredSensor/Shaders`).
  - Code: `return IRProcess(SceneColor.rgb, SceneUV, View.ViewSizeAndInvSize.xy, Time, NETD, PaletteIndex, Gain, Level, ProviderMode, AmbientTemp, ThermalSpan, Stencil, ClassLUT, ClassLUTSampler, NumClasses);`
  - Inputs:
    - `SceneColor` (SceneTexture node, Scene Texture Id PostProcessInput0);
    - `SceneUV` (TexCoord[0]);
    - `Stencil` (SceneTexture node, Scene Texture Id CustomStencil);
    - `ClassLUT` (Texture Object parameter; its sampler is referenced as
      `ClassLUTSampler`);
    - `NumClasses` (scalar parameter, default `0`, so the material falls back to luminance
      when no sensor drives it);
    - `Time`, `NETD`, `PaletteIndex`, `Gain`, `Level`, `ProviderMode`, `AmbientTemp`,
      `ThermalSpan` (Collection Parameter nodes on `MPC_IRSensor`).
- The Custom node output connects to Emissive Color.
- All IR math is in `Shaders/IRPostProcess.ush`; the material is only the wiring.

## 3. RT_IRSensor (Render Target)

- Format: RTF RGBA16f.
- Texture Group: 2D Pixels (unfiltered / nearest) for a raw sensor look.
- Size: driven at runtime by `AInfraredSensor::SensorResolution` (the stored size is
  overwritten via `ResizeTarget`).

## 4. WBP_IRDisplay (Widget)

- An Image whose brush displays `RT_IRSensor`.
- Added to the viewport by the demo map's Level Blueprint. The widget asset is tracked;
  the demo map is local and untracked.

## 5. Scenarios/ScenarioForest (DataTable)

- Row struct: `FIRScenarioClassRow` (`Stencil : int32`, `ClassName : FName`,
  `DeltaTFromAmbient : float`, `Emissivity : float`). The editor row-struct picker lists it
  as `IRScenarioClassRow` (Unreal strips the leading `F` prefix); it is the same type.
- Source of truth: the committed CSV
  `Plugins/InfraredSensor/Data/Scenarios/ScenarioForest.csv`. The `.uasset` is a generated
  import.
- Rows: the forest / wildland classes, stencil 0 to 6 (`design.md` section 3.2), with
  class 0 the default background, class 4 warm body, and class 5 hotspot / fire.
- Name: as built `ScenarioForest`; renamed `DT_Scenario_Forest` in Phase 3 to follow the
  `DT_` prefix convention.

## 6. AInfraredSensor and project configuration

- Per-instance references, set when the actor is placed: Post Process Material =
  `M_IRPostProcess`, Parameter Collection = `MPC_IRSensor`, Render Target = `RT_IRSensor`,
  Scenario Profile = `ScenarioForest`. Capture Source = Final Color (LDR). These are
  instance properties on the placed actor.
- Capture configuration (C++, not stored in an asset): with `bTrimCapture` on (default) the
  show flags in `TrimmedShowFlagNames` (`InfraredSensorActor.cpp`) are off, and the capture's
  post-process settings override exposure (manual, bias 0, physical-camera exposure off) and
  bloom intensity (0). Detector resolution default: 640×512.
- The class lookup texture is created at runtime by `AInfraredSensor` from the scenario
  profile: `N x 1`, RGBA 16-bit float (`R` delta-T, `G` emissivity, `B` and `A` reserved),
  bound with `NumClasses` on a dynamic instance of `M_IRPostProcess`. It is not a committed
  asset.
- `Config/DefaultEngine.ini` sets `r.CustomDepth=3` (custom depth-stencil pass with
  stencil) under `[/Script/Engine.RendererSettings]`, required by the stencil provider.

## 7. Benchmark map

`Plugins/InfraredSensor/Content/Maps/IRBenchmark` (Phase 3, checkpoint 2), built from engine
content only, because committed maps are redistributed with the repository:

- The editor's Basic level template: floor, directional light, sky atmosphere, sky light,
  exponential height fog, and volumetric clouds. These give the untrimmed capture the
  lighting and atmosphere cost of a typical scene.
- A large ground plane (`/Engine/BasicShapes` plane, scaled) at stencil 0, the background
  class.
- A grid of 28 `/Engine/BasicShapes` meshes in 4 rows and 7 columns. Each row is one shape
  (cubes, spheres, cylinders, cones). Each column carries one forest class, stencil 0 to 6,
  with Render CustomDepth Pass on, so every class appears once per shape.
- One `AInfraredSensor` facing the grid, with the references listed in section 6.
- A Player Start facing the grid, so the beauty view renders the same scene.

Authored on 2026-10-26.

## 8. Planned asset changes

Phase 3 (`design.md` sections 2, 3, 4, 7, 9, 10):

- `M_IRPostProcess` is replaced by two materials:
  - `M_IRSignal` (stage 1): Post Process domain, blendable location "Replacing the
    Tonemapper", a Custom node calling `IRSignal.ush`;
  - `M_IRSensorStage` (stage 2): drawn into the sensor's targets with
    `DrawMaterialToRenderTarget`, a Custom node calling `IRSensor.ush`.
- `MPC_IRSensor` is narrowed to world parameters and renamed `MPC_IRWorld`; sensor
  parameters move to each sensor's dynamic material instances.
- `RT_IRSensor` is removed; each sensor creates its targets at runtime, and
  `WBP_IRDisplay` binds to a sensor's display target.
- `Scenarios/ScenarioForest` is renamed `DT_Scenario_Forest`.
- New: `Sensors/DT_SensorPresets` (from `Data/Sensors/SensorPresets.csv`),
  `Input/IMC_IRSensorDefault` and its input actions (default keys recorded here when
  authored), and `Maps/IRBenchmark`.

Phase 6: `MF_IRAuthoredThermal` (material-authored provider, `design.md` section 3.3).

Each asset's configuration is recorded in this document when it lands.

## 9. Validation tests (the irreducibly-visual guard)

Because these assets are binary, they are guarded by load-and-assert automation tests that
need the editor. The tests are implemented in Phase 4 against the refactored assets and run
in the engine-backed `pre-push` gate (`ci-plan.md` section 2):

- `MPC_IRWorld`: loads; exposes exactly the world scalar names.
- `M_IRSignal`: loads; Material Domain is Post Process; blendable location is Replacing the
  Tonemapper; references `MPC_IRWorld`; compiles without error.
- `M_IRSensorStage`: loads; compiles without error.
- `DT_Scenario_Forest`: loads; row struct is `FIRScenarioClassRow`; rows equal
  `ScenarioForest.csv`.
- `DT_SensorPresets`: loads; row struct is `FIRSensorPresetRow`; rows equal
  `SensorPresets.csv`.
- `WBP_IRDisplay`: loads; contains an Image.
- Input assets: load; the mapping context maps every documented action.

The functional tests (`design.md` section 14) use committed plugin maps, separate from the
untracked demo map.
