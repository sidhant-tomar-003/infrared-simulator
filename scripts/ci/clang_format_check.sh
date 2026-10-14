#!/usr/bin/env bash
#
# clang-format verification. Engine-free; shared by CI, the pre-commit hook (staged
# files) and the pre-push hook (all tracked files).
#
# Usage:
#   clang_format_check.sh --all        Check every tracked C/C++ file.
#   clang_format_check.sh --staged     Check staged (added/copied/modified/renamed) C/C++ files.
#   clang_format_check.sh <file>...    Check an explicit list of files.
#
# The clang-format binary is taken from $CLANG_FORMAT (default: clang-format on PATH).
# The pinned version used by CI is recorded in docs/standards.md.
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

CLANG_FORMAT="${CLANG_FORMAT:-clang-format}"
if ! command -v "$CLANG_FORMAT" >/dev/null 2>&1; then
  echo "ERROR: clang-format not found (looked for '$CLANG_FORMAT')." >&2
  echo "       Install it or set CLANG_FORMAT; see docs/standards.md for the pinned version." >&2
  exit 127
fi

patterns=('*.h' '*.hpp' '*.inl' '*.c' '*.cc' '*.cpp')

mode="${1:---all}"
case "$mode" in
  --all)
    mapfile -t files < <(git ls-files -- "${patterns[@]}")
    ;;
  --staged)
    mapfile -t files < <(git diff --cached --name-only --diff-filter=ACMR -- "${patterns[@]}")
    ;;
  *)
    files=("$@")
    ;;
esac

# Drop generated Unreal Header Tool output. It is not tracked, so this is defensive only.
filtered=()
for f in "${files[@]}"; do
  [ -z "$f" ] && continue
  case "$f" in
    */Intermediate/* | *.generated.h | *.gen.cpp) continue ;;
  esac
  filtered+=("$f")
done

if [ "${#filtered[@]}" -eq 0 ]; then
  echo "clang-format: no C/C++ files to check."
  exit 0
fi

fail=0
for f in "${filtered[@]}"; do
  if ! "$CLANG_FORMAT" --style=file --dry-run --Werror "$f" 2>/dev/null; then
    echo "NEEDS FORMATTING: $f" >&2
    fail=1
  fi
done

if [ "$fail" -ne 0 ]; then
  echo "" >&2
  echo "clang-format check FAILED. Fix with: $CLANG_FORMAT -i <file>" >&2
  echo "See docs/standards.md (section: C++ formatting)." >&2
  exit 1
fi

echo "clang-format check passed (${#filtered[@]} file(s))."
