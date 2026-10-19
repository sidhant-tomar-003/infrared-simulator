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

## Phase 2 assets (planned / as they land)

These assets land in Phase 2. Values authoritative in C++ or in committed text are marked;
the binary asset is the thin, validated import. See `design.md` sections 3.5 and 11.

### DT_Scenario_Forest (DataTable)

- Row struct: `FIRScenarioClassRow` (`Stencil : int32`, `ClassName : FName`,
  `DeltaTFromAmbient : float`, `Emissivity : float`). The editor row-struct picker lists this as `IRScenarioClassRow`
  (Unreal strips the leading `F` prefix); it is the same type.
- Source of truth: the committed CSV
  `Plugins/InfraredSensor/Data/Scenarios/ScenarioForest.csv`. The `.uasset` is a generated
  import; a load-and-assert test parses the CSV and asserts the DataTable rows match it.
- Rows are the forest / wildland classes (stencil 0 to 6) from `design.md` section 3.1,
  with class 0 the default background, class 4 warm body, class 5 hotspot / fire.
- Only the forest profile is authored in Phase 2.

### MPC_IRSensor (additions)

- New scalar parameters registered this phase: `ProviderMode` (0 stencil, 1 material,
  2 zero-touch), `AmbientTemp`, and the interim `ThermalSpan`. Authoritative values are the `AInfraredSensor` C++
  defaults, written to the collection each tick, as with the Phase 1 scalars:
  `ProviderMode = 0` (Stencil), `AmbientTemp = 15.0`, `ThermalSpan = 60.0`. The stored asset
  defaults mirror these but are not authoritative.

### Runtime class lookup texture (not committed)

- An `N x 1` `RGBA16f` texture created at runtime by `AInfraredSensor` from the active
  profile DataTable (`R` delta-T, `G` emissivity, `B`/`A` reserved). Set, with its
  companion `NumClasses` scalar, on a per-capture Material Instance Dynamic of
  `M_IRPostProcess`. Not a committed asset; no LFS entry.

### M_IRPostProcess (changes)

- Gains a Custom Stencil `SceneTexture` input, a class-lookup `Texture Object` parameter
  with sampler, and `ProviderMode` / `AmbientTemp` / `ThermalSpan` (from the MPC) and `NumClasses` (from
  the material instance) inputs. The `NumClasses` material default is `0`, so the material
  falls back to luminance when no sensor actor drives it. All added IR
  math stays in `IRPostProcess.ush`; the graph remains a thin wrapper.

### Material-authored base layer (new asset)

- A shared material layer / function carrying the `ThermalMode` branch (section 3.2):
  when `ThermalMode` is on, an opted-in material goes unlit and writes its authored
  temperature to emissive; otherwise it renders normally. Recorded here as it is authored.

### Config/DefaultEngine.ini (custom stencil)

- `r.CustomDepth=3` (custom depth-stencil pass with stencil) under
  `[/Script/Engine.RendererSettings]`, required by the stencil provider. Committed text.

### Load-and-assert checks (Phase 2 additions)

- `DT_Scenario_Forest`: loads; row struct is `FIRScenarioClassRow`; rows equal
  `ScenarioForest.csv`.
- `MPC_IRSensor`: additionally exposes `ProviderMode`, `AmbientTemp`, and `ThermalSpan`.
- `M_IRPostProcess`: still Post Process domain; references `MPC_IRSensor`; compiles.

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
