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
checks (build and tests) run in the Phase 4 `pre-push` hook on the developer machine; a
self-hosted runner that moves them into CI is deferred until one is available.

Sections 1-3 are implemented. Conventions and the per-check reference (what each check
verifies, how to run it locally, how to resolve a failure) are in `standards.md`.

## 1. Fast checks (GitHub-hosted, every pull request)

Workflow: `.github/workflows/ci.yml`. All jobs run with `GIT_LFS_SKIP_SMUDGE=1` and an
lfs-free checkout, so no LFS objects are downloaded and no LFS bandwidth is consumed.

- **C++ formatting**: `clang-format` against the repository `.clang-format` aligned with
  Epic's coding standard (pinned clang-format 19.1.7). Script: `scripts/ci/clang_format_check.sh`.
- **Whitespace and line endings**: `.editorconfig`, verified by editorconfig-checker. The
  job enforces charset, LF line endings, final newline, and trailing whitespace;
  indentation is not declared, since clang-format is the authoritative C++ formatter.
  Unreal type-prefix naming is a semantic convention that no engine-free tool
  verifies; it is documented in `standards.md` and enforced by the Unreal Header Tool
  (reflected types, at build time in the engine-backed pre-push gate) and by review.
- **Git LFS integrity**: every `*.uasset` / `*.umap` is an LFS pointer rather than a raw
  binary, no blob over 5 MiB is committed outside LFS, and the `.gitattributes` patterns
  are present. Script: `scripts/ci/check_lfs_integrity.sh` (plain git plumbing; no git-lfs
  binary and no object download required).
- **Documentation and commit-message lint**: markdown lint (markdownlint-cli2,
  `.markdownlint-cli2.yaml`), and a Conventional Commits check. The commit check validates
  the pull request title only, on pull-request events; it is non-retroactive, so existing
  history is never scanned. Script: `scripts/ci/check_conventional_commit.sh`.

## 2. Local git hooks (developer machine)

Hooks live in `scripts/hooks/` and are version-controlled. They are enabled once per clone
with `git config core.hooksPath scripts/hooks`.

Because `core.hooksPath` bypasses the stock hooks `git lfs install` writes into
`.git/hooks`, the hooks here re-delegate to Git LFS (`post-checkout`, `post-commit`,
`post-merge`, and the tail of `pre-push`) so LFS behavior is preserved.

- **`pre-commit`**: `clang-format` on staged C/C++ and the LFS guard on the staged index.
  Blocks malformed commits before they are created.
- **`pre-push`**: runs the engine-free checks over the full tree (`clang-format` on all
  tracked C/C++, full LFS integrity), then the engine-backed gate below, then delegates to
  `git lfs pre-push`.
- **`pre-push` (Phase 4, engine-backed; `scripts/ci/engine_gate.sh`)**: the main local
  gate, run when the pushed commits change engine-relevant files (documentation-only pushes
  skip it), and refusing when the working tree differs from what is pushed
  (`standards.md`, "Engine-backed gate"). Using the locally installed engine it
  (1) compiles the editor target (the build must succeed), (2) runs the unit tests,
  (3) runs the load-and-assert asset tests that check the binary assets against the names
  in `IRContent.h` and the committed CSVs (`asset-reference.md` section 9), and (4) runs the
  GPU functional tests, which render sensor frames and compare them with the C++ mirrors
  of the shaders (`design.md` section 14). It catches build breaks, binary/text drift, and
  wrong sensor output before a push reaches a pull request, in about a minute on the
  reference machine, and is the interim engine-backed gate until a self-hosted runner
  exists. The compile step also enforces Unreal naming prefixes on reflected types via
  the Unreal Header Tool. The engine is located from the project's engine association,
  with an exported `UE_ROOT` as an optional override (`design.md` section 8.2).

## 3. Branch protection

Recommended required status checks on `main`: `clang-format`, `editorconfig`,
`lfs-integrity`, `markdownlint`, `conventional-commit`.

Required status checks on a private repository need a paid plan (GitHub Pro, Team, or
Enterprise) and are unavailable on the Free plan. Until the repository is public or the
plan changes, branch protection is not enforced on the remote, CI status is advisory, and
the local hooks are the operative gate. The deferred engine-backed job is added to the
required set once a self-hosted runner exists.

## 4. Deferred: engine build and test (self-hosted)

- A self-hosted GitHub Actions runner with UE 5.5 compiles the editor target and runs
  the automation tests headless, for example:
  `UnrealEditor-Cmd <project> -ExecCmds="Automation RunTests InfraredSensor;Quit" -unattended -nop4 -RenderOffscreen`
  reported as a required status check (the command `engine_gate.sh test` runs). The
  runner needs a GPU, because the functional tests render (they are left out under
  `-nullrhi`). Added when a dedicated always-available runner exists.

## Cost

- Public repository: GitHub Actions is free and unlimited.
- Private repository (Free plan): 2,000 included Actions minutes per month; the fast
  checks use a small fraction at solo cadence.
- Self-hosted runners: no per-minute charge.
- With no payment method on file, usage is blocked at the quota rather than billed, so
  there is no risk of unexpected charges.

## Implementation artifacts

- `.github/workflows/ci.yml` (fast checks).
- `.clang-format`, `.editorconfig`, `.ecrc`, `.markdownlint-cli2.yaml`.
- `scripts/ci/` shared check scripts (clang-format, LFS integrity, conventional commit) and
  the engine-backed gate (`engine_gate.sh`).
- `scripts/hooks/` version-controlled hooks, enabled with `core.hooksPath`.
- `standards.md` (conventions and the per-check reference).
- Branch protection configured on the remote (deferred; see section 3).

## Decisions

- **2026-10-13** CI uses engine-free GitHub-hosted checks plus local hooks initially;
  the self-hosted UE build-and-test job is deferred until a runner is available.
  Rationale: zero cost and fast to stand up, while still gating formatting, LFS
  integrity, and documentation on every pull request.
- **2026-10-13** The `pre-push` hook (compile the editor target, math unit tests, and
  load-and-assert asset-consistency tests) lands in Phase 2 and is the interim
  engine-backed gate; a self-hosted CI runner moves these server-side later.
  (Rescheduled 2026-10-20 to Phase 4, after the pipeline refactor.)
- **2026-10-13** The Conventional Commits check validates the pull request title only and
  is non-retroactive. Rationale: history uses merge commits and pre-convention subjects;
  the title is the one subject under review and can be checked without flagging the past.
- **2026-10-13** Branch protection is documented but not enforced: required status checks
  on a private repository need a paid plan. The local hooks are the operative gate until
  the repository is public or the plan changes; CI status is advisory meanwhile.
- **2026-10-13** `clang-format` runs on the staged diff in `pre-commit` (fast feedback)
  and over all tracked C/C++ in `pre-push` and CI (full sweep). The pinned version is
  clang-format 19.1.7.
- **2026-10-13** `.editorconfig` enforces whitespace and line endings only (indentation
  left to clang-format); Unreal type-prefix naming is enforced by UHT (reflected types)
  and review, documented in `standards.md`. The ReSharper/Rider `cpp_naming_rule.*`
  editorconfig keys are not committed: they are inert under Visual Studio.
- **2026-10-18** The Phase 2 engine-backed gate is implemented as a shared
  `scripts/ci/engine_gate.sh` invoked by the `pre-push` hook at its marked seam, taking
  the engine location from a git-ignored `.env` (`UE_ROOT`) with a committed
  `.env.example`. See `standards.md`. (Superseded by the 2026-10-20 entry below.)
- **2026-10-18** Phase 2 ships the forest profile only; the load-and-assert asset tests
  cover `MPC_IRSensor` (adding `ProviderMode`, `AmbientTemp`), `M_IRPostProcess`, and
  `DT_Scenario_Forest` against its source CSV.
- **2026-10-20** The engine-backed gate is Phase 4, directly after the pipeline refactor, so
  its load-and-assert tests target the refactored assets. It locates the engine from
  `EngineAssociation` in the `.uproject` through the engine's registry entries, with an
  exported `UE_ROOT` as an optional override; no `.env` file is used. Rationale: no
  machine-specific value is committed or required in a repository file.
- **2026-11-01** The engine-backed gate runs only when the pushed commits change
  engine-relevant files; documentation-only pushes run the engine-free checks only. It
  refuses when engine-relevant paths have uncommitted or untracked changes, or when the
  pushed commit is not the one checked out, because it builds the working tree. Building a
  clean checkout of the pushed commit was rejected as too slow (full rebuild and LFS
  download per push). The GPU functional tests run in the gate within a budget of about 5
  minutes per warm run (`phase-4-plan.md`).
- **2026-11-08** Phase 4 signed off (`phase-4-plan.md` section 7). A warm gate run measured
  about a minute with all 38 tests, so the functional tests stay in every gate run. When the
  gate fails it prints each failing test with its first errors.
