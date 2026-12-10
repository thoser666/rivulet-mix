#!/usr/bin/env bash
#
# Table test for check-obs-versions.pl, run by the "Locale keys and docs" job.
# Each case builds a small tree with the three files that name the versions.
set -uo pipefail

script="$(cd -- "$(dirname -- "$0")" && pwd)/check-obs-versions.pl"
pass=0
fail=0

fail_case() { # name, reason
  printf 'FAIL %s: %s\n' "$1" "$2"
  fail=$((fail + 1))
}

# A tree whose four sources all name the given versions.
fixture() { # obs, deps
  local dir
  dir=$(mktemp -d)
  mkdir -p "$dir/.github/workflows" "$dir/.github/scripts"

  cat > "$dir/.github/workflows/msvc-build.yml" <<EOF
env:
  OBS_STUDIO_VERSION: '$1'
  OBS_DEPS_VERSION: '$2'
jobs: {}
EOF

  cat > "$dir/.github/workflows/release.yml" <<EOF
env:
  OBS_STUDIO_VERSION: '$1'
  OBS_DEPS_VERSION: '$2'
jobs: {}
EOF

  cat > "$dir/.github/scripts/build-windows-msvc.ps1" <<EOF
param(
    [string] \$ObsStudioVersion = '$1',
    [string] \$ObsDepsVersion = '$2',
)
\$PinnedObsStudioVersion = '$1'
\$PinnedObsDepsVersion = '$2'
EOF

  printf '%s\n' "$dir"
}

run_check() { # dir
  perl "$script" --root "$1" 2>&1
}

expect_ok() { # name, dir
  local out
  if out=$(run_check "$2"); then
    pass=$((pass + 1))
  else
    fail_case "$1" "rejected a consistent tree: $out"
  fi
}

expect_error() { # name, dir, expected text
  local out
  if out=$(run_check "$2"); then
    fail_case "$1" "accepted an inconsistent tree"
  elif ! printf '%s' "$out" | grep -qF "$3"; then
    fail_case "$1" "wrong message, expected '$3': $out"
  else
    pass=$((pass + 1))
  fi
}

# 1. Everything agrees.
d=$(fixture 33.0.3 2026-10-23)
expect_ok 'consistent tree' "$d"
rm -rf "$d"

# 2. One workflow was bumped, the script was not.
d=$(fixture 33.0.3 2026-10-23)
sed -i "s/OBS_STUDIO_VERSION: '33.0.3'/OBS_STUDIO_VERSION: '33.1.0'/" "$d/.github/workflows/release.yml"
expect_error 'half bump (workflow vs script)' "$d" 'the OBS Studio version differs'
rm -rf "$d"

# 3. The two workflows disagree - the release would build another SDK than CI.
d=$(fixture 33.0.3 2026-10-23)
sed -i "s/OBS_DEPS_VERSION: '2026-10-23'/OBS_DEPS_VERSION: '2026-12-01'/" "$d/.github/workflows/msvc-build.yml"
expect_error 'half bump (workflow vs workflow)' "$d" 'the obs-deps version differs'
rm -rf "$d"

# 4. Only the parameter defaults were left behind.
d=$(fixture 33.0.3 2026-10-23)
sed -i "s/\[string\] \$ObsDepsVersion = '2026-10-23'/\[string\] \$ObsDepsVersion = '2026-08-26'/" \
  "$d/.github/scripts/build-windows-msvc.ps1"
expect_error 'stale parameter default' "$d" 'param defaults'
rm -rf "$d"

# 5. A file stopped naming the version: the check has to say so, not pass.
d=$(fixture 33.0.3 2026-10-23)
sed -i "/OBS_STUDIO_VERSION/d" "$d/.github/workflows/msvc-build.yml"
expect_error 'value removed' "$d" 'no longer names the obs version'
rm -rf "$d"

# 6. A source file is missing.
d=$(fixture 33.0.3 2026-10-23)
rm "$d/.github/scripts/build-windows-msvc.ps1"
expect_error 'file missing' "$d" 'is missing or unreadable'
rm -rf "$d"

# 7. The real repository, if this runs from one, has to be consistent.
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
if [ -f "$root/.github/workflows/msvc-build.yml" ]; then
  if out=$(run_check "$root"); then
    pass=$((pass + 1))
    printf '  %s\n' "$out"
  else
    fail_case 'this repository' "$out"
  fi
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
