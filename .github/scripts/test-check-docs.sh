#!/usr/bin/env bash
#
# Table test for check-docs.pl, run by the "Locale keys and docs" job.
#
# The OBS-version rules are tested with one case; the two newer rules - the
# architecture map and the installer checklist - get one case each, because they
# are the ones that can rot silently: a new module, a renamed file, an installer
# that stops removing the legacy copy.
set -uo pipefail

script="$(cd -- "$(dirname -- "$0")" && pwd)/check-docs.pl"
pass=0
fail=0

fail_case() { # name, reason
  printf 'FAIL %s: %s\n' "$1" "$2"
  fail=$((fail + 1))
}

# A tree that passes every rule.
fixture() {
  local dir
  dir=$(mktemp -d)
  mkdir -p "$dir/.github" "$dir/src" "$dir/docs" "$dir/installer"

  printf 'Requires OBS Studio 33 or newer.\n' > "$dir/README.md"
  printf 'OBS 33 oder neuer.\n' > "$dir/INSTALL.md"
  printf 'Built for OBS 33.\n' > "$dir/.github/release-notes-template.md"

  printf 'int x;\n' > "$dir/src/master-mix-dsp.c"
  printf 'int y;\n' > "$dir/src/master-mix-ts.h"

  cat > "$dir/docs/ARCHITECTURE.md" <<'EOF'
# Architecture

| File | Job |
| --- | --- |
| `src/master-mix-dsp.c` | the DSP core |
| `src/master-mix-ts.h` | the timestamp arithmetic |
EOF

  cat > "$dir/docs/INSTALLER-CHECK.md" <<'EOF'
# Installer check

Put a dummy DLL into `<OBS>\obs-plugins\64bit\` and install.
EOF

  cat > "$dir/installer/RivuletMixInstaller.iss" <<'EOF'
procedure RemoveLegacyCopies();
begin
  DeleteFile(ObsDir + '\obs-plugins\64bit\master-audio-mix.dll');
end;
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
    fail_case "$1" "rejected a valid tree: $out"
  fi
}

expect_error() { # name, dir, expected text
  local out
  if out=$(run_check "$2"); then
    fail_case "$1" "accepted an invalid tree"
  elif ! printf '%s' "$out" | grep -qF "$3"; then
    fail_case "$1" "wrong message, expected '$3': $out"
  else
    pass=$((pass + 1))
  fi
}

# 1. A consistent tree passes.
d=$(fixture)
expect_ok 'consistent tree' "$d"
rm -rf "$d"

# 2. A module without a row in the map.
d=$(fixture)
printf 'int z;\n' > "$d/src/master-mix-trim.c"
expect_error 'module missing from the map' "$d" 'does not name master-mix-trim.c'
rm -rf "$d"

# 3. A header-only module counts as a unit of its own.
d=$(fixture)
printf 'int w;\n' > "$d/src/master-mix-timer.h"
expect_error 'header-only module missing' "$d" 'does not name master-mix-timer.h'
rm -rf "$d"

# 4. A header that belongs to a .c is covered by that row, not by its own.
d=$(fixture)
printf 'int v;\n' > "$d/src/master-mix-dsp.h"
expect_ok 'header next to its .c' "$d"
rm -rf "$d"

# 5. The installer stopped removing the legacy copy the checklist claims.
d=$(fixture)
sed -i 's|obs-plugins.64bit.master-audio-mix.dll|plugins\\\\master-audio-mix|' \
  "$d/installer/RivuletMixInstaller.iss"
expect_error 'legacy removal gone' "$d" 'no longer removes'
rm -rf "$d"

# 6. The checklist stopped naming it, so nobody tests it.
d=$(fixture)
printf '# Installer check\n\nInstall and uninstall.\n' > "$d/docs/INSTALLER-CHECK.md"
expect_error 'checklist lost the legacy step' "$d" 'does not mention'
rm -rf "$d"

# 7. The map is gone.
d=$(fixture)
rm "$d/docs/ARCHITECTURE.md"
expect_error 'map missing' "$d" 'the audio path has no map'
rm -rf "$d"

# 8. The OBS-version rule still works.
d=$(fixture)
printf 'Requires OBS 28 or newer.\n' > "$d/README.md"
expect_error 'OBS version below the floor' "$d" 'below the oldest OBS'
rm -rf "$d"

# 9. The real repository, when this runs from one.
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
if [ -f "$root/README.md" ]; then
  if out=$(run_check "$root"); then
    pass=$((pass + 1))
    printf '  %s\n' "$out"
  else
    fail_case 'this repository' "$out"
  fi
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
