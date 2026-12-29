#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# scripts/release/draft-release.sh on a fake gh (K5-7,
# docs/a5-kdal-20261229.md): a rerun for a version that has a draft or a
# release is refused before anything is created, and the id printed is the
# one release for the tag. The fake keeps the repository's releases as
# lines "id tag draft" in a file; it does not run jq, so the --jq filter
# itself runs only on GitHub.
# Usage: scripts/release/test-draft-release.sh   (exit 0 if every case holds)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin"
cat >"$work/bin/gh" <<'GH'
#!/usr/bin/env bash
# the fake: "gh api ... --jq FILTER" lists the releases whose tag FILTER
# names; "gh release create TAG ..." adds a draft with the next id
set -euo pipefail
echo "$*" >>"$FAKE/calls"
case "$1 ${2:-}" in
"api --paginate")
	[ ! -e "$FAKE/list-fails" ] || exit 1
	if [ -s "$FAKE/lag" ]; then # the list lags the create
		n=$(cat "$FAKE/lag")
		[ "$n" -eq 0 ] || { echo $((n - 1)) >"$FAKE/lag"; exit 0; }
	fi
	tag=$(grep -o 'tag_name == "[^"]*"' <<<"$*" | cut -d'"' -f2)
	awk -v t="$tag" '$2 == t {print $1, $3}' "$FAKE/releases"
	;;
"release create")
	echo "$(( $(wc -l <"$FAKE/releases") + 100 )) $3 true" >>"$FAKE/releases"
	[ ! -e "$FAKE/lag-after-create" ] || cp "$FAKE/lag-after-create" "$FAKE/lag"
	[ ! -e "$FAKE/other-run" ] || echo "999 $3 true" >>"$FAKE/releases"
	echo "https://github.com/o/r/releases/tag/untagged-1"
	;;
*) echo "fake gh: $*" >&2; exit 2 ;;
esac
GH
chmod +x "$work/bin/gh"
bad=0

# case_run NAME [SETUP...]: a fresh fake repository, SETUP lines written
# to its files ("releases: 7 v0.2.0 true", "lag-after-create: 2",
# "list-fails: 1"), then
# draft-release.sh for 0.2.0; sets rc, out (stdout) and err
case_run() {
	FAKE="$work/$1"
	shift
	mkdir -p "$FAKE"
	: >"$FAKE/releases"
	: >"$FAKE/calls"
	for s in "$@"; do
		printf '%s\n' "${s#*: }" >>"$FAKE/${s%%:*}"
	done
	set +e
	out=$(FAKE=$FAKE PATH="$work/bin:$PATH" GITHUB_REPOSITORY=o/r KDAL_DRAFT_SLEEP=0 KDAL_DRAFT_TRIES=3 \
		"$ROOT/scripts/release/draft-release.sh" 0.2.0 abc123 notes.md a.tar.gz b.deb 2>"$FAKE/err")
	rc=$?
	set -e
	err=$(cat "$FAKE/err")
}
created() { grep -q "^release create" "$FAKE/calls"; }
# refused MESSAGE [none]: a failure saying MESSAGE; with "none", and no
# draft was created
refused() {
	[ "$rc" -ne 0 ] && grep -q "$1" <<<"$err" || return 1
	[ "${2:-}" != none ] || ! created
}
prints() { [ "$rc" -eq 0 ] && [ "$out" = "$1" ]; } # prints ID: success, stdout ID
check() { # check NAME CONDITION...: report one case
	local name=$1
	shift
	if "$@"; then
		echo "ok   $name"
	else
		echo "FAIL $name (rc $rc, out '$out', err '$err')"
		bad=1
	fi
}

case_run new "releases: 5 v0.1.9 true" "releases: 6 v0.1.8 false"
check "control: no release for v0.2.0: the new draft's id, alone on stdout" prints 102
case_run draft "releases: 7 v0.2.0 true"
check "K5-7: a draft for v0.2.0 exists: refused, nothing created" refused "already has a release or a draft" none
case_run published "releases: 8 v0.2.0 false"
check "K5-7: a release for v0.2.0 exists: refused, nothing created" refused "already has a release or a draft" none
case_run nolist "list-fails: 1"
check "the list fails: refused, nothing created" refused "cannot list" none
case_run lag "lag-after-create: 2"
check "control: the list lags the create twice: the id on the third" prints 100
case_run lost "lag-after-create: 5"
check "the draft never shows: refused" refused "no draft for v0.2.0"
case_run other "other-run: 1"
check "K5-7: two drafts after the create: refused" refused "another run made one"

if [ "$bad" -ne 0 ]; then
	echo "draft-release: FAIL"
	exit 1
fi
echo "draft-release: every case holds"
