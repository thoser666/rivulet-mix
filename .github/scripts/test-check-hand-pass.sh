#!/usr/bin/env bash
#
# Table test for check-hand-pass.sh, run by the "Locale keys and docs" job.
# Each case builds a throwaway repository, because the check is about git
# history: which commit the record names and what changed after it.
set -uo pipefail

script="$(cd -- "$(dirname -- "$0")" && pwd)/check-hand-pass.sh"
pass=0
fail=0

fail_case() { # name, reason
  printf 'FAIL %s: %s\n' "$1" "$2"
  fail=$((fail + 1))
}

# A repository with one source commit, ready for a record.
new_repo() {
  local dir
  dir=$(mktemp -d)
  git -C "$dir" init -q
  git -C "$dir" config user.email test@example.com
  git -C "$dir" config user.name test
  mkdir -p "$dir/src" "$dir/docs/hand-pass"
  printf 'a\n' > "$dir/src/a.c"
  printf '# changelog\n' > "$dir/README.md"
  git -C "$dir" add -A
  git -C "$dir" commit -qm 'source'
  printf '%s\n' "$dir"
}

write_record() { # repo, version, commit
  printf '# %s - Windows hand pass\n\n- Commit tested: %s\n' "$2" "$3" > "$1/docs/hand-pass/$2.md"
}

commit_all() { # repo, message
  git -C "$1" add -A
  git -C "$1" commit -qm "$2"
}

expect_ok() { # name, repo, version
  local out
  if out=$(bash "$script" "$3" --repo "$2" 2>&1); then
    pass=$((pass + 1))
  else
    fail_case "$1" "rejected a valid record: $out"
  fi
}

expect_error() { # name, repo, version, expected text
  local out
  if out=$(bash "$script" "$3" --repo "$2" 2>&1); then
    fail_case "$1" "accepted what it had to reject"
  elif [ -n "${4:-}" ] && ! printf '%s' "$out" | grep -qF "$4"; then
    fail_case "$1" "wrong message, expected '$4': $out"
  else
    pass=$((pass + 1))
  fi
}

# 1. A record for the current commit passes.
r=$(new_repo)
write_record "$r" 1.1.1 "$(git -C "$r" rev-parse HEAD)"
commit_all "$r" 'record'
expect_ok 'valid record' "$r" 1.1.1
rm -rf "$r"

# 2. A docs-only commit after the pass keeps the record valid.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
printf 'more\n' >> "$r/README.md"
commit_all "$r" 'docs after the pass'
expect_ok 'docs-only commit after the pass' "$r" 1.1.1
rm -rf "$r"

# 3. No record for that version.
r=$(new_repo)
write_record "$r" 1.1.0 "$(git -C "$r" rev-parse HEAD)"
commit_all "$r" 'record for the wrong version'
expect_error 'missing record' "$r" 1.1.1 'No Windows hand pass recorded for 1.1.1'
rm -rf "$r"

# 4. A source change after the pass invalidates it.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
printf 'b\n' >> "$r/src/a.c"
commit_all "$r" 'code after the pass'
expect_error 'source changed after the pass' "$r" 1.1.1 'src/a.c'
rm -rf "$r"

# 5. A change to data/ counts as well - it is in the package.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
mkdir -p "$r/data/locale"
printf 'k=v\n' > "$r/data/locale/en-US.ini"
commit_all "$r" 'locale after the pass'
expect_error 'locale changed after the pass' "$r" 1.1.1 'data/locale/en-US.ini'
rm -rf "$r"

# 6. A record without the commit line is useless.
r=$(new_repo)
printf '# 1.1.1\n\nall good\n' > "$r/docs/hand-pass/1.1.1.md"
commit_all "$r" 'record without a commit'
expect_error 'record without commit line' "$r" 1.1.1 'has no'
rm -rf "$r"

# 7. A commit that is not in the repository.
r=$(new_repo)
write_record "$r" 1.1.1 deadbeefdeadbeefdeadbeefdeadbeefdeadbeef
commit_all "$r" 'record with a bogus commit'
expect_error 'unknown commit' "$r" 1.1.1 'is not in this repository'
rm -rf "$r"

# 8. Nothing at all.
r=$(new_repo)
expect_error 'empty repository' "$r" 1.1.1 'is missing at the tagged commit'
rm -rf "$r"

# 9. The installer script is part of the package: a change after the pass counts.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
mkdir -p "$r/installer"
printf 'x\n' > "$r/installer/RivuletMixInstaller.iss"
commit_all "$r" 'installer after the pass'
expect_error 'installer changed after the pass' "$r" 1.1.1 'installer/RivuletMixInstaller.iss'
rm -rf "$r"

# 10. So is anything under cmake/, which the build includes. The file behind it
# does not matter to the check - only the path - and a plain .txt keeps this
# test independent of what a machine's filters do with a .cmake extension.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
mkdir -p "$r/cmake"
printf 'module\n' > "$r/cmake/module.txt"
commit_all "$r" 'cmake file after the pass'
expect_error 'cmake file changed after the pass' "$r" 1.1.1 'cmake/module.txt'
rm -rf "$r"

# 11. A shallow clone has no history, so the tested commit cannot be resolved.
# The message has to name that cause, not blame the record: this is how the
# release job used to check out (fetch-depth: 1) before the gate needed history.
r=$(new_repo)
tested=$(git -C "$r" rev-parse HEAD)
write_record "$r" 1.1.1 "$tested"
commit_all "$r" 'record'
shallow=$(mktemp -d)/clone
url="file://$r"
if command -v cygpath >/dev/null 2>&1; then
  url="file://$(cygpath -m "$r")"
fi
if git clone -q --depth 1 "$url" "$shallow" 2>/dev/null; then
  expect_error 'shallow clone' "$shallow" 1.1.1 'no history'
  rm -rf "$shallow"
else
  printf 'SKIP shallow clone: git could not clone a local path here\n'
fi
rm -rf "$r"

# 12. No argument is a wrong call, not a missing record.
if bash "$script" >/dev/null 2>&1; then
  fail_case 'no version' 'accepted a call without a version'
else
  pass=$((pass + 1))
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
