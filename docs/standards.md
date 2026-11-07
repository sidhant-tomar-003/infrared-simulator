# Project standards

Authoritative reference for the conventions this repository enforces and the checks that
enforce them. It covers C++ formatting, naming, commit messages, Git LFS, Markdown, the
CI jobs, and the local Git hooks. Each check lists what it verifies and how to resolve a
failure.

The engine-free checks run in CI and the local hooks (`ci-plan.md` sections 1 and 2). The
engine-backed build and tests run in the `pre-push` hook through
`scripts/ci/engine_gate.sh`, documented in the last section.

## C++ formatting

C++ follows Epic Games' coding standard: tabs for indentation, braces on their own line
(Allman), pointers and references bound to the type (`int32* Ptr`, `FThing& Ref`). The
rules are encoded in `.clang-format` at the repository root.

`.clang-format` sets `ColumnLimit: 0`, so the formatter does not reflow lines by width.
Epic's standard defines no hard column limit, and a width-based reflow would rewrite
conforming code.

The pinned formatter is **clang-format 19.1.7**. CI installs exactly this version, and
local use of the same version keeps results identical. The Visual Studio "Game
development with C++" workload ships a clang-format, and a pinned build is available with
`pip install clang-format==19.1.7`.

Scope: `*.h`, `*.hpp`, `*.inl`, `*.c`, `*.cc`, `*.cpp`. Shaders (`*.ush`/`*.usf`) are not
run through clang-format. Generated Unreal Header Tool output (`*.generated.h`,
`*.gen.cpp`, anything under `Intermediate/`) is excluded and is not tracked in any case.

A formatting failure is corrected in place with `clang-format -i <file>`.

## Naming conventions

Type prefixes follow Epic's standard:

| Symbol                                   | Prefix | Example            |
| ---------------------------------------- | ------ | ------------------ |
| Class derived from `UObject`             | `U`    | `UInfraredSettings`|
| Class derived from `AActor`              | `A`    | `AInfraredSensor`  |
| Class derived from `SWidget` (Slate)     | `S`    | `SThermalView`     |
| Struct (plain data)                      | `F`    | `FInfraredSensorMath` |
| Enum                                     | `E`    | `EThermalPalette`  |
| Template                                 | `T`    | `TThermalBuffer`   |
| Interface (abstract) / its `UINTERFACE`  | `I` / `U` | `IThermalSource` / `UThermalSource` |
| Boolean variable                         | `b`    | `bCaptureEveryFrame` |
| Everything else                          | none   | PascalCase         |

Plugin types add `IR` after the Unreal type prefix (for example `UIRSensorComponent`,
`FIRScenarioClassRow`). `AInfraredSensor` and `FInfraredSensorMath` predate the rule and
keep their names. Assets use the `DT_`, `M_`, `MF_`, `MPC_`, `RT_`, `WBP_`, `IMC_`, and
`IA_` prefixes.

Enforcement is layered, because no engine-free tool verifies identifier naming:

- The **Unreal Header Tool** enforces prefixes on reflected types (`UCLASS`, `USTRUCT`,
  `UENUM`, `UINTERFACE`) at compile time and errors the build on a mismatch. This runs in
  the build step of the engine-backed `pre-push` gate (and of any engine-backed CI later),
  not in the engine-free checks.
- Non-reflected classes, the `b`/`T`/`S` prefixes, and general PascalCase are covered by
  review against this table.

`.editorconfig` declares character-set, line-ending, final-newline, and trailing-whitespace
rules; it does not declare indentation (clang-format is the authority on C++ layout) and
does not verify type prefixes. The `cpp_naming_rule.*` editorconfig keys that drive prefix
hints are a ReSharper/Rider feature, inert under Visual Studio, and are not committed here.

## Commit messages

Commit and pull-request subjects follow Conventional Commits:

```
<type>(<optional-scope>)!: <description>
```

Allowed types: `feat`, `fix`, `docs`, `style`, `refactor`, `perf`, `test`, `build`, `ci`,
`chore`, `revert`. The type is lowercase. A `!` before the colon marks a breaking change.
The subject is at most 72 characters. Examples:

```
feat(sensor): add gain response curve
fix(capture): clamp render target to minimum 1x1
docs: reconcile ci-plan with as-built checks
```

The CI check validates the **pull request title** only, on pull-request events. It is
non-retroactive: existing commit history is never scanned, and GitHub's generated
`Merge ...` / `Revert ...` subjects are accepted unchanged. A pull request merged with a
merge commit carries its individual commit subjects into history; those are governed by
review, while the title is the machine-checked subject.

## Binary assets and Git LFS

Binary assets (`*.uasset`, `*.umap`, and the texture/model/audio/video/font/archive
patterns in `.gitattributes`) are stored through Git LFS, which is installed once per
machine with `git lfs install`.

The LFS integrity check verifies three properties, using plain Git plumbing so it needs
no git-lfs binary and no downloaded objects:

1. The required patterns (`*.uasset filter=lfs`, `*.umap filter=lfs`) are present in
   `.gitattributes`.
2. Every tracked `*.uasset` / `*.umap` is a Git LFS pointer, not a raw binary.
3. No tracked blob larger than 5 MiB is committed outside LFS.

A raw asset committed before LFS tracking is fixed by migrating it into LFS
(`git lfs migrate import --include="<path>"`) or by re-adding it after the
`.gitattributes` rule is in place, then recommitting.

Only the plugin's own `Content/` is tracked. The project-level `Content/` and the
demo/test map are untracked (see `.gitignore`).

## Configuration and machine-local values

Shared settings are committed ini sections written through `UDeveloperSettings` classes.
Machine-specific values (the engine install, the encoder executable) are never committed:
the engine is discovered from the project's engine association, editor-side paths are
per-user settings under `Saved/Config`, and environment variables (`UE_ROOT`,
`CLANG_FORMAT`) serve only as optional overrides. See `design.md` section 8.

## Markdown

Markdown is linted with markdownlint-cli2 (`.markdownlint-cli2.yaml`). The default rule
set applies, with these relaxations: line length (MD013) is off because prose is wrapped
by hand and command lines run long; inline HTML (MD033) is allowed for the pull-request
template; a leading top-level heading (MD041) is not required; a fenced-code language
(MD040) is not required; and duplicate headings (MD024) are allowed under different
parent sections.

## CI checks

All jobs run on GitHub-hosted runners with `GIT_LFS_SKIP_SMUDGE=1` and an lfs-free
checkout, so no LFS bandwidth is consumed. The workflow is `.github/workflows/ci.yml`.

| Job                   | What it verifies                             | Run locally                                   | On failure |
| --------------------- | -------------------------------------------- | --------------------------------------------- | ---------- |
| `clang-format`        | C/C++ matches `.clang-format`                | `bash scripts/ci/clang_format_check.sh --all` | `clang-format -i <file>` on the listed files. |
| `editorconfig`        | Charset, line endings, final newline, trailing whitespace match `.editorconfig` | `npx editorconfig-checker` | Correct the reported lines (charset, line ending, final newline, or trailing whitespace). |
| `lfs-integrity`       | Assets are LFS pointers; no oversized blobs  | `bash scripts/ci/check_lfs_integrity.sh`      | Migrate the reported file into LFS. |
| `markdownlint`        | Markdown matches `.markdownlint-cli2.yaml`   | `npx markdownlint-cli2`                        | Apply the fix named by the MD rule in the output. |
| `conventional-commit` | Pull request title is a conventional subject | `bash scripts/ci/check_conventional_commit.sh "<title>"` | Rename the pull request to `<type>(<scope>): <description>`. |

The `clang-format` and `lfs-integrity` checks are shared scripts under `scripts/ci/`,
invoked identically by CI and the local hooks so the two cannot drift.

## Local git hooks

Hooks live in `scripts/hooks/` and are version-controlled. They are enabled once per clone
with `git config core.hooksPath scripts/hooks`.

- `pre-commit` runs clang-format on staged C/C++ and the LFS check on the staged index. It
  blocks malformed commits before they are created.
- `pre-push` runs clang-format on all tracked C/C++ and the full LFS check, then the
  engine-backed gate (`scripts/ci/engine_gate.sh pre-push`, section "Engine-backed gate"),
  then delegates to `git lfs pre-push` to upload objects.
- `post-checkout`, `post-commit`, `post-merge` are Git LFS passthroughs. They exist
  because `core.hooksPath` bypasses the stock LFS hooks that `git lfs install` writes into
  `.git/hooks`; re-delegating keeps LFS smudge/upload behavior intact.

On Windows the hooks run under the Git for Windows bash shell and require `clang-format`
on `PATH` (or `CLANG_FORMAT` pointing to it). `--no-verify` on `git commit` or `git push`
bypasses them; CI runs the same checks regardless.

## What runs when

Local hooks fire only after `git config core.hooksPath scripts/hooks` has been run in the
clone.

| Event                              | Checks that run                                                                 |
| ---------------------------------- | ------------------------------------------------------------------------------- |
| `git commit`                       | `pre-commit`: clang-format on staged C/C++, LFS integrity on the staged index. Then `post-commit` (LFS passthrough). |
| `git checkout` / branch switch     | `post-checkout` (LFS passthrough).                                              |
| `git merge` / `git pull`           | `post-merge` (LFS passthrough).                                                 |
| `git push`                         | `pre-push`: clang-format on all tracked C/C++, full LFS integrity, the engine-backed gate (build and tests, only when the pushed commits change engine-relevant files), then `git lfs pre-push`. |
| Pull request opened / pushed to / reopened, targeting `main` | All five CI jobs: `clang-format`, `editorconfig`, `lfs-integrity`, `markdownlint`, `conventional-commit`. |
| Push to `main` (for example a merge landing) | Four CI jobs; `conventional-commit` is skipped (it is guarded to pull-request events). |
| Push to any other branch with no open pull request | No CI runs. |
| Editing only a pull request's title or body | No CI re-runs; the default pull-request events exclude `edited`. Push a commit or reopen the pull request to re-check the title. |

Edge behaviors:

- A commit with no staged C/C++ no-ops the clang-format step (it reports nothing to check)
  and still runs the LFS guard.
- The LFS guard skips deletions (it inspects added/copied/modified/renamed paths), but its
  5 MiB threshold flags any oversized blob committed outside LFS, including a file type not
  listed in `.gitattributes`.

## Worked example: a C++ file plus a binary-asset edit

Scenario: a new `.cpp`/`.h` is added, and `M_IRSignal` or `MPC_IRWorld` is re-saved
after changing material or parameter-collection properties (Git LFS replaces the `.uasset`
with a new pointer).

- **`git commit`** (`pre-commit`): clang-format checks the staged `.cpp`/`.h` and blocks the
  commit if either is not Epic-formatted (`clang-format -i <file>` fixes it). The LFS guard
  confirms the re-saved `.uasset` is still a pointer, that `.gitattributes` still carries the
  asset patterns, and that nothing oversized was added outside LFS. The `.uasset` is not sent
  to clang-format.
- **`git push`** (`pre-push`): clang-format runs over all tracked C/C++ (a full sweep, not
  just the diff), the full LFS integrity check runs, then `git lfs pre-push` uploads the new
  `.uasset` binary to the remote LFS store.
- **Pull request** (CI): the five jobs re-run the same formatting, whitespace, and LFS checks
  on GitHub-hosted runners with `GIT_LFS_SKIP_SMUDGE=1` (the `.uasset` is read as a pointer,
  never downloaded), lint any changed Markdown, and check the pull request title. On the Free
  plan these are advisory.

Not verified by the engine-free checks, and covered by the engine-backed `pre-push` gate
(the push changes engine-relevant files, so the gate runs):

- The new C++ is compiled; a build break blocks the push.
- Unreal naming prefixes on new reflected types (`UCLASS`/`USTRUCT`) are checked by the
  Unreal Header Tool during that build.
- The unit tests (`InfraredSensor.*`) run.
- The `.uasset` is validated by CI only as a well-formed pointer. Its contents (a renamed
  parameter, a changed material setting, or drift from the committed text values in
  `asset-reference.md`) are checked by the load-and-assert asset tests in the gate.
- The GPU functional tests render sensor frames, so a material change that alters the
  output (a wrong setting, a shader that no longer matches its C++ mirror) fails the push
  even when every name is right.

The engine-free layer gates form: formatting, LFS integrity, whitespace, pull-request
naming, and documentation. The engine-backed gate verifies that the code builds and the
tests pass; CI does not run it, so a push made with `--no-verify` is not caught later.

## Branch protection

Recommended required status checks on `main`: `clang-format`, `editorconfig`,
`lfs-integrity`, `markdownlint`, `conventional-commit`. The deferred engine-backed job is
added to this list once a self-hosted runner exists.

Required status checks on a private repository need a paid plan (GitHub Pro, Team, or
Enterprise); they are not available on the Free plan. Until the repository is public or
the plan changes, branch protection is not enforced on the remote, CI status is advisory,
and the local hooks are the operative gate.

## Engine-backed gate (Phase 4)

`scripts/ci/engine_gate.sh` builds the editor target and runs the automation tests with
the locally installed engine. The `pre-push` hook runs it; it is also the way to build and
test by hand. It runs from any directory (it finds the repository from its own location):

| Command | What it does |
| --- | --- |
| `scripts/ci/engine_gate.sh engine` | Prints the engine folder and how it was found. |
| `scripts/ci/engine_gate.sh build` | Compiles the editor target (`<Project>Editor`, Development). |
| `scripts/ci/engine_gate.sh test [Filter] [-- Arg...]` | Runs `Automation RunTests <Filter>` (default `InfraredSensor`) in the command-line editor, rendering off-screen; arguments after `--` go to the editor. |
| `scripts/ci/engine_gate.sh all` | The guards below, then `build`, then `test`. |
| `scripts/ci/engine_gate.sh pre-push` | Reads the pushed refs on stdin and runs `all` when the pushed commits change engine-relevant files. |

Behaviour:

- **Engine discovery** (`design.md` section 8.2): `UE_ROOT` if exported; otherwise
  `EngineAssociation` in the `.uproject` through the Windows registry (the launcher's
  install of that version, or a registered source build). Nothing machine-specific is
  committed. On Linux and macOS, `UE_ROOT` is required (untested platforms).
- **When the engine steps run.** Engine-relevant paths are `Plugins/`, `Source/`,
  `Config/`, the `.uproject`, and the gate script. A push whose commits change none of
  them (documentation, CI configuration) reports a skip. For a new branch the commits are
  compared with the remote default branch.
- **Guards** (in `all` and `pre-push`): the gate refuses, listing the files, when
  engine-relevant paths have uncommitted or untracked changes, and when the pushed commit
  is not the one checked out, because it builds and tests the working tree. It stops before
  building when an editor has the project open (Live Coding blocks the build), or when an
  Unreal Build Tool is already building it (a new build would wait silently on its lock),
  naming the process IDs.
- **Interrupting.** Ctrl+C ends the run's Unreal Build Tool and command-line editor
  processes for the project, with their child processes, so an interrupted run leaves
  nothing holding the build lock.
- **Results.** One line per step on the console. Each run's build log, editor log, and
  automation report (`report/index.json`) are in `Saved/IRGate/<time>/`. The test step
  fails on any failed or not-run test, or when no test ran, and then prints each failing
  test with its first five errors and the number of further errors.
- **Duration.** About a minute for a warm run on the reference machine: an incremental
  build, about 13 s of editor start-up, about 30 s of automation start-up, and about 2 s
  for the tests. The first run after a shader change recompiles the stage materials and
  takes about two minutes. Figures: `phase-4-plan.md` section 7.
- **Requirements.** Bash, git, sed, and grep (Git for Windows provides them), and on
  Windows `reg` and PowerShell. No Python or other tools.
- **Which bash.** On Windows, run it from Git Bash. From PowerShell, Git's bash is found
  from wherever `git` is installed (`git.exe` is in `<Git>\cmd`, `bash.exe` in
  `<Git>\bin`):
  `& (Join-Path (Split-Path (Split-Path (Get-Command git).Source)) 'bin\bash.exe') scripts/ci/engine_gate.sh <command>`.
  A plain `bash` typed in PowerShell or cmd is often WSL's Linux bash, which cannot drive
  the Windows engine; the script detects it and says so. The git hooks always use Git for
  Windows' bash.

Resolving a failure: a build failure shows the compiler errors in the build output and in
`build.log`. A test failure prints each failing test and its first errors; the rest are in
`test.log` between `BeginEvents: <test>` and `EndEvents: <test>`. By test group:

| Tests | What they verify | Resolving a failure |
| --- | --- | --- |
| `InfraredSensor.Assets.*` | Each binary asset against the names in `IRContent.h` and the committed CSVs (`asset-reference.md` section 9) | The error names the asset, the item, and both values. Fix the asset (re-save, or re-import the CSV); when the change is intended, change `IRContent.h` (or the CSV) and `asset-reference.md` with it. |
| `InfraredSensor.Functional.*` | Rendered sensor output against the C++ mirrors in `IRMath.h` (`design.md` section 14); needs a GPU | The error gives the pixel, the measured value, and the expected one. A shader and its C++ mirror must change together. A whole frame of plausible but wrong values points at a material setting or at a material that failed to compile and fell back to the engine default (search `test.log` for `LogShaderCompilers` and `LogMaterial` errors). |
| Other `InfraredSensor.*` | Unit tests of the C++ (math, clock, presets, setters, scenario packing) | The error names the check and both values. |

A build that repeats `UbaSessionServer - Delaying N processes from spawning due to memory
pressure` is waiting, without a time limit, for the system's committed memory to fall below
the commit limit (physical memory plus page file). It is a machine condition, not a gate
failure, and affects manual builds equally. The remedies are a larger maximum page file
(the Unreal Build Accelerator's own advice; the maximum reserves no disk space until used)
and ending processes that hold large commitments (Task Manager, Details, the Commit size
column), such as leftover editor or compiler processes or a running WSL virtual machine. `git push --no-verify`
skips the gate deliberately (for example to back up work in progress to a branch); CI does
not run the engine steps, so a skipped gate is not caught later.

A self-hosted GitHub Actions runner with UE 5.5 moves these server-side later, reported as
a required status check. See `ci-plan.md` sections 2 and 4.
