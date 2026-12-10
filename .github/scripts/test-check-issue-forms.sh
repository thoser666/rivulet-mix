#!/usr/bin/env bash
#
# Table test for check-issue-forms.pl, run by the "Locale keys and docs" job.
# Each case writes a small .github/ISSUE_TEMPLATE tree and runs the check on it.
set -uo pipefail

script="$(cd -- "$(dirname -- "$0")" && pwd)/check-issue-forms.pl"
pass=0
fail=0

fail_case() { # name, reason
  printf 'FAIL %s: %s\n' "$1" "$2"
  fail=$((fail + 1))
}

# A tree with one valid bug form.
fixture() {
  local dir
  dir=$(mktemp -d)
  mkdir -p "$dir/.github/ISSUE_TEMPLATE"
  cat > "$dir/.github/ISSUE_TEMPLATE/bug_report.yml" <<'EOF'
name: Bug or crash
description: Something broke.
body:
  - type: markdown
    attributes:
      value: |
        See SECURITY.md for a security problem.
  - type: input
    id: version
    attributes:
      label: Version
    validations:
      required: true
  - type: checkboxes
    id: before
    attributes:
      label: Before submitting
      options:
        - label: I read the README.
          required: true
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

# 1. A valid form passes.
d=$(fixture)
expect_ok 'valid form' "$d"
rm -rf "$d"

# 2. No name: GitHub does not offer the form.
d=$(fixture)
sed -i '/^name:/d' "$d/.github/ISSUE_TEMPLATE/bug_report.yml"
expect_error 'missing name' "$d" 'has no "name:"'
rm -rf "$d"

# 3. A field without a label.
d=$(fixture)
sed -i '/^      label: Version$/d' "$d/.github/ISSUE_TEMPLATE/bug_report.yml"
expect_error 'field without label' "$d" "a 'input' field has no label"
rm -rf "$d"

# 4. The same id twice.
d=$(fixture)
sed -i 's/^    id: before$/    id: version/' "$d/.github/ISSUE_TEMPLATE/bug_report.yml"
expect_error 'duplicate id' "$d" "id 'version' is used twice"
rm -rf "$d"

# 5. The security pointer is gone from the bug form.
d=$(fixture)
sed -i 's/See SECURITY.md for a security problem./Nothing to see./' "$d/.github/ISSUE_TEMPLATE/bug_report.yml"
expect_error 'security pointer removed' "$d" 'no longer points at SECURITY.md'
rm -rf "$d"

# 6. A form without fields.
d=$(fixture)
printf 'name: Empty\ndescription: nothing\nbody:\n' > "$d/.github/ISSUE_TEMPLATE/empty.yml"
expect_error 'form without fields' "$d" 'has no "- type:" field'
rm -rf "$d"

# 7. No forms at all is an error, not a pass.
d=$(mktemp -d)
mkdir -p "$d/.github/ISSUE_TEMPLATE"
expect_error 'no forms' "$d" 'no issue form'
rm -rf "$d"

# 8. The real repository, when this runs from one.
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
if [ -d "$root/.github/ISSUE_TEMPLATE" ]; then
  if out=$(run_check "$root"); then
    pass=$((pass + 1))
    printf '  %s\n' "$out"
  else
    fail_case 'this repository' "$out"
  fi
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
