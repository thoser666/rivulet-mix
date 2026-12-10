#!/usr/bin/env bash
#
# Finds the newest OBS Studio release - a beta counts, that is the point - and
# the newest obs-deps release, plus the SHA256 of the three archives the Windows
# build downloads. obs-next.yml runs this once a week; the answer goes out in the
# key=value form $GITHUB_OUTPUT reads.
#
#   bash .github/scripts/resolve-obs-next.sh [obs-tag] [deps-tag]
#
# Output:
#   obs_studio=33.1.0-beta1   obs_studio_hash=<hex>
#   obs_deps=2026-10-23       obs_deps_hash=<hex>   qt6_hash=<hex>
#   new=true|false            false when these are the versions CI already pins
#
# Exit 1 when a release has no archive for the build (a beta without a sources
# tarball, say) - then there is nothing to test and the run should say so.
#
# stdout is only the key=value pairs, because the caller redirects it into
# $GITHUB_OUTPUT; notices and errors go to stderr, where GitHub still reads the
# ::notice:: and ::error:: commands.
set -euo pipefail

workflow=.github/workflows/msvc-build.yml

# The digest GitHub reports for a release asset. Empty when the release or the
# asset is not there, which is the one case a caller has to act on.
asset_digest() { # repo tag asset
  gh api "repos/obsproject/$1/releases/tags/$2" \
    --jq ".assets[] | select(.name == \"$3\") | .digest" 2>/dev/null |
    sed -n 's/^sha256://p' || true
}

newest_tag() { # repo
  gh api "repos/obsproject/$1/releases?per_page=20" \
    --jq 'sort_by(.published_at) | last | .tag_name'
}

# The versions msvc-build.yml and release.yml already build against. A week in
# which nothing moved needs no build, so the job reports that instead.
pinned() { # variable
  tr -d '\r' < "$workflow" | sed -n "s/^  $1: '\([^']*\)'$/\1/p"
}

obs=${1:-}
deps=${2:-}
[ -n "$obs" ] || obs=$(newest_tag obs-studio)
[ -n "$deps" ] || deps=$(newest_tag obs-deps)

obs_hash=$(asset_digest obs-studio "$obs" "OBS-Studio-$obs-Sources.tar.gz")
deps_hash=$(asset_digest obs-deps "$deps" "windows-deps-$deps-x64.zip")
qt6_hash=$(asset_digest obs-deps "$deps" "windows-deps-qt6-$deps-x64.zip")

if [ -z "$obs_hash" ]; then
  echo "::error::obs-studio $obs has no release or no OBS-Studio-$obs-Sources.tar.gz - cannot build the SDK" >&2
  exit 1
fi
if [ -z "$deps_hash" ] || [ -z "$qt6_hash" ]; then
  echo "::error::obs-deps $deps has no release or no windows-deps-$deps-x64.zip / windows-deps-qt6-$deps-x64.zip" >&2
  exit 1
fi

pinned_obs=$(pinned OBS_STUDIO_VERSION)
pinned_deps=$(pinned OBS_DEPS_VERSION)
new=true
if [ "$obs" = "$pinned_obs" ] && [ "$deps" = "$pinned_deps" ]; then
  new=false
  echo "::notice::Nothing newer than the pinned obs-studio $obs / obs-deps $deps - no build this week" >&2
else
  echo "::notice::Newest is obs-studio $obs (pinned $pinned_obs) and obs-deps $deps (pinned $pinned_deps)" >&2
fi

printf 'obs_studio=%s\n' "$obs"
printf 'obs_studio_hash=%s\n' "$obs_hash"
printf 'obs_deps=%s\n' "$deps"
printf 'obs_deps_hash=%s\n' "$deps_hash"
printf 'qt6_hash=%s\n' "$qt6_hash"
printf 'new=%s\n' "$new"
