#!/usr/bin/env bash
#
# Git LFS integrity check. Engine-free and does not require the git-lfs binary: it reads
# blobs through plain git plumbing, so it works with GIT_LFS_SKIP_SMUDGE=1 and an
# lfs-free checkout. Shared by CI, the pre-commit hook (staged) and the pre-push hook.
#
# Checks:
#   1. Required LFS patterns are present in .gitattributes.
#   2. Every *.uasset / *.umap is stored as a Git LFS pointer, not a raw binary.
#   3. No tracked blob over the size threshold is committed outside LFS.
#
# Usage:
#   check_lfs_integrity.sh            Check the committed tree (HEAD). Used by CI / pre-push.
#   check_lfs_integrity.sh --staged   Check the staged index. Used by pre-commit.
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

mode="${1:-}"
if [ "$mode" = "--staged" ]; then
  ref=""                                   # index: git show :path
  list_all() { git diff --cached --name-only --diff-filter=ACMR; }
else
  ref="HEAD"                               # committed tree: git show HEAD:path
  list_all() { git ls-files; }
fi

# Oversized raw-blob threshold (bytes). Assets above this belong in LFS.
threshold=$((5 * 1024 * 1024))
pointer_header="version https://git-lfs.github.com/spec/v1"

fail=0
err() { echo "ERROR: $*" >&2; fail=1; }

blob_first_line() { git show "${ref}:$1" 2>/dev/null | head -n1 || true; }
blob_size() { git cat-file -s "${ref}:$1" 2>/dev/null || echo 0; }

# --- 1. Required .gitattributes patterns ---
# Match the glob followed by any run of whitespace then filter=lfs, so aligned
# columns (e.g. "*.umap   filter=lfs") are accepted.
required_globs=("*.uasset" "*.umap")
if [ ! -f .gitattributes ]; then
  err ".gitattributes is missing."
else
  for glob in "${required_globs[@]}"; do
    esc="$(printf '%s' "$glob" | sed 's/[.[\*^$]/\\&/g')"
    if ! grep -qE "^${esc}[[:space:]]+filter=lfs" .gitattributes; then
      err ".gitattributes missing required LFS pattern: '${glob} ... filter=lfs'"
    fi
  done
fi

# --- 2. Each tracked uasset/umap is a valid LFS pointer ---
asset_count=0
while IFS= read -r f; do
  [ -z "$f" ] && continue
  asset_count=$((asset_count + 1))
  if [ "$(blob_first_line "$f")" != "$pointer_header" ]; then
    err "not stored as a Git LFS pointer (raw binary committed?): $f"
  fi
done < <(list_all | grep -E '\.(uasset|umap)$' || true)

# --- 3. No oversized raw (non-LFS) blob anywhere in the set ---
while IFS= read -r f; do
  [ -z "$f" ] && continue
  size="$(blob_size "$f")"
  if [ "$size" -gt "$threshold" ] && [ "$(blob_first_line "$f")" != "$pointer_header" ]; then
    err "oversized non-LFS blob ($size bytes > $threshold): $f"
  fi
done < <(list_all)

if [ "$fail" -ne 0 ]; then
  echo "" >&2
  echo "LFS integrity check FAILED. See docs/standards.md (section: Binary assets and Git LFS)." >&2
  exit 1
fi

echo "LFS integrity check passed ($asset_count LFS-tracked asset(s))."
