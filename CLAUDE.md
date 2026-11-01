# InfraredSensor (UE5) - project guide

Modular infrared / thermal sensor simulation for Unreal Engine 5.5+, delivered as the
`InfraredSensor` plugin. Long-term target: UAV thermal survey (wildfire detection,
wildlife spotting).

This file is a thin entry point, not the source of truth. The documents under `docs/`
are authoritative; read them before changing anything.

## Read first (authoritative)

- `README.md` - overview and status.
- `docs/requirements.md` - scope, functional and non-functional requirements, roadmap.
- `docs/design.md` - architecture, thermal/sensor model, parameters, plugin layout.
- `docs/phase-1-plan.md` - Phase 1 implementation plan and as-built notes.
- `docs/phase-3-plan.md` - Phase 3 checkpoint plan and status.
- `docs/ci-plan.md` - CI/CD plan.
- `docs/standards.md` - coding, commit, LFS, and CI conventions with the per-check reference.
- `docs/asset-reference.md` - as-built configuration of the binary assets.

## Layout

- `Plugins/InfraredSensor/` is the deliverable: `Source/` (C++), `Shaders/` (`.ush`),
  `Content/` (world parameter collection, pipeline and display materials, display widget,
  scenario DataTable, benchmark map).
- The project-level `Content/` is not tracked; the demo/test map is local only.

## Build

Windows with Visual Studio 2022 ("Game development with C++" workload). Build the
editor target:

```
<UE_5.5>\Engine\Build\BatchFiles\Build.bat InfraredSimulatorEditor Win64 Development -Project="<repo>\InfraredSimulator.uproject" -WaitMutex
```

A change to any `UPROPERTY` or `UCLASS` needs a full build; Live Coding does not apply
reflection changes.

## Test

Automation unit tests (`InfraredSensor.*`) run from the editor
(Tools > Test Automation). The headless form below is the intended command, verified
by the pre-push hook / CI (see `docs/ci-plan.md`):

```
<UE_5.5>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe "<repo>\InfraredSimulator.uproject" -ExecCmds="Automation RunTests InfraredSensor;Quit" -unattended -nop4
```

## Conventions

- C++ follows Epic's coding standard (enforced in CI; see `docs/ci-plan.md`).
- Documentation uses a neutral, empirical register: no first- or second-person, no
  advice framing, no conversational asides. State facts and decisions.
- Binary assets (`*.uasset`, `*.umap`) go through Git LFS (`git lfs install` once per
  machine).
- Data and config are text-first: C++ defaults, or committed CSV/JSON imported to
  DataTables. Binary assets are kept thin and validated by load-and-assert tests. See
  `docs/design.md` section 11 and `docs/asset-reference.md`.

## Local settings

The engine install path and concrete build/test commands are in `CLAUDE.local.md`
(git-ignored, not shared).
