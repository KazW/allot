#!/usr/bin/env bash
# Decides how the release workflow tags a push to master.
#
#   release-decision.sh PREVIOUS_VERSION DRY_RUN_RELEASE_TYPE < commit messages
#
# PREVIOUS_VERSION is the latest tag without its "v"; DRY_RUN_RELEASE_TYPE is
# what github-tag-action would bump (major, minor, patch, or empty for no
# release). The commit messages are those since the previous tag, in full.
#
# Prints one `action=` line, plus `custom_tag=` for a Release-As:
#   none    nothing calls for a release
#   normal  tag as the action works it out
#   minor   a breaking change while still 0.x: bump the minor, not the major
#   custom  a `Release-As: X.Y.Z` footer: tag exactly that
# Exits 1, with the reason on stderr, for a bad or conflicting Release-As.
set -euo pipefail

previous="${1:?previous version}"
release_type="${2-}"

semver='^[0-9]+\.[0-9]+\.[0-9]+$'

# greater A B: is semver A newer than B?
greater() {
  local a b i
  IFS=. read -ra a <<<"$1"
  IFS=. read -ra b <<<"$2"
  for i in 0 1 2; do
    ((a[i] > b[i])) && return 0
    ((a[i] < b[i])) && return 1
  done
  return 1
}

[[ $previous =~ $semver ]] || {
  echo "previous version '$previous' is not X.Y.Z" >&2
  exit 1
}

# `|| true`: no footer is a normal case, and grep exits 1 then.
mapfile -t requested < <(tr -d '\r' | { grep '^Release-As: ' || true; } | sed 's/^Release-As: *//; s/ *$//' | sort -u)

if ((${#requested[@]} > 1)); then
  echo "conflicting Release-As footers: ${requested[*]}" >&2
  exit 1
fi

if ((${#requested[@]} == 1)); then
  version="${requested[0]}"
  [[ $version =~ $semver ]] || {
    echo "Release-As '$version' is not X.Y.Z" >&2
    exit 1
  }
  greater "$version" "$previous" || {
    echo "Release-As $version is not greater than the current $previous" >&2
    exit 1
  }
  echo "action=custom"
  echo "custom_tag=$version"
elif [[ -z $release_type ]]; then
  echo "action=none"
elif [[ $release_type == major && $previous == 0.* ]]; then
  echo "action=minor"
else
  echo "action=normal"
fi
