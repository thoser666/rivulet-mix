#!/usr/bin/env bash
#
# Table test for version-from-tag.sh, run by the "Locale keys and docs" job in
# linux-tests.yml. Two tables: names a release has to accept, with the version,
# the CHANGELOG section and the pre-release flag they produce, and names it has
# to reject.
#
# Both rules came from a bug that only a live dry run found (a suffix with two
# hyphens was refused, then the changelog section was looked up as "1.1.0-beta"),
# so the table is the check and the dry run stays the backstop.
set -uo pipefail

script="$(dirname -- "$0")/version-from-tag.sh"
pass=0
fail=0

reject() {  # tag, reason
  printf 'FAIL %s: %s\n' "$1" "$2"
  fail=$((fail + 1))
}

accept() {  # tag, expected version, expected base, expected pre-release
  local tag=$1 version=$2 base=$3 pre=$4 out want
  if ! out=$(bash "$script" "$tag" 2>&1); then
    reject "$tag" "rejected a valid tag: $out"
    return
  fi
  want=$(printf 'tag=%s\nversion=%s\nbase=%s\npre_release=%s' "$tag" "$version" "$base" "$pre")
  if [ "$out" = "$want" ]; then
    pass=$((pass + 1))
  else
    reject "$tag" "expected [${want//$'\n'/ }] got [${out//$'\n'/ }]"
  fi
}

refuse() {  # tag
  local out
  if out=$(bash "$script" "$1" 2>&1); then
    reject "$1" "accepted an invalid tag: ${out//$'\n'/ }"
  else
    pass=$((pass + 1))
  fi
}

# tag | version | CHANGELOG section | pre-release
while IFS='|' read -r tag version base pre; do
  [ -n "${tag:-}" ] || continue
  accept "$tag" "$version" "$base" "$pre"
done <<'VALID'
v1.0.0|1.0.0|1.0.0|false
v1.1.0|1.1.0|1.1.0|false
v10.20.30|10.20.30|10.20.30|false
v1.1.0-rc1|1.1.0-rc1|1.1.0|true
v1.1.0-rc1.2|1.1.0-rc1.2|1.1.0|true
v1.1.0-beta.2|1.1.0-beta.2|1.1.0|true
v1.1.0-beta-1|1.1.0-beta-1|1.1.0|true
v1.2.0-beta-1|1.2.0-beta-1|1.2.0|true
v1.1.0-attest-test|1.1.0-attest-test|1.1.0|true
v1.1.0-x-y.z.9|1.1.0-x-y.z.9|1.1.0|true
VALID

while IFS= read -r tag; do
  [ -n "${tag:-}" ] || continue
  refuse "$tag"
done <<'INVALID'
v1
v1.1
v1.1.0.1
1.1.0
V1.1.0
v1.1.0-
v1.1.0--rc
v1.1.0-rc-
v1.1.0-rc..1
v1.1.0-.rc
v1.1.0+meta
v1.1.0 rc1
v1.1.0-rc_1
v1.1.0-ü
vv1.1.0
v
INVALID

# An empty tag is a wrong call, not a tag: exit 2, and no output either way.
if out=$(bash "$script" 2>&1); then
  reject "(no argument)" "accepted a call without a tag: $out"
else
  pass=$((pass + 1))
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
