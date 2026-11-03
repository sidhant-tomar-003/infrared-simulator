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
- Committed test map `Plugins/InfraredSensor/Content/Maps/IRFunctionalTest` (empty level);
  the scene is spawned in C++.
- Tests (`InfraredSensor.Functional.*`): class mapping and precision against the 16-bit
  float figures of `design.md` section 3.1; mean under `k`; noise determinism and CPU and
  GPU parity; slant range; two sensors.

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
| 1. Gate script, engine discovery, build and unit-test steps | Done (durations recorded at sign-off) |
| 2. Load-and-assert asset tests | Implemented; awaiting build and verification |
| 3. GPU functional tests | Planned |
| 4. Documentation and sign-off | Planned |
