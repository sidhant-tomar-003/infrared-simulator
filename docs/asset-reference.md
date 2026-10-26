# As-Built Asset Reference

The binary `.uasset` assets cannot be read as text, so their configuration is recorded
here. This is the reference for understanding or reproducing them. Values driven at
runtime are marked as such; their authoritative source is the C++, not the asset. The
data-and-assets convention this follows is in `design.md` section 13.

Sections 1 to 7 describe the assets as built (retired assets are kept for reference, marked as such). Section 8 lists the planned asset changes.
Section 9 lists the load-and-assert checks.

## 1. MPC_IRSensor (Material Parameter Collection)

Scalar parameters: `Time`, `NETD`, `PaletteIndex`, `Gain`, `Level` (Phase 1), and
`ProviderMode`, `AmbientTemp`, `ThermalSpan` (Phase 2).

The asset only registers these names; stored default values are not authoritative. Since
Phase 3 checkpoint 3, `AInfraredSensor` writes only `AmbientTemp` (default `15.0` °C, from
`InfraredSensorActor.h`) to the collection every tick, and `M_IRSensorStage` is the only
material that reads it. The other seven scalars are unused and stay registered until the
collection is narrowed and renamed `MPC_IRWorld` (checkpoint 4); the sensor parameters they
used to carry are now set on each sensor's dynamic material instances (sections 2 and 6).

## 2. Pipeline materials

All shader math is in `Plugins/InfraredSensor/Shaders`, reached through the virtual path
`/Plugin/InfraredSensor` that the plugin module maps at startup. The materials are only the
wiring. Parameters marked "set at runtime" are written by `AInfraredSensor` on a dynamic
instance before each sensor frame; their stored defaults only matter in the material
preview.

### 2.1 M_IRSignal (stage 1)

- Material Domain: Post Process. Blendable Location: Replacing the Tonemapper. Output
  Alpha: off.
- A single Custom node, output connected to Emissive Color:
  - Output Type: CMOT Float 3.
  - Include File Paths: `/Plugin/InfraredSensor/IRSignal.ush`.
  - Code: `return IRSignal(SceneColor, Stencil, DepthCm, PixelUV, float2(TanHalfFovX, TanHalfFovY), ProviderMode, ThermalSpan, ClassLUT, ClassLUTSampler, NumClasses);`
  - Inputs, in this order (input names avoid engine identifiers such as `SceneDepth`):

| Input | Node | Default |
| --- | --- | --- |
| `SceneColor` | SceneTexture, PostProcessInput0, Color output masked to RGB | |
| `Stencil` | SceneTexture, CustomStencil, Color output masked to R | |
| `DepthCm` | SceneTexture, SceneDepth, Color output masked to R | |
| `PixelUV` | ScreenPosition, ViewportUV output | |
| `TanHalfFovX` | Scalar parameter, set at runtime | `1.0` |
| `TanHalfFovY` | Scalar parameter, set at runtime | `0.8` |
| `ProviderMode` | Scalar parameter, set at runtime | `0` |
| `ThermalSpan` | Scalar parameter, set at runtime | `60` |
| `ClassLUT` | Texture Object parameter, set at runtime (sampler referenced as `ClassLUTSampler`) | any engine texture, Sampler Type Linear Color |
| `NumClasses` | Scalar parameter, set at runtime | `0` (luminance fallback) |

- Output: `R` temperature offset from ambient (K), `G` class ID, `B` range (m)
  (`design.md` section 3.1).

### 2.2 M_IRSensorStage (stage 2)

- Material Domain: Surface. Shading Model: Unlit. Blend Mode: Opaque.
- A single Custom node, output connected to Emissive Color:
  - Output Type: CMOT Float 3.
  - Include File Paths: `/Plugin/InfraredSensor/IRSensor.ush` (which includes
    `IRCommon.ush`).
  - Code: `return IRSensorStage(UV, Signal, float2(DetectorX, DetectorY), SupersampleFactor, FrameIndex, NoiseSeed, NETD, AmbientTemp, Gain, Level, ThermalSpan, PaletteIndex, OutputMode);`
  - Inputs, in this order:

| Input | Node | Default |
| --- | --- | --- |
| `UV` | TextureCoordinate, index 0 | |
| `Signal` | Texture Object parameter, set at runtime (the sensor's signal target) | any engine texture, Sampler Type Linear Color |
| `DetectorX`, `DetectorY` | Scalar parameters, set at runtime | `640`, `512` |
| `SupersampleFactor` | Scalar parameter, set at runtime | `1` |
| `FrameIndex` | Scalar parameter, set at runtime | `0` |
| `NoiseSeed` | Scalar parameter, set at runtime | `0` |
| `NETD` | Scalar parameter, set at runtime | `0.05` |
| `AmbientTemp` | Collection Parameter, `MPC_IRSensor` / `AmbientTemp` | |
| `Gain`, `Level` | Scalar parameters, set at runtime | `1`, `0` |
| `ThermalSpan` | Scalar parameter, set at runtime | `60` |
| `PaletteIndex` | Scalar parameter, set at runtime | `0` |
| `OutputMode` | Scalar parameter, set once per instance (0 radiometric, 1 display) | `1` |

- Each sensor creates two dynamic instances, one per output (`design.md` section 4).

### 2.3 M_IRPostProcess (retired)

The Phase 1 and 2 single-pass material (Custom node calling `IRProcess` in
`IRPostProcess.ush`, all parameters from `MPC_IRSensor`, default blendable location). Retired
in Phase 3 checkpoint 3 together with `Shaders/IRPostProcess.ush`; the stage 1 and stage 2
materials above replace it.

## 3. RT_IRSensor (Render Target)

- Format: RTF RGBA16f.
- Texture Group: 2D Pixels (unfiltered / nearest) for a raw sensor look.
- Size: driven at runtime by `AInfraredSensor::SensorResolution` (the stored size is
  overwritten via `ResizeTarget`).
- Since Phase 3 checkpoint 3 it is the sensor's display target only (stage 2 draws into it);
  the scene capture writes to a runtime signal target. Removed in checkpoint 4.

## 4. WBP_IRDisplay (Widget) and M_IRDisplayUI (Material)

- An Image whose brush is `M_IRDisplayUI` (since Phase 3 checkpoint 3; before that the brush
  was `RT_IRSensor` directly).
- `M_IRDisplayUI`: Material Domain User Interface, Blend Mode Opaque; a Texture Sample of
  `RT_IRSensor`, RGB connected to Final Color. It exists because stage 2 leaves the display
  target's alpha at 0, so an Image bound to the render target directly is fully transparent.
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

- Per-instance references, set when the actor is placed: Signal Material = `M_IRSignal`,
  Sensor Stage Material = `M_IRSensorStage`, Parameter Collection = `MPC_IRSensor`, Render
  Target = `RT_IRSensor` (optional; without it the display target is created at runtime),
  Scenario Profile = `ScenarioForest`. These are instance properties on the placed actor.
  The Phase 2 Post Process Material and Capture Source properties no longer exist.
- Capture source and cadence (C++, applied at BeginPlay): Final Color (HDR) in linear working
  colour space, capture every frame off, capture on movement off, always persist rendering
  state on (required for post-process materials once capture every frame is off,
  `design.md` section 2.2). The sensor captures only
  when its frame index advances (`design.md` section 5.1).
- Runtime targets (C++): signal target RGBA 16-bit float at detector resolution times the
  supersample factor; radiometric target RGBA 32-bit float and display target RGBA 16-bit
  float at detector resolution.
- Capture configuration (C++, not stored in an asset): with `bTrimCapture` on (default) the
  show flags in `TrimmedShowFlagNames` (`InfraredSensorActor.cpp`) are off, and the capture's
  post-process settings override exposure (manual, bias 0, physical-camera exposure off) and
  bloom intensity (0). Detector resolution default: 640×512.
- The class lookup texture is created at runtime by `AInfraredSensor` from the scenario
  profile: `N x 1`, RGBA 16-bit float (`R` delta-T, `G` emissivity, `B` and `A` reserved),
  bound with `NumClasses` on the dynamic instance of `M_IRSignal`. It is not a committed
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

- Done in checkpoint 3: `M_IRPostProcess` replaced by `M_IRSignal` and `M_IRSensorStage`
  (section 2).
- `MPC_IRSensor` is narrowed to world parameters and renamed `MPC_IRWorld`; sensor
  parameters move to each sensor's dynamic material instances.
- `RT_IRSensor` is removed; each sensor creates its targets at runtime, and
  `WBP_IRDisplay` binds to a sensor's display target.
- `Scenarios/ScenarioForest` is renamed `DT_Scenario_Forest`.
- New: `Sensors/DT_SensorPresets` (from `Data/Sensors/SensorPresets.csv`),
  `Input/IMC_IRSensorDefault` and its input actions (default keys recorded here when
  authored). (`Maps/IRBenchmark` landed in checkpoint 2, section 7.)

Phase 6: `MF_IRAuthoredThermal` (material-authored provider, `design.md` section 3.3).

Each asset's configuration is recorded in this document when it lands.

## 9. Validation tests (the irreducibly-visual guard)

Because these assets are binary, they are guarded by load-and-assert automation tests that
need the editor. The tests are implemented in Phase 4 against the refactored assets and run
in the engine-backed `pre-push` gate (`ci-plan.md` section 2):

- `MPC_IRWorld`: loads; exposes exactly the world scalar names.
- `M_IRSignal`: loads; Material Domain is Post Process; blendable location is Replacing the
  Tonemapper; exposes the scalar and texture parameters of section 2.1; compiles without
  error.
- `M_IRSensorStage`: loads; Material Domain is Surface and shading model Unlit; exposes the
  parameters of section 2.2; references `MPC_IRWorld`; compiles without error.
- `DT_Scenario_Forest`: loads; row struct is `FIRScenarioClassRow`; rows equal
  `ScenarioForest.csv`.
- `DT_SensorPresets`: loads; row struct is `FIRSensorPresetRow`; rows equal
  `SensorPresets.csv`.
- `WBP_IRDisplay`: loads; contains an Image whose brush is `M_IRDisplayUI`.
- `M_IRDisplayUI`: loads; Material Domain is User Interface; compiles without error.
- Input assets: load; the mapping context maps every documented action.

The functional tests (`design.md` section 14) use committed plugin maps, separate from the
untracked demo map.
