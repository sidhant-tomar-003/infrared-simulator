# Phase 4 Implementation Plan: Engine-Backed Verification Gate

Companion to `requirements.md` (section 5, Phase 4; acceptance criteria in section 4.4,
NFR-9), `design.md` (sections 8.2 and 14), `ci-plan.md` (section 2), and `standards.md`
(engine-backed gate). This plan is the build order for Phase 4, divided into checkpoints.

Status: agreed 2026-11-01. The requirement changes of section 2 are applied to
`requirements.md`; the decisions are in section 2 and `ci-plan.md`.

## 1. Review of the Phase 4 requirements

The Phase 4 requirements were written before Phase 3. Phase 3 changed what the gate has to
protect and showed which failures cost the most time:

- **Silent failures were the expensive ones.** A misnamed material parameter
  (`PaletteIndex`) and the post-process material skipped for lack of a view state both
  produced a plausible but wrong image with no error. Asset renames (`MPC_IRSensor` to
  `MPC_IRWorld`, `ScenarioForest` to `DT_Scenario_Forest`) can break the C++ default
  references the same way. The asset checks therefore have to cover parameter names and
  asset paths, not only material domain and references.
- **The asset set grew.** The list in `requirements.md` names the collection, material
  domain and references, and the two DataTables. Phase 3 added the stage 1 and stage 2
  materials, the display material, the display widget's parent class and image binding,
  the input actions and mapping context, and C++ default references to seven assets.
- **Shader behaviour has no automated check.** The unit tests verify the C++ mirrors
  (`IRMath.h`), not the shaders. Three Phase 3 acceptance items were deferred to "Phase 4
  functional tests" (`phase-3-plan.md` section 6): signal precision, the mean under `k`,
  and GPU determinism. The Phase 4 requirement does not mention functional tests, so they
  have no home. They need a GPU read-back, which the gate can provide.
- **The gate must test what is pushed.** A `pre-push` hook sees the working tree, which can
  differ from the pushed commits. Uncommitted changes to source or assets would make the
  gate pass or fail on something that is not being pushed.
- **The editor is usually open.** With Live Coding active, Unreal Build Tool refuses to
  build the editor target. A gate that fails with a build error in that case would read as
  a code problem.
- **Cost per push.** A full gate (compile, editor start, tests) takes minutes. Pushes that
  change only documentation gain nothing from it.

## 2. Proposed requirement changes

To `requirements.md` section 5 (Phase 4) and section 4.4, and NFR-9:

1. **Asset drift checks (replaces the current list).** Load-and-assert tests for: the
   world collection's exact scalar names; each pipeline material's domain, blendable
   location or shading model, and every parameter name the C++ sets (one shared list in C++
   used by both the component and the tests); the collection references; the display
   material and the display widget (parent class, `SensorImage`); each DataTable against its
   CSV, field by field; the input actions' value types and the mapping context against the
   documented key table; and every asset path the C++ references by default.
2. **GPU functional tests (new).** Rendered with a read-back: class mapping and signal
   precision; the mean of a uniform surface unchanged under `k`; noise identical for the
   same frame index and seed, different across frames, and equal to the C++ noise for the
   same detector (CPU and GPU parity of `IRCommon.ush`); slant range; two sensors at once.
3. **What the gate tests (agreed: refuse).** The gate builds and tests the working tree,
   but a push sends commits. When the two differ the result describes the wrong thing,
   both ways: an uncommitted experiment can fail good commits, and a file that exists on
   disk but was never added (a new source file or asset) lets the local build pass while
   the pushed branch is broken. So the gate refuses, listing the files, when
   engine-relevant paths have uncommitted or untracked changes (ignored files such as
   `Saved/` do not count) or when the pushed commit is not the one checked out. Building a
   clean checkout of the pushed commit instead would mean a full rebuild and a fresh LFS
   download per push; stashing automatically is fragile with binary assets and an open
   editor. `git push --no-verify` is the deliberate bypass.
4. **When the engine steps run (agreed).** The engine steps run when the pushed commits
   change an engine-relevant path (plugin source, shaders, content, and data; project
   source; `Config/`; the project and plugin descriptors; the gate script itself).
   Documentation-only pushes run the engine-free checks only. NFR-9 reads "every push that
   changes engine-relevant files".
5. **Editor open.** The gate detects a running editor for this project and stops before
   building, with instructions (close the editor, or push with `--no-verify` knowingly).
6. **Results.** Each run writes its logs and the automation report to
   `Saved/IRGate/<time>/`, and prints a one-line summary per step.

Agreed also: the GPU functional tests run in every gate run that runs the engine steps,
within a budget of about 5 minutes for a warm gate run; if the measured time exceeds it,
they move to an opt-in run.

## 3. Design decisions to settle in the first checkpoint

These depend on engine behaviour and are confirmed by a spike before the rest is built:

- **Rendering in automation.** The functional tests need a real RHI. Planned: run the
  editor's command-line executable without `-nullrhi`, with off-screen rendering, and load
  a committed, nearly empty test map in Play-in-Editor from a latent automation test. The
  scene (surfaces, classes, environment, sensors) is spawned from C++, so it is text and
  reviewable; the map itself is an empty level. Fallback: run
  the functional tests in a separate editor invocation with a window.
  As built (checkpoint 3): no map and no Play-in-Editor. Each test creates a transient game
  world with the engine's `FTestWorldWrapper` (`Tests/AutomationCommon.h`), begins play,
  spawns the scene, and never ticks the world, so only the frames the test asks for are
  rendered. A scene capture renders into its own target on the render thread without a
  viewport (`USceneCaptureComponent2D::CaptureScene`), so nothing needs a level or a window.
  The tests are flagged `NonNullRHI` and run in the gate's `UnrealEditor-Cmd` with
  `-RenderOffscreen` (D3D12 on the reference machine). This supersedes the committed test
  map (`design.md` section 15).
- **Rendering a chosen frame.** Tests and the Phase 5 recorder both need to render a
  sensor frame for an explicit frame index. Planned: a C++ `RenderFrameNow(FrameIndex)` on
  the sensor component, used by the tests now and the recorder later.
- **Read-back.** Synchronous read of the radiometric and signal targets in the test
  (blocking is acceptable there). The asynchronous read-back of the disk sink stays in
  Phase 5.
- **Test results.** The gate reads the automation report (`-ReportExportPath`) rather than
  the exit code or log text, and fails on any failed or missing test.
- **Engine discovery on Windows.** `reg query` on the launcher key from the hook's shell
  (Git for Windows), with path conversion disabled for its arguments; confirmed on the
  reference machine.
- **Environment.** The gate is repository tooling under `scripts/`, not part of the
  plugin. It needs only what Git for Windows provides (Bash, git, sed, grep) plus the
  Windows `reg` and PowerShell; no Python or jq. It locates the repository from its own
  path, so it runs from any working directory, and nothing machine-specific is committed.
  Windows is the supported and tested platform. On Linux and macOS it runs with `UE_ROOT`
  set (the platform's `Build.sh` and editor binary), untested; discovery there through
  Epic's `Install.ini` is a later addition.

## 4. Checkpoints

### Checkpoint 1: Gate script, engine discovery, build and unit-test steps

- `scripts/ci/engine_gate.sh`: engine discovery (`UE_ROOT`, then `EngineAssociation` and
  the registry, then a failure with instructions; `design.md` section 8.2), the
  uncommitted-change guard, the editor-open guard, the build step (`Build.bat`), the test
  step (`UnrealEditor-Cmd`, automation report parsed), logs under `Saved/IRGate/`.
  Subcommands `build`, `test`, and `all`, so the same script replaces the long commands
  used for manual builds and test runs.
- `pre-push`: calls the gate at the Phase 4 seam; engine steps only when engine-relevant
  paths changed (if agreed, section 2 item 4).
- Spike for section 3 (rendering in automation, report format).

Verify: discovery on the reference machine without `UE_ROOT`; a push with a deliberate
compile error is blocked; a push with a deliberately failing unit test is blocked; a clean
push passes; a docs-only push skips the engine steps; the editor-open and
uncommitted-change guards stop the gate with their messages; gate duration recorded.

### Checkpoint 2: Load-and-assert asset tests

- Shared parameter-name lists in C++ (stage 1, stage 2, display material), used by the
  component's validation and by the tests.
- Tests (`InfraredSensor.Assets.*`): the checks of section 2 item 1, against
  `asset-reference.md` sections 1 to 6. DataTables are compared field by field with a
  transient table parsed from the CSV, so float formatting cannot cause false failures.
- `asset-reference.md` section 9 updated to the tests as built.
- As built: the names live in `Public/IRContent.h` (`FIRAssetPaths`, `FIRMaterialParams`),
  used by the sensor, environment, display widget, settings, and input component; the tests
  also check each Custom node's include path (the checkpoint 3 failure mode of an
  `#include` typed into the code) and the widget's image binding.
- First run: the mapping test found the Level keys swapped in `IMC_IRSensorDefault` (asset
  fixed) and the Pulse interval at 1.0 rather than the documented 0.1 (1.0 kept, docs
  changed; `design.md` section 15). The editor log showed each material dropping its
  include at load because the shader path was mapped after the materials loaded; the
  mapping moved to an `InfraredSensorShaders` module at PostConfigInit, and each material
  test now checks that the include survives in the cached expression data.

Verify: all pass on the current assets; each check fails on a deliberate drift (a CSV
value changed without re-import, a renamed material parameter, a renamed asset), then the
drift is reverted.

### Checkpoint 3: GPU functional tests

- `RenderFrameNow` on the sensor component; synchronous read-back helpers for tests.
- No committed test map: the scene is built in C++ in a transient world (section 3; the
  plan had an empty committed map loaded in Play-in-Editor).
- Tests (`InfraredSensor.Functional.*`): class mapping and precision against the 16-bit
  float figures of `design.md` section 3.1; mean under `k`; noise determinism and CPU and
  GPU parity; slant range; two sensors.
- As built: `Private/Tests/IRFunctionalTests.cpp`, five tests. The scene is engine cube
  panels with custom stencil values, a test profile of eight classes whose offsets fall in
  different 16-bit float bands, and sensors at the origin with a 90° field of view and no
  noise unless the test sets it. A panel covering the top-right quarter of the view has its
  edges on the image centre lines, which are pixel and detector boundaries at every `k`, so
  every pixel and detector has one exact expected value; that scene also checks the image
  orientation (+Y right, +Z up). Expected values come from the C++ mirrors in `IRMath.h`
  and the CPU's 16-bit float conversion. The environment's `SetAmbientTemp` and
  `SetScenarioProfile` now apply at once during play, because the test world does not tick.
- Found while designing the determinism check, from the engine source: the capture ran the
  project's anti-aliasing. The capture now disables it (`design.md` section 2.2). Expected
  from the source: TSR jitter, changing between captures. Measured in the drift check (the
  line removed, 3 of 38 failing): a deterministic blend of the stage 1 output at edges
  (class 0.1 and 1.9 either side of a class 0 to 2 edge; ranges at the image border off by up
  to 0.13 m), failing `MeanUnderK`, the parity check of `Noise`, and `SlantRange`; the
  identical-frames check passed. So the anti-aliasing that ran was a post-process filter
  (FXAA), not a temporal method. The noise test still requires identical frames, which
  guards against any future jitter.
- First run (34 of 36 passed): `ClassMapping` found that the only negative class offset
  read as 0, because the engine clamps a material's emissive output at zero unless the
  material allows negative emissive colour. This affected every colder-than-ambient class
  since Phase 2 (water in the forest profile) and the dark half of the luminance fallback.
  Fixed in `M_IRSignal` and checked by `InfraredSensor.Assets.SignalMaterial`.
  `SlantRange` found the GPU range about 0.05% short of the C++ mirror at 10 m, just over one
  16-bit step at the edges of the view. The tests now log the measured ratio, and `FarRange`
  was added to check ranges up to 20 km.
- Second run (36 of 37 passed): `FarRange` measured ratios of 0.99963 (50 m), 0.99898
  (600 m), 0.99776 (2 km), and 0.97998 (20 km). They fit two effects. The engine decodes
  scene depth as `D / (1 + 1e-8 * D)` (`CreateInvDeviceZToWorldZTransform`, an epsilon that
  avoids a division by zero for the sky), a loss that grows with distance; stage 1 now undoes
  it (`IR_SceneDepthFromEngine`, mirrored and unit-tested in `FIRGeometry`). The rest, about
  half a 16-bit step at every distance, is the write to the 16-bit target rounding toward
  zero; the range tolerance is one step plus 0.02% (`design.md` section 3.1).

Verify: all pass; the parity test fails if `IRCommon.ush` is changed without
`IRMath.h` (checked once, then reverted); gate duration with the functional tests.

### Checkpoint 4: Documentation and sign-off

- `ci-plan.md`, `standards.md` (engine-backed gate section rewritten as built, per-check
  reference), `design.md` section 14, the hooks `README.md`, the pull request template,
  `README.md`.
- Phase 4 acceptance criteria checked one by one, with the measured gate durations.

## 5. Scope boundaries

Out of scope: the self-hosted CI runner (`ci-plan.md` section 4, still deferred); image
baselines across commits (`backlog.md`); recording and the asynchronous read-back
(Phase 5); performance regression thresholds in the gate (the benchmark stays manual).

## 6. Status

| Checkpoint | Status |
| --- | --- |
| 1. Gate script, engine discovery, build and unit-test steps | Done |
| 2. Load-and-assert asset tests | Done |
| 3. GPU functional tests | Done |
| 4. Documentation and sign-off | Done (section 7) |

## 7. Phase 4 sign-off (2026-11-08)

Acceptance criteria from `requirements.md` section 4.4, each with its evidence:

| Criterion | Evidence | Result |
| --- | --- | --- |
| A push that changes engine-relevant files is blocked by a compile error, a failing unit test, asset drift, or a failing GPU functional test | Checkpoint 1: pushes of a deliberate compile error and of a deliberately failing unit test were refused. The test step fails on any failed test whatever its group, and `pre-push` runs that step unchanged: the checkpoint 2 drift checks (a CSV edited without re-import, a renamed material parameter, a wrong asset path) and the checkpoint 3 drift checks (a changed constant in `IRCommon.ush`, anti-aliasing re-enabled) each failed it | Met |
| A push from a clean tree passes, with the engine located without any committed machine-specific path | Every Phase 4 push since checkpoint 1, the latest `ab50d01` (gate run `20261108-011510`); the engine was found from `EngineAssociation` through the registry, with no `UE_ROOT` | Met |
| The gate refuses, listing the files, with uncommitted or untracked engine-relevant changes or a pushed commit other than the one checked out, and stops before building when the editor has the project open | Checkpoint 1 verification: each refusal lists the files or names the commits; the editor-open guard, and the running-build guard added in checkpoint 1, name the process IDs | Met |
| A documentation-only push runs the engine-free checks only | Checkpoint 1 verification: the gate reports a skip | Met |
| The deferred Phase 3 checks pass as functional tests: signal precision, the mean under `k`, and GPU determinism | `InfraredSensor.Functional.ClassMapping` (precision), `MeanUnderK`, and `Noise` (the same frame twice is identical; CPU and GPU noise parity) | Met |

NFR-9 (every push that changes engine-relevant files passes the gate) is met by the
`pre-push` hook as above; `git push --no-verify` remains the deliberate bypass.

Gate durations on the reference machine (RTX 4060 Laptop GPU, warm derived-data cache),
from the run logs in `Saved/IRGate/`:

| Run | Build | Test step | Total |
| --- | --- | --- | --- |
| Push of `ab50d01`, 38 tests including the 7 functional tests (`20261108-011510`) | 12.7 s (incremental) | 47 s: editor start-up 13 s, automation start-up 30 s, the 38 tests 2.1 s, exit | about 61 s |
| Push of checkpoint 2, 31 tests (`20261103-163540`) | 0.6 s (up to date) | 38 s | about 40 s |
| Checkpoint 1, 21 tests, full plugin compile (`20261102-000758`) | 46 s | 43 s | about 90 s |
| First test run after shaders changed (`20261107-231320`) | | 132 s (stage materials recompiled) | |

A warm gate run takes about a minute, within the 5-minute budget, so the functional tests
stay in every run that runs the engine steps (section 2). The functional tests add about
1 s; the automation framework's start-up between queuing the tests and running the first
one is the largest fixed cost (`backlog.md`).

Defects found by the gate during Phase 4, each fixed with a check that keeps it fixed:

- `IMC_IRSensorDefault` had the Level keys swapped (`InfraredSensor.Assets.InputMappingContext`).
- The shader path was mapped after the materials loaded, so each dropped its include from
  its cached data and `.ush` edits stopped invalidating its shaders (found in the gate's
  editor log; the material tests check the cached include).
- `M_IRSignal` clamped its output at zero, so classes colder than ambient read as ambient
  (`ClassMapping`, `InfraredSensor.Assets.SignalMaterial`).
- The capture's anti-aliasing blended class IDs, offsets, and ranges at edges (`MeanUnderK`,
  `Noise`, `SlantRange`).
- The engine's depth decode made ranges 2% short at 20 km (`FarRange`,
  `InfraredSensor.Geometry.EngineDepth`).

Carried forward:

- The self-hosted runner that moves the gate into CI (`ci-plan.md` section 4).
- `backlog.md`: the untrimmed capture cost change (now also without anti-aliasing), video
  memory including scene textures, and the gate's automation start-up time.
- The Phase 5 items carried from Phase 3 (`phase-3-plan.md` section 6).
