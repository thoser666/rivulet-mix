#!/usr/bin/env bash
#
# Requires the recorded Windows hand pass for a release version.
#
# CI compiles the DLL but never loads it in OBS, so the one step that says the
# package works is a person with OBS, a headset and a log. That cannot be
# checked, only required: this fails the tag when the record is missing, so a
# forgotten pass is a red run instead of a habit.
#
#   bash .github/scripts/check-hand-pass.sh 1.1.1
#   bash .github/scripts/check-hand-pass.sh 1.1.1 --repo /path/to/checkout
#
# Two things have to hold at the tagged commit:
#   1. docs/hand-pass/<version>.md exists (the record, committed before the tag);
#   2. nothing that ends up in the binaries changed since the commit named in
#      that file - "src/", "CMakeLists.txt" or "data/".
# A docs-only commit after the pass stays valid; a code change invalidates it,
# because the tested DLL is then not the shipped one.
#
# Exit 1 with an ::error:: line that says what to do. Test: test-check-hand-pass.sh
set -euo pipefail

version=${1-}
shift || true
repo=.
if [ "${1:-}" = "--repo" ]; then
  repo=${2-}
  shift 2 || true
fi

if [ -z "$version" ]; then
  echo "usage: check-hand-pass.sh <version> [--repo <dir>]" >&2
  exit 2
fi
if ! git -C "$repo" rev-parse --git-dir >/dev/null 2>&1; then
  echo "not a git repository: $repo" >&2
  exit 2
fi

file="docs/hand-pass/$version.md"

if ! git -C "$repo" cat-file -e "HEAD:$file" 2>/dev/null; then
  echo "::error::No Windows hand pass recorded for $version: $file is missing at the tagged commit. Do the pass in docs/WINDOWS-HAND-PASS.md, commit the record, then tag."
  exit 1
fi

tested=$(git -C "$repo" show "HEAD:$file" |
  sed -n 's/^- Commit tested: *\([0-9a-fA-F]\{7,40\}\).*/\1/p' | head -1)

if [ -z "$tested" ]; then
  echo "::error::$file has no '- Commit tested: <sha>' line. Name the commit the package was tested from, so a later change to src/ invalidates the record."
  exit 1
fi

if ! git -C "$repo" cat-file -e "$tested^{commit}" 2>/dev/null; then
  echo "::error::$file names commit '$tested', which is not in this repository."
  exit 1
fi

if ! git -C "$repo" merge-base --is-ancestor "$tested" HEAD; then
  echo "::error::$file names commit '$tested', which is not an ancestor of the tagged commit. The pass has to happen on this history, not on a branch that was thrown away."
  exit 1
fi

changed=$(git -C "$repo" diff --name-only "$tested"..HEAD -- src CMakeLists.txt data)
if [ -n "$changed" ]; then
  echo "::error::The Windows hand pass in $file was done at $tested, but these changed since and are in the binaries:"
  printf '  %s\n' $changed
  echo "::error::Do the hand pass again on a package from this commit, or revert the change, before tagging $version."
  exit 1
fi

echo "Hand pass recorded for $version: tested at $tested, no source change since."
