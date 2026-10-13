# CI/CD Plan

## Overview

Continuous integration for the repository. The constraint that shapes the design:
compiling the project and running its UE automation tests requires Unreal Engine 5.5
installed on the runner. GitHub-hosted runners do not provide Unreal Engine (it is
tens of gigabytes), so any build or test job requires a self-hosted runner or a cloud
UE image. CI is therefore split into a fast layer that needs no engine and a deferred
heavy layer that does.

## Current scope

Fast, engine-free checks on GitHub-hosted runners, plus local git hooks. Engine-backed
checks (build and tests) run in the Phase 2 `pre-push` hook on the developer machine; a
self-hosted runner that moves them into CI is deferred until one is available.

## 1. Fast checks (GitHub-hosted, every pull request)

- **C++ formatting**: `clang-format` against a repository `.clang-format` aligned with
  Epic's coding standard.
- **Naming conventions**: Unreal naming checked via `.editorconfig`.
- **Git LFS integrity**: every `*.uasset` / `*.umap` is an LFS pointer rather than a
  raw binary, no oversized blob is committed outside LFS, and the `.gitattributes`
  patterns are present.
- **Documentation and commit-message lint**: markdown lint, and a conventional commit
  subject check.
- Jobs run with `GIT_LFS_SKIP_SMUDGE=1`, so CI does not download LFS objects and does
  not consume the LFS bandwidth allowance.

## 2. Local git hooks (developer machine)

- **`pre-commit`**: `clang-format` check and the LFS guard. Fast; blocks obviously
  broken commits before they are created.
- **`pre-push`**: the main local gate, introduced in Phase 2. Using the locally
  installed engine it (1) compiles the editor target (the build must succeed), (2) runs
  the math unit tests, and (3) runs the load-and-assert asset tests that confirm the
  binary assets are consistent with their committed text values (MPC parameter names,
  material domain and references, and each scenario DataTable against its source CSV;
  see `asset-reference.md`). It catches build breaks and binary/text drift before a push
  reaches a pull request, and is the interim engine-backed gate until a self-hosted
  runner exists.

## 3. Branch protection

- Require the fast checks as passing status checks before a change can merge to `main`.

## 4. Deferred: engine build and test (self-hosted)

- A self-hosted GitHub Actions runner with UE 5.5 compiles the editor target and runs
  the automation tests headless, for example:
  `UnrealEditor-Cmd <project> -ExecCmds="Automation RunTests InfraredSensor;Quit" -unattended -nop4`
  reported as a required status check. Added when a dedicated always-available runner
  exists.

## Cost

- Public repository: GitHub Actions is free and unlimited.
- Private repository (Free plan): 2,000 included Actions minutes per month; the fast
  checks use a small fraction at solo cadence.
- Self-hosted runners: no per-minute charge.
- With no payment method on file, usage is blocked at the quota rather than billed, so
  there is no risk of unexpected charges.

## Implementation artifacts

- `.github/workflows/ci.yml` (fast checks).
- `.clang-format` and `.editorconfig`.
- Hook scripts (for example under `scripts/hooks/`) or a hook-manager configuration.
- Branch protection configured on the remote.

## Decisions

- **2026-10-13** CI uses engine-free GitHub-hosted checks plus local hooks initially;
  the self-hosted UE build-and-test job is deferred until a runner is available.
  Rationale: zero cost and fast to stand up, while still gating formatting, LFS
  integrity, and documentation on every pull request.
- **2026-10-13** The `pre-push` hook (compile the editor target, math unit tests, and
  load-and-assert asset-consistency tests) lands in Phase 2 and is the interim
  engine-backed gate; a self-hosted CI runner moves these server-side later.
