#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# The draft of the release workflow (.github/workflows/release.yml, job
# draft): refuses when a release or a draft for vVERSION exists, creates the
# draft and prints its id, the one release for the tag. Before K5-7
# (docs/a5-kdal-20261229.md) only the Git tag was checked, and a draft has
# no tag yet: a rerun added a second draft beside the first, and the first
# match of the list (`sed -n 1p`) could be the old one, whose assets the
# test jobs would then run.
#
# Usage: scripts/release/draft-release.sh VERSION TARGET NOTES ASSET...
#   GITHUB_REPOSITORY and GH_TOKEN as in the workflow. The id goes to
#   stdout, everything else to stderr. Tested on a fake gh by
#   scripts/release/test-draft-release.sh.
set -euo pipefail

version=$1
target=$2
notes=$3
shift 3
tag="v$version"
repo=${GITHUB_REPOSITORY:?GITHUB_REPOSITORY is not set}

# releases TAG: "id draft" of every release of the repository for TAG,
# drafts included (they are listed only to a token that can write)
releases() {
	gh api --paginate "repos/$repo/releases?per_page=100" \
		--jq ".[] | select(.tag_name == \"$1\") | \"\(.id) \(.draft)\""
}

if ! found=$(releases "$tag"); then
	echo "FAIL: cannot list the releases of $repo" >&2
	exit 1
fi
if [ -n "$found" ]; then
	echo "FAIL: $tag already has a release or a draft (id and draft: $(tr '\n' ' ' <<<"$found")); delete it or choose another version" >&2
	exit 1
fi

# gh prints the draft's URL: not the id, so not on stdout
gh release create "$tag" "$@" --draft --target "$target" \
	--title "$tag [untested]" --notes-file "$notes" >&2

# the list can lag the create by seconds (HAVEN try-release run
# 50467565989 missed its own draft): ask for 30 s; an error retries too
# (R4-9)
for _ in $(seq "${KDAL_DRAFT_TRIES:-10}"); do
	found=$(releases "$tag") || found=
	n=$(grep -c . <<<"$found" || true)
	if [ "$n" -gt 1 ]; then
		echo "FAIL: $n releases for $tag after the create ($(tr '\n' ' ' <<<"$found")): another run made one" >&2
		exit 1
	fi
	if [ "$n" -eq 1 ]; then
		read -r id draft <<<"$found"
		if [ "$draft" != true ]; then
			echo "FAIL: release $id for $tag is not a draft" >&2
			exit 1
		fi
		echo "$id"
		exit 0
	fi
	sleep "${KDAL_DRAFT_SLEEP:-3}"
done
echo "FAIL: no draft for $tag" >&2
exit 1
