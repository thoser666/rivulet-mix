#!/usr/bin/env bash
#
# Table test for check-docker-pin.pl, run by the "Locale keys and docs" job.
#
# The point of the check is that one Dockerfile is the only base: the release
# job and a local run both go through docker/run.sh. So each case breaks one
# half of that - a moving tag, a missing digest, a snapshot on another day, a
# second Dockerfile, a copied digest that was bumped in one place only, a
# workflow that builds its own container.
set -uo pipefail

script="$(cd -- "$(dirname -- "$0")" && pwd)/check-docker-pin.pl"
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
  mkdir -p "$dir/docker" "$dir/.github/workflows"

  cat > "$dir/docker/Dockerfile" <<'EOF'
FROM archlinux:base-20261206.0.635019@sha256:7ce4d7b3fadf988721f261c0905557907eaa30f6edc3ada279b0515cdfe567bc

ARG ARCH_SNAPSHOT=2026/12/06

RUN pacman -Syu --noconfirm
EOF

  cat > "$dir/docker/run.sh" <<'EOF'
#!/usr/bin/env bash
docker build -t rivulet-mix-linux -f docker/Dockerfile .
EOF

  cat > "$dir/.github/workflows/release.yml" <<'EOF'
jobs:
  linux:
    steps:
      - run: bash docker/run.sh plugin
EOF

  printf '# Readme\n\nLinux needs Docker only.\n' > "$dir/README.md"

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

# 1. A consistent tree passes, and the run names the tag and the snapshot.
d=$(fixture)
out=$(run_check "$d")
if [ $? -eq 0 ] && printf '%s' "$out" | grep -qF 'base-20261206.0.635019'; then
  pass=$((pass + 1))
else
  fail_case 'consistent tree' "expected the printed pin, got: $out"
fi
rm -rf "$d"

# 2. The moving tag instead of the dated one.
d=$(fixture)
sed -i 's|^FROM .*|FROM archlinux:latest@sha256:7ce4d7b3fadf988721f261c0905557907eaa30f6edc3ada279b0515cdfe567bc|' \
  "$d/docker/Dockerfile"
expect_error 'moving tag' "$d" 'is not a dated base tag'
rm -rf "$d"

# 3. A tag without a digest.
d=$(fixture)
sed -i 's|@sha256:[0-9a-f]*||' "$d/docker/Dockerfile"
expect_error 'tag without digest' "$d" 'has no sha256 digest'
rm -rf "$d"

# 4. The package snapshot is a day off the base image.
d=$(fixture)
sed -i 's|^ARG ARCH_SNAPSHOT=.*|ARG ARCH_SNAPSHOT=2026/12/07|' "$d/docker/Dockerfile"
expect_error 'snapshot off by a day' "$d" 'move both pins together'
rm -rf "$d"

# 5. A second Dockerfile would be a second base.
d=$(fixture)
printf 'FROM archlinux:base-20261206.0.635019@sha256:7ce4d7b3fadf988721f261c0905557907eaa30f6edc3ada279b0515cdfe567bc\n' \
  > "$d/docker/Dockerfile.ci"
expect_error 'second Dockerfile' "$d" 'a second Dockerfile'
rm -rf "$d"

# 6. A workflow pins its own copy of the digest, bumped in one place only.
d=$(fixture)
cat > "$d/.github/workflows/linux.yml" <<'EOF'
jobs:
  build:
    container: archlinux:base-20261206.0.635019@sha256:0000000000000000000000000000000000000000000000000000000000000000
EOF
expect_error 'copied digest' "$d" 'the Dockerfile pins'
rm -rf "$d"

# 7. A workflow runs its own container instead of calling docker/run.sh.
d=$(fixture)
cat > "$d/.github/workflows/linux.yml" <<'EOF'
jobs:
  build:
    steps:
      - run: docker run --rm ubuntu:24.04 true
EOF
expect_error 'second build path' "$d" 'runs a container that docker/run.sh did not build'
rm -rf "$d"

# 7b. The documented commands do not count as a second path: they name the same
# Dockerfile and the image run.sh produces.
d=$(fixture)
cat > "$d/NOTES.md" <<'EOF'
docker build -t rivulet-mix-linux -f docker/Dockerfile .
docker run --rm -v "$PWD:/src" rivulet-mix-linux all
EOF
expect_ok 'documented commands' "$d"
rm -rf "$d"

# 7c. A build that names another Dockerfile is a second base.
d=$(fixture)
printf 'docker build -t other -f docker/Dockerfile.ci .\n' > "$d/NOTES.md"
expect_error 'build from another Dockerfile' "$d" 'builds an image without -f docker/Dockerfile'

# 8. A document names a base image that is not the pinned one.
d=$(fixture)
printf 'Build with `archlinux:base-20260101.0.000001`.\n' > "$d/NOTES.md"
expect_error 'stale tag in a document' "$d" 'the Dockerfile pins'
rm -rf "$d"

# 9. The real repository, when this runs from one.
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
if [ -f "$root/docker/Dockerfile" ]; then
  if out=$(run_check "$root"); then
    pass=$((pass + 1))
    printf '  %s\n' "$out"
  else
    fail_case 'this repository' "$out"
  fi
fi

printf '%d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
