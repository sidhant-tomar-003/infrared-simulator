# As-Built Asset Reference

The binary `.uasset` assets cannot be read as text, so their configuration is recorded
here. This is the reference for understanding or reproducing them. Values driven at
runtime are marked as such; their authoritative source is the C++, not the asset. The
data-and-assets convention this follows is in `design.md` section 11.

## MPC_IRSensor (Material Parameter Collection)

Scalar parameters (Phase 1): `Time`, `NETD`, `PaletteIndex`, `Gain`, `Level`.

The asset only registers these names. Stored default values are not authoritative:
`AInfraredSensor` writes all of them to the collection every tick from its C++
properties, whose defaults are the source of truth (`InfraredSensorActor.h`):
`NETD = 0.03`, `Gain = 1.0`, `Level = 0.0`, `PaletteIndex = 0`; `Time` is accumulated
seconds since BeginPlay.

## M_IRPostProcess (Material)

- Material Domain: Post Process.
- A single Custom node:
  - Output Type: CMOT Float 3.
  - Include File Paths: `/Plugin/InfraredSensor/IRPostProcess.ush` (a virtual shader
    path mapped by the plugin module to `Plugins/InfraredSensor/Shaders`).
  - Code: `return IRProcess(SceneColor.rgb, SceneUV, View.ViewSizeAndInvSize.xy, Time, NETD, PaletteIndex, Gain, Level);`
  - Inputs: `SceneColor` (from a SceneTexture node, Scene Texture Id PostProcessInput0),
    `SceneUV` (TexCoord[0]), and `Time`, `NETD`, `PaletteIndex`, `Gain`, `Level` (from
    Collection Parameter nodes on `MPC_IRSensor`).
- The Custom node output connects to Emissive Color.
- All IR math is in `Shaders/IRPostProcess.ush`; the material is only the wiring.

## RT_IRSensor (Render Target)

- Format: RTF RGBA16f.
- Texture Group: 2D Pixels (unfiltered / nearest) for a raw sensor look.
- Size: driven at runtime by `AInfraredSensor::SensorResolution` (the stored size is
  overwritten via `ResizeTarget`).

## WBP_IRDisplay (Widget)

- An Image whose brush displays `RT_IRSensor`.
- Added to the viewport by the demo map's Level Blueprint. The widget asset is tracked;
  the demo map is local and untracked.

## AInfraredSensor (actor placed in a level)

Per-instance references, set when the actor is placed: Post Process Material =
`M_IRPostProcess`, Parameter Collection = `MPC_IRSensor`, Render Target = `RT_IRSensor`.
Capture Source = Final Color (LDR). These are instance properties on the placed actor.

## Validation tests and setup (the irreducibly-visual guard)

Because these assets are binary, they are guarded by load-and-assert automation tests
(engine-backed lane). Intended checks:

- `MPC_IRSensor`: loads; exposes exactly the scalar names `Time`, `NETD`,
  `PaletteIndex`, `Gain`, `Level`.
- `M_IRPostProcess`: loads; Material Domain is Post Process; references `MPC_IRSensor`;
  compiles without error.
- `RT_IRSensor`: loads; format is RGBA16f.
- `WBP_IRDisplay`: loads; contains an Image bound to `RT_IRSensor`.

Setup required to run these:

- A test section in the plugin's test target that loads assets by path, extending the
  current pure-math tests.
- The engine-backed CI lane (self-hosted UE runner) or a local pre-push run, since asset
  loading needs the editor.
- A dedicated, committed minimal test map for the Blueprint functional tests, separate
  from the untracked demo map.

These tests are not implemented in Phase 1; they are the tracked follow-up noted in
`phase-1-plan.md` and `design.md` sections 11 and 12.
