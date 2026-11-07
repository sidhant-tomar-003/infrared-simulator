#!/usr/bin/env bash
#
# Engine-backed gate (docs/phase-4-plan.md, docs/standards.md "Engine-backed gate"). Builds
# the editor target and runs the automation tests with the locally installed engine. The
# pre-push hook runs it; it is also the way to build and test by hand.
#
# Usage (from any directory; the repository is found from this script's location):
#   engine_gate.sh engine                 Print the engine root and how it was found.
#   engine_gate.sh build [-- Arg...]      Compile the editor target. Arguments after -- go to
#                                         Unreal Build Tool unchanged.
#   engine_gate.sh test [Filter] [-- Arg...]
#                                         Run automation tests (default filter: InfraredSensor).
#                                         Arguments after -- go to the editor unchanged.
#   engine_gate.sh all                    Guards, then build, then test. The working tree
#                                         must have no uncommitted engine-relevant changes.
#   engine_gate.sh pre-push               Read the pre-push ref lines on stdin; run "all"
#                                         when the pushed commits change engine-relevant
#                                         files, otherwise report a skip.
#
# Engine discovery (docs/design.md section 8.2): $UE_ROOT if set; otherwise, on Windows,
# EngineAssociation in the .uproject through the registry (launcher version or source-build
# GUID). Nothing machine-specific is committed. Windows is the supported platform; Linux and
# macOS work with UE_ROOT set (untested).
#
# Needs only Bash, git, sed, and grep (Git for Windows provides them), plus reg and
# PowerShell on Windows. The build output is shown live; the test step shows each test's
# result. Full logs and the automation report go to Saved/IRGate/<time>/.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(git -C "$script_dir" rev-parse --show-toplevel)"
cd "$repo"

# Paths whose changes need the engine steps (git pathspecs). Everything else, such as docs/
# and .github/, is checked by the engine-free checks only.
engine_paths=(Plugins Source Config '*.uproject' scripts/ci/engine_gate.sh)

log() { printf '[engine-gate] %s\n' "$*"; }
fail() { printf '[engine-gate] FAILED: %s\n' "$*" >&2; exit 1; }

# ---------------------------------------------------------------------------- platform

case "$(uname -s)" in
  MINGW* | MSYS* | CYGWIN*) platform=Win64 ;;
  Linux*)
    # On Windows, "bash" typed in PowerShell or cmd is often WSL's, which reports Linux and
    # cannot drive the Windows engine. The git hooks always use Git for Windows' bash.
    if grep -qi microsoft /proc/version 2>/dev/null; then
      fail "running under WSL, which cannot drive the Windows engine. Run it from Git Bash (Git for Windows), or see \"Which bash\" in docs/standards.md for the PowerShell form."
    fi
    platform=Linux
    ;;
  Darwin*) platform=Mac ;;
  *) fail "unsupported platform '$(uname -s)'." ;;
esac

# Native path for arguments handed to engine executables.
native_path() {
  if [ "$platform" = Win64 ]; then cygpath -w "$1"; else printf '%s\n' "$1"; fi
}

# ---------------------------------------------------------------------------- project

shopt -s nullglob
uprojects=("$repo"/*.uproject)
shopt -u nullglob
[ "${#uprojects[@]}" -eq 1 ] || fail "expected exactly one .uproject at the repository root, found ${#uprojects[@]}."
project="${uprojects[0]}"
project_name="$(basename "$project" .uproject)"
editor_target="${project_name}Editor"

# ---------------------------------------------------------------------------- engine

engine_root=""
engine_source=""

registry_value() { # key value -> data of a REG_SZ value, or nothing
  MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' reg.exe query "$1" /v "$2" 2>/dev/null |
    sed -n 's/^.*REG_SZ[[:space:]]*//p' | tr -d '\r' | head -n 1
}

resolve_engine() {
  if [ -n "${UE_ROOT:-}" ]; then
    engine_root="$UE_ROOT"
    engine_source="UE_ROOT"
  elif [ "$platform" = Win64 ]; then
    local association
    association="$(sed -n 's/.*"EngineAssociation"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$project" | head -n 1)"
    [ -n "$association" ] || fail "no EngineAssociation in $(basename "$project"); set UE_ROOT to the engine folder."
    local found=""
    if [[ "$association" =~ ^[0-9]+\.[0-9]+$ ]]; then
      found="$(registry_value "HKLM\\SOFTWARE\\EpicGames\\Unreal Engine\\$association" InstalledDirectory)"
      engine_source="registry: launcher install of $association"
    else
      found="$(registry_value "HKCU\\SOFTWARE\\Epic Games\\Unreal Engine\\Builds" "$association")"
      engine_source="registry: source build $association"
    fi
    [ -n "$found" ] || fail "engine '$association' (EngineAssociation) is not registered on this machine; set UE_ROOT to the engine folder."
    engine_root="$(cygpath -u "$found")"
  else
    fail "set UE_ROOT to the engine folder (automatic discovery is Windows-only for now)."
  fi

  case "$platform" in
    Win64)
      build_script="$engine_root/Engine/Build/BatchFiles/Build.bat"
      editor_cmd="$engine_root/Engine/Binaries/Win64/UnrealEditor-Cmd.exe"
      ;;
    Linux)
      build_script="$engine_root/Engine/Build/BatchFiles/Linux/Build.sh"
      editor_cmd="$engine_root/Engine/Binaries/Linux/UnrealEditor"
      ;;
    Mac)
      build_script="$engine_root/Engine/Build/BatchFiles/Mac/Build.sh"
      editor_cmd="$engine_root/Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
      ;;
  esac
  [ -f "$build_script" ] || fail "no build script at $build_script (engine from $engine_source)."
  [ -f "$editor_cmd" ] || fail "no editor executable at $editor_cmd (engine from $engine_source)."
}

# ---------------------------------------------------------------------------- run folder

run_dir=""
ensure_run_dir() {
  if [ -z "$run_dir" ]; then
    run_dir="$repo/Saved/IRGate/$(date +%Y%m%d-%H%M%S)"
    mkdir -p "$run_dir"
  fi
}

# ---------------------------------------------------------------------------- guards

# Lists running editors and Unreal Build Tool instances whose command line names this
# project, one per line: "<pid> <name> <command line>". Prints nothing when the list cannot
# be read (the callers then continue without it).
list_project_processes() {
  if [ "$platform" = Win64 ]; then
    # Input detached and time bounded: PowerShell started from a Git Bash (mintty) window can
    # otherwise wait on its input indefinitely.
    timeout 30 powershell.exe -NoProfile -NonInteractive -Command \
      "Get-CimInstance Win32_Process -Filter \"Name like 'UnrealEditor%' or Name = 'dotnet.exe'\" | ForEach-Object { '{0} {1} {2}' -f \$_.ProcessId, \$_.Name, \$_.CommandLine }" \
      </dev/null 2>/dev/null | tr -d '\r' | grep -i "${project_name}\.uproject" || true
  else
    # ps rather than pgrep: pgrep's full-command-line flags differ between Linux and macOS.
    # shellcheck disable=SC2009
    ps -eo pid=,comm=,args= 2>/dev/null | grep -i "${project_name}\.uproject" || true
  fi
}

# Fails when an editor has this project open (Live Coding blocks the build, and a second
# editor contends for the project's files) or when a build of it is already running (the
# new build would wait silently on Unreal Build Tool's lock, -WaitMutex).
guard_no_conflicts() {
  log "checking for an editor or a build of ${project_name} already running"
  local processes editors builds
  processes="$(list_project_processes)"
  # Second field: the executable name. Editors are UnrealEditor*; builds are the .NET host
  # running UnrealBuildTool.
  editors="$(printf '%s\n' "$processes" | awk 'tolower($2) ~ /^unrealeditor/' || true)"
  builds="$(printf '%s\n' "$processes" | awk 'tolower($2) ~ /^dotnet/' | grep -i 'UnrealBuildTool' || true)"
  if [ -n "$editors" ]; then
    fail "an editor has ${project_name}.uproject open (PID $(printf '%s\n' "$editors" | awk '{print $1}' | paste -sd ' ' -)). Close it (Live Coding blocks the build), or push with --no-verify knowingly."
  fi
  if [ -n "$builds" ]; then
    local pids
    pids="$(printf '%s\n' "$builds" | awk '{print $1}' | paste -sd ' ' -)"
    fail "a build of ${project_name} is already running (Unreal Build Tool, PID $pids), for example one left by an interrupted run. Wait for it, or end it (Task Manager, or taskkill /PID <pid> /T /F) and run again."
  fi
}

# On interrupt, ends the build and test processes for the project (Unreal Build Tool and the
# command-line editor, with their child processes), so an interrupted run leaves nothing
# holding the build lock. The guard has already ensured none were running when the run
# started. Editors with a window are left alone.
engine_steps_started=0
on_interrupt() {
  trap - INT TERM
  if [ "$engine_steps_started" -eq 1 ]; then
    log "interrupted: ending this run's build and test processes"
    local pid
    while read -r pid _; do
      [ -n "$pid" ] || continue
      if [ "$platform" = Win64 ]; then
        MSYS_NO_PATHCONV=1 taskkill.exe /PID "$pid" /T /F >/dev/null 2>&1 || true
      else
        kill "$pid" 2>/dev/null || true
      fi
    done < <(list_project_processes | awk 'tolower($2) ~ /^(dotnet|unrealeditor-cmd)/' | grep -iE 'UnrealBuildTool|UnrealEditor-Cmd' || true)
  fi
  exit 130
}
trap on_interrupt INT TERM

# Fails when engine-relevant paths differ from HEAD, so the gate tests what is pushed.
guard_tree_clean() {
  local changes
  changes="$(git status --porcelain --untracked-files=all -- "${engine_paths[@]}")"
  if [ -n "$changes" ]; then
    printf '%s\n' "$changes" >&2
    fail "uncommitted or untracked changes in engine-relevant paths (listed above). The gate builds the working tree, so it would not test what is pushed. Commit, stash, or discard them, or push with --no-verify knowingly."
  fi
}

# ---------------------------------------------------------------------------- steps

step_build() {
  resolve_engine
  guard_no_conflicts
  ensure_run_dir
  engine_steps_started=1
  log "build: $editor_target $platform Development (engine: $engine_root, from $engine_source)"
  log "build: log $run_dir/build.log"
  local start=$SECONDS status=0
  # Output is shown live and saved. The input is detached so nothing in the build can wait
  # on the terminal; pipefail gives the build's exit status rather than tee's.
  MSYS_NO_PATHCONV=1 "$build_script" "$editor_target" "$platform" Development \
    "-Project=$(native_path "$project")" -WaitMutex -NoHotReloadFromIDE "$@" \
    </dev/null 2>&1 | tee "$run_dir/build.log" || status=$?
  if [ "$status" -ne 0 ]; then
    fail "build (exit $status, $((SECONDS - start)) s). Full log: $run_dir/build.log"
  fi
  log "build: OK ($((SECONDS - start)) s)"
}

# Reads a numeric field from the automation report (index.json).
report_field() {
  sed -n "s/.*\"$1\"[[:space:]]*:[[:space:]]*\([0-9][0-9]*\).*/\1/p" "$2" | head -n 1
}

# Prints each failed test with its first few errors, taken from the test's event block in the
# editor log (BeginEvents ... EndEvents), so every failing test shows on the console rather than
# only the first. Falls back to the first error lines when the log has no failed-test lines.
print_failures() {
  local test_log="$1" per_test=5 paths path escaped errors count
  paths="$(grep -oE 'Result=\{Fail(ed)?\} Name=\{[^}]*\} Path=\{[^}]*\}' "$test_log" 2>/dev/null |
    sed -E 's/.*Path=\{([^}]*)\}/\1/' | sort -u)" || true
  if [ -z "$paths" ]; then
    grep -E 'Error: |Fatal error' "$test_log" 2>/dev/null | head -n 20 >&2 || true
    return 0
  fi
  while IFS= read -r path; do
    escaped="${path//./\\.}"
    errors="$(sed -n "/BeginEvents: ${escaped}[[:space:]]*\$/,/EndEvents: ${escaped}[[:space:]]*\$/p" "$test_log" |
      grep 'LogAutomationController: Error: ' |
      sed -E 's/^.*LogAutomationController: Error: //; s/ \[[A-Za-z]:[^]]*\][[:space:]]*$//')" || true
    count="$(printf '%s\n' "$errors" | grep -c . || true)"
    printf '[engine-gate] FAILED test %s (%s errors)\n' "$path" "$count" >&2
    printf '%s\n' "$errors" | head -n "$per_test" | sed 's/^/    /' >&2 || true
    if [ "$count" -gt "$per_test" ]; then
      printf '    ... %d more in the log\n' $((count - per_test)) >&2
    fi
  done <<<"$paths"
}

step_test() {
  local filter="${1:-InfraredSensor}"
  shift || true
  resolve_engine
  ensure_run_dir
  engine_steps_started=1
  local report_dir="$run_dir/report"
  mkdir -p "$report_dir"
  log "test: Automation RunTests $filter (editor start-up takes a while; each test's result is shown)"
  log "test: log $run_dir/test.log"
  local start=$SECONDS status=0
  # The full editor output goes to the log; the console shows test results and errors only.
  MSYS_NO_PATHCONV=1 "$editor_cmd" "$(native_path "$project")" \
    "-ExecCmds=Automation RunTests $filter;Quit" \
    "-TestExit=Automation Test Queue Empty" \
    "-ReportExportPath=$(native_path "$report_dir")" \
    "-ABSLOG=$(native_path "$run_dir/test.log")" \
    -Unattended -NoP4 -NoSplash -NoSound -RenderOffscreen "$@" \
    </dev/null 2>&1 | tee "$run_dir/test.stdout.log" |
    grep --line-buffered -E 'Test Completed\. Result=|Error: |Fatal error' || status=${PIPESTATUS[0]}

  local report="$report_dir/index.json"
  [ -f "$report" ] || fail "test: no automation report (editor exit $status). Logs: $run_dir/test.log"
  local succeeded warned failed not_run
  succeeded="$(report_field succeeded "$report")"
  warned="$(report_field succeededWithWarnings "$report")"
  failed="$(report_field failed "$report")"
  not_run="$(report_field notRun "$report")"
  local passed=$(( ${succeeded:-0} + ${warned:-0} ))
  log "test: $passed passed (${warned:-0} with warnings), ${failed:-0} failed, ${not_run:-0} not run ($((SECONDS - start)) s)"
  if [ "${failed:-0}" -ne 0 ] || [ "${not_run:-0}" -ne 0 ] || [ "$passed" -eq 0 ]; then
    print_failures "$run_dir/test.log"
    fail "test (report: $report)."
  fi
  if [ "$status" -ne 0 ]; then
    log "test: note: the editor exited with $status although every test passed; see $run_dir/test.log"
  fi
}

step_all() {
  guard_tree_clean
  step_build
  step_test InfraredSensor
  log "all: OK. Logs: $run_dir"
}

# Pre-push: decide from the pushed ranges whether the engine steps are needed.
step_pre_push() {
  local zero head needs=0 local_ref local_sha _remote_ref remote_sha base
  zero="0000000000000000000000000000000000000000"
  head="$(git rev-parse HEAD)"
  while read -r local_ref local_sha _remote_ref remote_sha; do
    [ -n "${local_sha:-}" ] || continue
    [ "$local_sha" = "$zero" ] && continue # branch deletion
    if [ "$remote_sha" = "$zero" ] || ! git cat-file -e "$remote_sha^{commit}" 2>/dev/null; then
      # New branch (or unknown remote state): compare with the default branch.
      base="$(git merge-base "$local_sha" "$(git symbolic-ref -q refs/remotes/origin/HEAD || echo refs/remotes/origin/main)" 2>/dev/null || true)"
    else
      base="$remote_sha"
    fi
    if [ -z "$base" ] || [ -n "$(git diff --name-only "$base" "$local_sha" -- "${engine_paths[@]}")" ]; then
      needs=1
      if [ "$local_sha" != "$head" ]; then
        fail "pushing $local_ref ($local_sha), but $head is checked out. The gate builds the working tree; push from the branch you are on, or push with --no-verify knowingly."
      fi
    fi
  done
  if [ "$needs" -eq 0 ]; then
    log "skipped: the pushed commits change no engine-relevant files."
    return 0
  fi
  step_all
}

# ---------------------------------------------------------------------------- main

command="${1:-}"
shift || true
case "$command" in
  engine)
    resolve_engine
    log "engine: $engine_root (from $engine_source)"
    log "build script: $build_script"
    log "editor: $editor_cmd"
    ;;
  build)
    [ "${1:-}" = "--" ] && shift
    step_build "$@"
    ;;
  test)
    filter="InfraredSensor"
    if [ "$#" -gt 0 ] && [ "$1" != "--" ]; then filter="$1"; shift; fi
    [ "${1:-}" = "--" ] && shift
    step_test "$filter" "$@"
    ;;
  all) step_all ;;
  pre-push) step_pre_push ;;
  *)
    sed -n '3,/^set -euo pipefail/p' "${BASH_SOURCE[0]}" | grep '^#' | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
