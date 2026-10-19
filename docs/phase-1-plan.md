# Phase 1 Implementation Plan: Capture and IR Rendering

Companion to `requirements.md` (section 5, Phase 1) and `design.md`. This plan is the
concrete build order for the first runnable slice. It targets UE 5.5+.

This is a historical as-built record. Phase numbers and requirement IDs in it predate the
2026-10-20 revision of `requirements.md` (see its revision log); the current architecture
is in `design.md`.

## 1. Scope and what Phase 1 is not

Phase 1 delivers the end-to-end IR rendering *pipeline shell*: capture a camera view
into a configurable-resolution render target, run it through an IR post-process
(monochrome, white-hot/black-hot, basic grading), add per-detector temporal noise,
and show it upscaled in a UMG widget, all resolution-agnostic, with a test harness.

What Phase 1 does **not** include, by design:

- Real temperature providers (stencil classes, material-authored, scenario profiles).
  Those are Phase 2. Phase 1 uses a **placeholder signal**: scene luminance treated
  as pseudo-apparent-temperature, so there is a believable thermal image on screen to
  build the pipeline and tests against.
- Radiometry, range falloff, solar/time-of-day/cloud. Those are Phase 3. Phase 1
  noise uses a flat amplitude parameter with a hook left for range-scaling later.

Phase 1 establishes a working, testable, parameterized pipeline that later phases
extend with signal and physics, without reworking capture, display, or controls.

Repository note: the project-level demo/test map is not tracked in this phase
(`/Content/` is git-ignored). A demo map is added later so it can exercise the full
feature set, potentially the drone-over-forest survey scenario. The plugin's own
content (MPC, material, render target, widget) under `Plugins/InfraredSensor/Content`
is tracked, since it is part of the deliverable.

## 2. Implementation approach

UE post-processing is material-driven, so the effect is a Material. The sensor logic
and per-pixel math are kept in reviewable text rather than binary assets:

- **C++ plugin core**: the sensor actor, render-target management, parameter-to-MPC
  driver, and (later) AGC. Versioned as text and unit-testable.
- **HLSL via a material Custom node**: the per-pixel IR math (luminance, palette,
  noise) in an included `.ush` file, so the logic is a diffable text file rather than a
  node graph.
- **Editor-authored assets**: the post-process material (wiring the Custom node to
  `PostProcessInput0` and the MPC), the MPC, the render target, and the UMG widget.
  Binary `.uasset`, handled via Git LFS.

A Blueprint- and material-graph-only approach was considered and rejected: the logic
would live in binary assets that are hard to diff, review, and unit-test, which
conflicts with the code-quality requirement (requirements NFR-5).

## 3. Prerequisites: project and plugin scaffolding

1. Create a UE 5.5+ **C++** project with its root at the repo (`infrared-simulator/`),
   so the `.uproject` sits beside `docs/`. The existing `.gitignore` already covers
   UE's generated folders.
2. Create an **`InfraredSensor` plugin** (Content + C++ module), laid out per
   `design.md` section 10.
3. Wire the module `Build.cs` dependencies (Core, CoreUObject, Engine, RenderCore,
   and for tests the automation modules), enable the plugin, confirm it compiles.

Text (plugin source and shaders): `InfraredSensor.uplugin`, `*.Build.cs`, the module
`.h/.cpp`, the sensor actor C++, the `.ush` shader include, and the test `.cpp`.
Editor-authored assets: MPC, material, render target, and UMG widget.

## 4. Build order

### Step A: Render target and SceneCapture

- Sensor actor `AInfraredSensor` (C++) owning a `USceneCaptureComponent2D`.
- Render target created/resized at runtime from a `SensorResolution` property, so no
  fixed dimensions are baked in (default 640x480). Format: a float format for
  headroom later. `RGBA16f` is used rather than `R16f` (monochrome-only) to avoid a
  format change when colour palettes and radiometry arrive.
- `CaptureSource`: use **Final Color (LDR)** (`SCS_FinalColorLDR`), exposed as an actor
  property. It runs the full post pipeline so the IR post-process material is applied,
  and it writes an opaque image so the UMG display is not transparent. Scene color
  sources skip post-process materials and write zero alpha, which renders as a black
  widget.
- Capture cadence: `bCaptureEveryFrame` true for a live drone feed, exposed so it can
  drop to on-demand later. See section 8.
- The IR material is attached in the capture component's `PostProcessSettings` as a
  post-process blendable.

### Step B: Zoom and FOV

- `Zoom` property drives `FOVAngle = BaseFOV / Zoom` on the capture, updated when it
  changes. `BaseFOV`, `ZoomMin`, `ZoomMax` are parameters, so the 1x to 10x range is
  not hardcoded.

### Step C: IR post-process material

- Material domain **Post Process**.
- Read the captured scene via `SceneTexture: PostProcessInput0`, take luminance, to
  produce the Phase 1 placeholder apparent-temperature scalar.
- Basic grading/normalization (gain and level controls).
- Palette via MPC `PaletteIndex`: white-hot (identity), black-hot (`1 - x`); the
  ironbow ramp is deferred to a later phase.
- Temporal per-detector noise: a hash of the sensor-pixel coordinate and `Time`,
  amplitude from `NETD`. Sensor-pixel coordinate is `SceneUV * RenderTargetSize`, so
  noise is one value per detector and stays identical in look across output
  resolutions. A range-scaling input is stubbed for Phase 3.
- All of the above lives in `Shaders/IRPostProcess.ush`, called from one Custom node.
  As built: add the virtual path `/Plugin/InfraredSensor/IRPostProcess.ush` to the
  Custom node's **Include File Paths** field (not an inline `#include` in the Code field,
  which nests the function definitions and fails to compile), set Output Type to
  **CMOT Float 3**, and call `IRProcess(SceneColor.rgb, ...)`. MPC values are passed as
  node inputs, so the material graph stays thin.

### Step D: Material Parameter Collection (Phase 1 subset)

`MPC_IRSensor` with the parameters Phase 1 needs: `PaletteIndex`, `NETD`, `Time`,
`Gain`, `Level` (and the zoom values if the UI wants to display them). The full schema
in `design.md` section 9 fills in as later phases land.

### Step E: Parameter driver (C++)

- `AInfraredSensor` holds the runtime properties, and on update writes them to the MPC
  (`UKismetMaterialLibrary::SetScalarParameterValue`), sets the capture FOV, resizes
  the render target when `SensorResolution` changes, and advances `Time`.

### Step F: UMG display

- `WBP_IRDisplay` shows the render target through an Image, stretched to the output
  size (the upscale). The sampling filter is the render target's setting: set its
  Texture Group to **2D Pixels** for an unfiltered/nearest raw-sensor look, or a
  filtered group for a smoothed look. The widget assumes nothing about the render
  target's dimensions.

### Step G: Demo map

- A small map with a few props and a directional light, the sensor actor placed, and
  the widget added to the viewport, as the manual smoke-test scene. This map is local
  and not tracked (see the repository note in section 1).

## 5. Resolution-agnostic specifics

- Render-target size is a variable. The material references texel size (`1 /
  RenderTargetSize`) and sensor-pixel coordinates (`SceneUV * RenderTargetSize`), never
  a literal pixel count.
- Noise is one sample per detector at sensor resolution. Display upscale is a separate
  widget stage and does not feed back into the math.

## 6. Performance for Phase 1

- The scene re-render from the capture dominates cost, not the post-process math.
- Levers: render-target size (the main 60 fps dial), `CaptureSource` choice, capture
  cadence (every frame vs on-demand), trimmed show-flags, and standard scalability.
- Phase 1 target: hold 60 fps at 640x480 in the demo map, and confirm cost scales with
  render-target size rather than with output/display resolution.

## 7. Testing

- **Unit tests (C++ automation)** for the pure math, guarded by
  `WITH_DEV_AUTOMATION_TESTS`: `FOV = BaseFOV / Zoom`, palette mapping (black-hot is
  the inverse of white-hot), noise amplitude bounds, grading math.
- **Functional tests (DEFERRED, tracked follow-up)**: resolution invariance (capture
  the same scene at two render-target sizes and compare normalized readings at matching
  UVs within tolerance), palette inversion at sample points, temporal noise (two
  consecutive frames differ), and the zoom-to-FOV result. Not yet implemented. These
  land as automated functional tests in a later commit; Phase 1 relies on the unit
  tests plus manual in-editor verification of the same behaviors.
- **Running them**: the editor Automation window (Tools > Test Automation), or headless
  via `UnrealEditor-Cmd <project> -ExecCmds="Automation RunTests InfraredSensor;Quit" -unattended -nop4 -testexit="Automation Test Queue Empty"`.
- The unit tests pass before the Phase 1 code is committed; the functional suite is the
  deferred follow-up noted above.

## 8. Decisions

1. **Implementation style**: C++ core plus HLSL in a material Custom node (section 2).
2. **Render-target format**: `RGBA16f`, for format headroom as colour palettes and
   radiometry arrive.
3. **Capture source**: Final Color (LDR). Required so the post-process material is
   applied and the output is opaque for UI; exposed as an actor property.
4. **Capture cadence**: capture every frame, with an on-demand switch deferred to the
   performance phase.

## 9. Deliverables checklist (maps to Phase 1 acceptance criteria)

- [ ] Plugin compiles; `AInfraredSensor` drops into a level.
- [ ] Render target resolution is configurable; no resolution constant in the math.
- [ ] Zoom changes FOV by the documented formula across a parameterized range.
- [ ] Monochrome output with working white-hot/black-hot switch and basic grading.
- [ ] Per-detector temporal noise present and varying over time.
- [ ] UMG widget displays the feed upscaled, resolution-agnostic.
- [ ] Unit tests pass; automated functional tests deferred to a follow-up (section 7).
