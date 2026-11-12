# As-Built Asset Reference

The binary `.uasset` assets cannot be read as text, so their configuration is recorded
here. This is the reference for understanding or reproducing them. Values driven at
runtime are marked as such; their authoritative source is the C++, not the asset. The
data-and-assets convention this follows is in `design.md` section 13.

Sections 1 to 7 describe the assets as built (retired assets are kept for reference, marked
as such). Section 8 lists the planned asset changes. Section 9 lists the load-and-assert
checks.

## 1. MPC_IRWorld (Material Parameter Collection)

World parameters shared by all sensors (`design.md` section 7.1). Scalar parameters:
`AmbientTemp` (default `15.0` °C). Each later phase adds its own world scalars (thermal mode,
time of day, sun, cloud, atmosphere).

The asset only registers the names; stored default values are not authoritative.
`AIRThermalEnvironment` writes `AmbientTemp` every tick from its C++ property, and
`M_IRSensorStage` reads it. Without an environment in the level, materials see the stored
default.

History: named `MPC_IRSensor` in Phases 1 and 2, holding every runtime parameter (`Time`,
`NETD`, `PaletteIndex`, `Gain`, `Level`, `ProviderMode`, `AmbientTemp`, `ThermalSpan`).
Renamed and narrowed to world parameters in Phase 3 checkpoint 4; the sensor parameters
are set on each sensor's dynamic material instances (sections 2 and 6).

## 2. Pipeline materials

All shader math is in `Plugins/InfraredSensor/Shaders`, reached through the virtual path
`/Plugin/InfraredSensor` that the plugin's `InfraredSensorShaders` module maps at startup
(loading phase PostConfigInit, so before any material that includes it loads). The materials are only the
wiring. Parameters marked "set at runtime" are written by `AInfraredSensor` on a dynamic
instance before each sensor frame; their stored defaults only matter in the material
preview.

### 2.1 M_IRSignal (stage 1)

- Material Domain: Post Process. Blendable Location: Replacing the Tonemapper. Output
  Alpha: off.
- Allow Negative Emissive Color: on (Material details, Advanced). The signal carries offsets
  from ambient, which are negative for anything colder (water, or a dark pixel in the
  luminance fallback). Without this setting the engine clamps the emissive output at zero,
  so those pixels read as ambient with no warning (found by the Phase 4 functional test
  `ClassMapping`).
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
| `AmbientTemp` | Collection Parameter, `MPC_IRWorld` / `AmbientTemp` | |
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

## 3. RT_IRSensor (retired)

The Phases 1 and 2 shared render target (RGBA 16-bit float, Texture Group 2D Pixels),
resized at runtime to the detector resolution. In checkpoint 3 it became the display target
only; in checkpoint 4 it was removed, because each sensor now creates all of its targets at
runtime (`design.md` section 2.2).

## 4. Display and input assets

### 4.1 WBP_IRDisplay (Widget) and M_IRDisplayUI (Material)

`WBP_IRDisplay`:

- Parent class: `UIRDisplayWidget` (C++, `IRDisplayWidget.h`), the display sink
  (`design.md` section 6.3).
- Contains an Image named exactly `SensorImage` (bound by name from C++). The widget sets its
  brush at runtime to a dynamic instance of `M_IRDisplayUI`; the brush stored in the asset
  does not matter.
- Class defaults: Sensor Tag empty (shows the first sensor in the world), Filter Nearest,
  Display Material `M_IRDisplayUI`. Sensor Tag and Filter are exposed on spawn, so a Create
  Widget node can set them; `SetSensor` and `SetFilter` change them at runtime.
- Added to the viewport by the demo map's Level Blueprint (Create Widget, Add to Viewport).
  The widget asset is tracked; the demo map is local and untracked.

`M_IRDisplayUI`:

- Material Domain: User Interface. Blend Mode: Opaque.
- A single Custom node, output connected to Final Color:
  - Output Type: CMOT Float 3.
  - Include File Paths: `/Plugin/InfraredSensor/IRDisplay.ush`.
  - Code: `return IRDisplaySample(Display, DisplaySampler, UV, NearestFilter);`
  - Inputs:

| Input | Node | Default |
| --- | --- | --- |
| `Display` | Texture Object parameter, set at runtime (the sensor's display target); Sampler Source Shared: Clamp (bilinear, clamped edges) | any engine texture |
| `UV` | TextureCoordinate, index 0 | |
| `NearestFilter` | Scalar parameter, set at runtime (1 nearest, 0 bilinear) | `1` |

- It exists because stage 2 leaves the display target's alpha at 0, so an Image bound to
  the render target directly is fully transparent. In checkpoint 3 it was a plain Texture
  Sample of `RT_IRSensor`.

### 4.2 Input/ (Enhanced Input)

Default live controls (`design.md` section 7.3), used by `UIRSensorInputComponent`, which
references them by these paths (`/InfraredSensor/Input/<name>`) and loads them at BeginPlay.

Input actions:

| Asset | Value Type | Control |
| --- | --- | --- |
| `IA_IRZoom` | Axis1D (float) | zoom in (positive) and out (negative) |
| `IA_IRGain` | Axis1D (float) | gain up and down |
| `IA_IRLevel` | Axis1D (float) | level up and down |
| `IA_IRPaletteCycle` | Digital (bool) | next palette |
| `IA_IRProviderCycle` | Digital (bool) | next temperature provider |
| `IA_IRNextSensor` | Digital (bool) | next sensor becomes active |

`IMC_IRSensorDefault` (Input Mapping Context), mappings:

| Action | Key | Modifiers | Triggers |
| --- | --- | --- | --- |
| `IA_IRZoom` | Mouse Wheel Axis | none | none |
| `IA_IRZoom` | `=` (Equals) | none | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRZoom` | `-` (Hyphen) | Negate | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRGain` | `]` (Right Bracket) | none | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRGain` | `[` (Left Bracket) | Negate | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRLevel` | `.` (Period) | none | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRLevel` | `,` (Comma) | Negate | Pulse (Interval 1.0, Trigger On Start) |
| `IA_IRPaletteCycle` | P | none | Pressed |
| `IA_IRProviderCycle` | O | none | Pressed |
| `IA_IRNextSensor` | N | none | Pressed |

Each trigger is one step (zoom and gain ×1.1 or ÷1.1, level ±0.02); Pulse repeats the step
once a second while a key is held, slow enough to see each step's effect before the next
(0.1 s was tried and was too fast to use). The keys avoid WASD, the mouse look axes, and the engine's
debug keys in UE 5.5: `;` (debug camera) and F1 to F5, F9, F11, Page Up, Page Down
(`Engine/Config/BaseInput.ini`, `DebugExecBindings`); `'` (Gameplay Debugger activation) and,
while that debugger is open, Tab and the numeric keypad (`BaseEngine.ini`); and Ctrl+Tab and
Ctrl+Shift with `.`, `,`, or `/`. A project whose pawn uses any of the chosen keys remaps them
in this asset. (First authored with `'`, `;`, and Tab; changed after the first build because
of those engine bindings.) Increase is the unmodified key and decrease carries Negate: `=`,
`]`, and `.` raise; `-`, `[`, and `,` lower.

## 5. DataTables

### 5.1 Scenarios/DT_Scenario_Forest

- Row struct: `FIRScenarioClassRow` (`Stencil : int32`, `ClassName : FName`,
  `DeltaTFromAmbient : float`, `Emissivity : float`). The editor row-struct picker lists it
  as `IRScenarioClassRow` (Unreal strips the leading `F` prefix); it is the same type.
- Source of truth: the committed CSV
  `Plugins/InfraredSensor/Data/Scenarios/ScenarioForest.csv`. The `.uasset` is a generated
  import.
- Rows: the forest / wildland classes, stencil 0 to 6 (`design.md` section 3.2), with
  class 0 the default background, class 4 warm body, and class 5 hotspot / fire.
- Name: `ScenarioForest` in Phase 2; renamed `DT_Scenario_Forest` in Phase 3 checkpoint 4 to
  follow the `DT_` prefix convention. `AIRThermalEnvironment` uses it by default.

### 5.2 Sensors/DT_SensorPresets

- Row struct: `FIRSensorPresetRow` (`DetectorX : int32`, `DetectorY : int32`,
  `PixelPitchUm : float`, `FrameRateHz : float`, `NETD_K : float`, `HFOVDeg : float`,
  `Source : FString`); listed in the editor as `IRSensorPresetRow`.
- Source of truth: the committed CSV `Plugins/InfraredSensor/Data/Sensors/SensorPresets.csv`.
  The `.uasset` is a generated import (Import, choose the CSV, DataTable, row type
  `IRSensorPresetRow`). Re-import after editing the CSV.
- Rows: `Lepton35`, `BosonPlus640_50`, `ZenmuseH30T` (`design.md` section 9.1, with sources).
- Referenced by `UIRSensorSettings::SensorPresetTable` (default
  `/InfraredSensor/Sensors/DT_SensorPresets`), loaded on first use, so a missing table only
  disables presets (with a warning) and never fails at startup.

## 6. Sensor, environment, and project configuration

Placed actors and their C++ defaults (no asset stores these; the C++ is the source of
truth):

- `AInfraredSensor` ("IR Sensor" in the Place Actors panel): root `SensorComponent`
  (`UIRSensorComponent`) plus an editor-only arrow along the view direction (+X). All
  sensor properties are on the component. To put a sensor on a rig, add an "IR Sensor"
  component to it instead.
- `UIRSensorComponent` default references: Signal Material = `M_IRSignal`, Sensor Stage
  Material = `M_IRSensorStage`. Both are read at BeginPlay. Default parameters: the
  `BosonPlus640_50` preset at Preview fidelity (`design.md` section 7.1).
- `UIRSensorSettings` (Project Settings, Plugins, IR Sensor; `Config/DefaultGame.ini`):
  render-pixel cap 12 MP, preset table `DT_SensorPresets`, recording (output root
  `Saved/IRRecordings`, 30 warm-up frames, radiometric output on, 4 frames in flight), and
  encoding (preset H.264 MP4, custom arguments and extension). Nothing is written to the ini
  until a value is changed from its C++ default.
- `UIRSensorLocalSettings` (Editor Preferences, Plugins, IR Sensor (Local); saved per user
  under `Saved/Config`, git-ignored): encoder executable, `ffmpeg` on `PATH` by default.
- `AIRThermalEnvironment` ("IR Thermal Environment"): one per level. Default references:
  Scenario Profile = `DT_Scenario_Forest`, World Parameters = `MPC_IRWorld`. Ambient Temp
  default 15 °C.
- The scene capture is created by the sensor component at BeginPlay, attached to it, and
  configured in C++: capture source Final Color (HDR) in linear working colour space,
  capture every frame off, capture on movement off, always persist rendering state on
  (required for post-process materials once capture every frame is off, `design.md`
  section 2.2). The sensor captures only when its frame index advances (`design.md` section
  5.1).
- Runtime targets (C++): signal target RGBA 32-bit float at detector resolution times the
  supersample factor (16-bit until Phase 5 checkpoint 4, `design.md` section 3.1); radiometric target RGBA 32-bit float and display target RGBA 16-bit
  float (bilinear) at detector resolution. All three use clamped addressing.
- Capture configuration (C++): with `bTrimCapture` on (default) the show flags in
  `TrimmedShowFlagNames` (`IRSensorComponent.cpp`) are off, and the capture's post-process
  settings override exposure (manual, bias 0, physical-camera exposure off) and bloom
  intensity (0). Detector resolution default: 640×512.
- The class lookup texture is created at runtime by `AIRThermalEnvironment` from the
  scenario profile: `N x 1`, RGBA 16-bit float (`R` delta-T, `G` emissivity, `B` and `A`
  reserved), bound with `NumClasses` on each sensor's dynamic instance of `M_IRSignal`. It
  is not a committed asset.
- `Config/DefaultEngine.ini` sets `r.CustomDepth=3` (custom depth-stencil pass with
  stencil) under `[/Script/Engine.RendererSettings]`, required by the stencil provider.

### 6.1 Recording a take for render mode

Take Recorder (Window, Cinematics, Take Recorder; the engine's Take Recorder plugin, which
Edit, Plugins enables if the menu entry is missing) records a live session into a Level Sequence that `IR.Record` renders (`design.md`
sections 6.1 and 6.2). No plugin-specific recording setting is needed: an actor source
records the actor's and its components' `Interp` properties (the sensor's zoom, NETD,
gain, level, span, palette, and others; the environment's ambient) and transforms by
default.

- **Record type.** Take Recorder records actors as spawnables by default (its project
  setting Record to Possessable is off). A spawnable take replays a copy of the actor, so
  the level then holds the original sensor and the replayed copy, and the recorder writes
  both (it gathers sensors after placing the sequence on its first frame). Setting the
  source's Record Type to Possessable makes the take drive the placed actor itself.
- **Possession.** A rig that the player possesses during the take must not be possessed
  during the render (for example Auto Possess Player set to Disabled for the render), or
  input and the sequence both move it.
- **Rendering.** In Play-in-Editor, `IR.Record <take>`, with the take's path from the
  Content Browser's Copy Reference (takes are saved under `/Game/Cinematics/Takes` by
  default). The take must not also play from an auto-play actor.

Observed during the Phase 5 acceptance (2026-11-12):

- **Rig.** A flyable rig is a pawn with movement and input bindings, for example a
  Blueprint of `DefaultPawn` with an IR Sensor component, Use Controller Rotation Pitch and
  Yaw on so the sensor follows the mouse in both axes, and Auto Possess Player set to
  Player 0 for the take. A Blueprint of plain `Pawn` has neither and does not move.
- **Sequencer during the take.** Take Recorder opens the take in Sequencer when recording
  starts, which takes keyboard focus from the Play-in-Editor window (Shift+F1, then a click
  in the game window, returns it). With a possessable source, Sequencer also evaluates the
  take on the actor being flown, which pulls it back every frame and overwrites the
  sensor's keyed properties. Recording as a spawnable, or with Sequencer closed, avoids it.
- **Live controls.** `UIRSensorInputComponent` drives one active sensor: the first whose
  actor carries its Sensor Tag, or the first in the world. A rig's sensor is selected with
  N, or by an IR Sensor Input component on the rig with the rig's tag.
- **Blueprint changes between take and render.** The first render of the acceptance take
  recorded an extra sensor component, `TRASH_IRSensorComponent_0`, on the replayed copy: the
  rig's Blueprint had been recompiled after the take, and the take's spawnable template
  still held a component replaced by that compile. The second render, in a fresh session,
  did not. Recompiling a rig's Blueprint between recording a take and rendering it, without
  restarting the editor, can add such a duplicate sensor.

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
- One `AInfraredSensor` facing the grid and one `AIRThermalEnvironment`, both with their
  default references (section 6). (Re-placed in Phase 3 checkpoint 4, when the sensor
  became a component.)
- A Player Start facing the grid, so the beauty view renders the same scene.

Authored on 2026-10-26.

## 8. Planned asset changes

Phase 3 (`design.md` sections 2, 3, 4, 7, 9, 10):

- Done in checkpoint 3: `M_IRPostProcess` replaced by `M_IRSignal` and `M_IRSensorStage`
  (section 2).
- Done in checkpoint 4: `MPC_IRSensor` renamed `MPC_IRWorld` and narrowed (section 1);
  `RT_IRSensor` removed (section 3); `WBP_IRDisplay` reparented to `UIRDisplayWidget` and
  `M_IRDisplayUI` made filterable (section 4); `ScenarioForest` renamed
  `DT_Scenario_Forest` (section 5).
- Done in checkpoint 5A: `Sensors/DT_SensorPresets` (section 5.2).
- Done in checkpoint 5B: `Input/IMC_IRSensorDefault` and six input actions (section 4.2).

Phase 6: `MF_IRAuthoredThermal` (material-authored provider, `design.md` section 3.3).

Each asset's configuration is recorded in this document when it lands.

## 9. Validation tests (the irreducibly-visual guard)

Because these assets are binary, they are guarded by load-and-assert automation tests
(`Private/Tests/IRAssetTests.cpp`, built in Phase 4 checkpoint 2), run by the engine-backed
`pre-push` gate (`standards.md`, "Engine-backed gate"). The asset paths and parameter names
they check against are the ones the C++ uses, defined once in `IRContent.h`
(`FIRAssetPaths`, `FIRMaterialParams`), so the code and the assets cannot drift apart
unnoticed. Parameter sets are compared exactly: a missing parameter is one the C++ sets and
the material lacks; an unexpected one is stale or misnamed.

| Test (`InfraredSensor.Assets.*`) | Checks |
| --- | --- |
| `DefaultPaths` | Every asset the C++ references by default loads with the expected type (the three pipeline materials, `MPC_IRWorld`, both DataTables, the mapping context and six input actions); the plugin settings point at `DT_SensorPresets`. |
| `WorldCollection` | `MPC_IRWorld` has exactly the world scalars (section 1) and no vector parameters. |
| `SignalMaterial` | `M_IRSignal`: domain Post Process; blendable location Replacing the Tonemapper; Allow Negative Emissive Color on; exactly the parameters of section 2.1; one Custom node, including `/Plugin/InfraredSensor/IRSignal.ush` through Include File Paths with no `#include` in its code; no collection reference. |
| `SensorStageMaterial` | `M_IRSensorStage`: domain Surface; Unlit only; Opaque; exactly the parameters of section 2.2; one Custom node including `IRSensor.ush`; references `MPC_IRWorld` and no other collection. |
| `DisplayMaterial` | `M_IRDisplayUI`: domain User Interface; Opaque; exactly `Display` and `NearestFilter`; one Custom node including `IRDisplay.ush`. |
| `DisplayWidget` | `WBP_IRDisplay` derives from `UIRDisplayWidget` and contains an Image named `SensorImage`. |
| `ScenarioTable` | `DT_Scenario_Forest` has row struct `FIRScenarioClassRow` and equals `ScenarioForest.csv` row by row and field by field (the CSV parsed with the same struct, as an import would). A difference names the row, field, and both values. |
| `SensorPresetTable` | The same for `DT_SensorPresets` (`FIRSensorPresetRow`) against `SensorPresets.csv`. |
| `InputActions` | The six input actions have the value types of section 4.2. |
| `InputMappingContext` | `IMC_IRSensorDefault` maps exactly the key table of section 4.2: action, key, Negate modifier, and trigger (Pulse with interval 1.0 and trigger on start, Pressed, or none). |

Each material test also checks that its include is still in the material's cached expression
data. The engine drops an include it cannot resolve when the material loads, and the include's
file hash is part of the shader map key, so a dropped include means edits to that `.ush` file
no longer rebuild the material's shaders.

Not covered here: whether a material's shaders compile. A compile failure makes the engine
fall back to a default material, which the GPU functional tests (Phase 4 checkpoint 3)
detect through the rendered values.

The functional tests (`design.md` section 14) use committed plugin maps, separate from the
untracked demo map.
