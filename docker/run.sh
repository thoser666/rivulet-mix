#!/usr/bin/env bash
#
# Host-side wrapper around docker/Dockerfile: builds the image once, then runs
# one of the Linux checks in it with this checkout bind-mounted at /src.
#
#   bash docker/run.sh            # everything below, in this order
#   bash docker/run.sh locale     # only the locale key check
#   bash docker/run.sh docs       # only the documented OBS versions
#   bash docker/run.sh plugin     # only the plugin build
#   bash docker/run.sh tests      # only ctest
#   bash docker/run.sh tsan       # only the ThreadSanitizer run
#   bash docker/run.sh asan       # only the ASan + UBSan run
#   bash docker/run.sh pulse      # only the headless PulseAudio test
#   REBUILD=1 bash docker/run.sh  # rebuild the image (after editing Dockerfile)
#   MASTER_MIX_VERSION=1.1.0 bash docker/run.sh plugin
#                                 # build the plugin as that version, the
#                                 # way release.yml does with the tag's
#
# Works from a POSIX shell and from Git Bash on Windows. The latter needs the
# two lines below: Git Bash rewrites the container path /src into a Windows
# path, so MSYS_NO_PATHCONV has to be set for docker, and cygpath -m turns the
# source directory into the C:/... form the Docker CLI expects.
set -euo pipefail

step=${1:-all}
image=${IMAGE:-rivulet-mix-linux}

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
source_dir=$repo
if command -v cygpath >/dev/null 2>&1; then
	source_dir=$(cygpath -m "$repo")
fi

# The image has two pins that have to name the same day: the base image tag
# (base-YYYYMMDD.0.NNNNNN, the day the image was built) and ARCH_SNAPSHOT (the
# Arch Linux Archive snapshot the packages come from). When they disagree the
# build mixes two days of packages and the image is not the one the last build
# produced - stop here instead of after a long pacman transaction.
dockerfile="$repo/docker/Dockerfile"
image_date=$(sed -n 's/^FROM archlinux:base-\([0-9]\{8\}\)\..*/\1/p' "$dockerfile" | head -n 1)
snapshot=$(sed -n 's/^ARG ARCH_SNAPSHOT=\([0-9]\{4\}\/[0-9]\{2\}\/[0-9]\{2\}\).*/\1/p' "$dockerfile" | head -n 1)
if [ -z "$image_date" ] || [ -z "$snapshot" ]; then
	echo "error: docker/Dockerfile must pin FROM archlinux:base-YYYYMMDD... and set ARCH_SNAPSHOT=YYYY/MM/DD" >&2
	exit 2
fi
pin_date="${image_date:0:4}/${image_date:4:2}/${image_date:6:2}"
if [ "$snapshot" != "$pin_date" ]; then
	echo "error: ARCH_SNAPSHOT ($snapshot) does not match the base image date ($pin_date) - move both pins together" >&2
	exit 2
fi

if ! docker info >/dev/null 2>&1; then
	echo "error: the Docker engine is not reachable - start Docker Desktop first" >&2
	exit 2
fi

if [ "${REBUILD:-0}" = "1" ] || ! docker image inspect "$image" >/dev/null 2>&1; then
	echo "== building image $image"
	# source_dir, not repo: the build context has to be the path form the
	# Docker CLI understands (C:/... under Git Bash), like the mount below.
	MSYS_NO_PATHCONV=1 docker build -t "$image" \
		-f "$source_dir/docker/Dockerfile" "$source_dir"
fi

# CMake caches absolute paths (the compiler, libpulse, the OBS configs), so a
# build tree configured in another image breaks the next run in confusing
# ways - typically at link time, with a path that only existed in the previous
# distribution. Remember which image produced the tree and start over when it
# changed.
image_id=$(MSYS_NO_PATHCONV=1 docker image inspect -f '{{.Id}}' "$image" 2>/dev/null || true)
stamp="$repo/build/docker/.image-id"
if [ -d "$repo/build/docker" ] && { [ ! -f "$stamp" ] || [ "$(cat "$stamp")" != "$image_id" ]; }; then
	echo "== image changed, discarding $repo/build/docker"
	rm -rf "$repo/build/docker"
fi

# Recorded before the run: a check that fails must keep its build tree (the
# next run would otherwise start over just because the last one was red).
if [ -n "$image_id" ]; then
	mkdir -p "$repo/build/docker"
	# The checks run as the image's unprivileged uid 1000, which is not the
	# caller's uid on a Linux host (a CI runner is 1001): a directory created
	# here would be unwritable in the container and CMake stops with "Unable
	# to (re)create the private pkgRedirects directory". Only this one
	# directory is opened; the files the container writes into it belong to
	# uid 1000 either way. On Windows the bind mount has no such ownership,
	# and chmod there is a no-op.
	chmod 0777 "$repo/build/docker" 2>/dev/null || true
	printf '%s\n' "$image_id" > "$stamp"
fi

echo "== running '$step' in $image"
# seccomp=unconfined is for the sanitizer runs: ThreadSanitizer disables ASLR
# through personality() and aborts with "unable to disable ASLR (perhaps
# sandboxing is enabled?)" when Docker's default seccomp profile blocks that
# call. The container still runs as an unprivileged user (uid 1000).
MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' \
	docker run --rm --init --security-opt seccomp=unconfined \
		-e MASTER_MIX_VERSION="${MASTER_MIX_VERSION:-}" \
		-v "${source_dir}:/src" \
		"$image" "$step"
