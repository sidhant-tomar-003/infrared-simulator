# Infrared Sensor Simulator (UE5)

A modular infrared / thermal sensor simulation for Unreal Engine 5.5+, delivered as a
self-contained plugin. It renders a physically plausible long-wave infrared view from any
rig, with the sensor model exposed through runtime parameters.

The long-term target is airborne survey work: a UAV flying thermal reconnaissance over a
forest for wildfire detection, wildlife spotting, and similar tasks.

## Core principles

- **Modular.** The sensor is a drop-in plugin applied to any scene without rewriting the
  scene's materials (a zero-touch default exists); additional detail is authored only
  where needed. Several sensors can observe one scene at the same time.
- **Unit-agnostic.** No hardcoded resolutions and no hardcoded distances. Detector
  resolution, render quality, and sensor range are parameters. The same math models a
  160×120 sensor and a 1280×1024 one, a sensor that loses fidelity past ten metres and one
  usable to kilometres.
- **Parameter-driven.** World conditions are shared; each sensor has its own parameters,
  changeable at runtime through a validated API, input bindings, or Sequencer.
- **Reproducible.** A simulation clock drives everything time-dependent. Live preview runs
  in real time; recordings replay a flight at fixed time steps, independent of render
  speed, and produce identical output on every run.

## Status

Phases 1 to 5 are complete: capture and IR rendering (1); the stencil-class provider and
forest profile (2); the two-stage pipeline, sensor component and world environment,
runtime control, presets, and benchmark (3); the engine-backed verification gate, with
build, unit, asset, and GPU functional tests on every push that changes engine files (4);
and recording and replay, with fixed-step render mode, disk output, and encoding (5). The
sign-offs are in `docs/phase-3-plan.md` section 6, `docs/phase-4-plan.md` section 7, and
`docs/phase-5-plan.md` section 7. The roadmap is in `docs/requirements.md` section 5.

## Building and testing

`scripts/ci/engine_gate.sh build` compiles the editor target and `scripts/ci/engine_gate.sh
test` runs all automation tests, with the engine found from the project's engine
association (run from Git Bash on Windows). Enable the git hooks once per clone with
`git config core.hooksPath scripts/hooks`; the `pre-push` hook then runs both on every push
that changes engine files. Details: `docs/standards.md`, "Engine-backed gate".

## Using the plugin

1. Place an **IR Thermal Environment** in the level. It holds the ambient temperature and
   the scenario profile (forest by default).
2. Place an **IR Sensor**, or add an **IR Sensor** component to any rig. It looks along +X;
   choose a sensor preset and fidelity in its details.
3. Tag surfaces with Render CustomDepth Pass and a Custom Stencil class from the scenario
   profile (`docs/design.md` section 3.2). Untagged surfaces read as the background class.
4. Show the output: create `WBP_IRDisplay` and add it to the viewport (it finds the first
   sensor, or one by actor tag).
5. Optional live controls: add an **IR Sensor Input** component to any actor (default keys
   in `docs/asset-reference.md` section 4.2).
6. Record (Play-in-Editor or `-game`, editor builds). `IR.Record <Level Sequence>` renders
   every sensor frame by frame in fixed-step time, driven by an authored sequence or a Take
   Recorder take, to PNG, 32-bit EXR (kelvin, class, range), `frames.csv`, and
   `manifest.json` under `Saved/IRRecordings`, then encodes each display sequence with
   ffmpeg (H.264 MP4 by default). Options: `Frames=`, `Rate=`, `Fidelity=`,
   `BeautyView=0`, `Warmup=`, `Label=`, `Encode=0`; `IR.Record Stop` ends early.
   `IR.Capture Start|Stop` records on the realtime clock instead, and `IR.Encode`
   re-encodes a session. Details: `docs/design.md` section 6; taking a live session:
   `docs/asset-reference.md` section 6.1.

Everything is also controllable from Blueprint and C++ through the sensor's validated
setters (`docs/design.md` section 7.2). The project needs `r.CustomDepth=3` (custom depth
with stencil), as set in this project's `Config/DefaultEngine.ini`.

- `docs/requirements.md` - scope, functional and non-functional requirements, roadmap, acceptance criteria.
- `docs/design.md` - architecture, the thermal and sensor model, recording, parameters, performance, plugin layout.
- `docs/phase-1-plan.md` - Phase 1 implementation plan and as-built notes (historical).
- `docs/phase-3-plan.md` - Phase 3 checkpoint plan and status.
- `docs/phase-4-plan.md` - Phase 4 checkpoint plan, as-built notes, and sign-off.
- `docs/phase-5-plan.md` - Phase 5 checkpoint plan, as-built notes, and verification.
- `docs/ci-plan.md` - CI/CD plan.
- `docs/standards.md` - coding, commit, LFS, and CI conventions and the per-check reference.
- `docs/asset-reference.md` - as-built configuration of the binary assets.
- `docs/backlog.md` - candidate future features, not yet scheduled.

## Target engine

Unreal Engine 5.5 or newer.
