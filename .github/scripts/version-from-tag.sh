#!/usr/bin/env bash
#
# Derives the release version from a tag, and the CHANGELOG section that had to
# document it. release.yml runs this in the first job; test-version-from-tag.sh
# checks it against a table, so a release dry run is a backstop and not the only
# place the rules are exercised.
#
#   bash .github/scripts/version-from-tag.sh v1.2.0-beta-1
#   tag=v1.2.0-beta-1
#   version=1.2.0-beta-1
#   base=1.2.0
#   pre_release=true
#
# stdout is the key=value form $GITHUB_OUTPUT reads. One argument: the tag, with
# its leading "v". Exit 1 for a tag that does not match, 2 for a wrong call.
set -euo pipefail

# v<major>.<minor>.<patch>, then an optional suffix: a chain of alphanumeric
# parts joined by "." or "-". v1.1.0-beta.2 and v1.2.0-beta-1 are both fine; a
# leading, trailing or doubled separator is not.
pattern='^v([0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z]+([.-][0-9A-Za-z]+)*)?)$'

if [ "$#" -ne 1 ] || [ -z "${1-}" ]; then
  echo "usage: version-from-tag.sh <tag>" >&2
  exit 2
fi
tag=$1

if [[ ! $tag =~ $pattern ]]; then
  echo "::error::Tag '$tag' is not v<major>.<minor>.<patch>[-suffix]"
  exit 1
fi
version=${BASH_REMATCH[1]}

# A pre-release documents the release it previews: the section of "1.2.0-beta-1"
# is "## 1.2.0". Cut at the first hyphen after the patch number - cutting at the
# last one gives "1.2.0-beta", which no changelog has.
base=${version%%-*}

pre_release=false
if [ "$base" != "$version" ]; then
  pre_release=true
fi

printf 'tag=%s\nversion=%s\nbase=%s\npre_release=%s\n' \
  "$tag" "$version" "$base" "$pre_release"
