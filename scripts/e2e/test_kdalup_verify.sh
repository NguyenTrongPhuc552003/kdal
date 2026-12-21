#!/bin/sh
# kdalup's integrity decision (A3-K2, docs/a3-majors-20261221.md): a
# matching SHA256SUMS passes, a wrong one aborts, a missing one aborts
# unless KDALUP_ALLOW_UNVERIFIED=1. The download is stubbed.
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
KDALUP_NO_MAIN=1
. "$ROOT/scripts/installer/kdalup.sh"
printf 'payload\n' >"$T/kdal-9.9.9-linux-x86_64.tar.gz"
good="$(eval "$(sha256_cmd)" "$T/kdal-9.9.9-linux-x86_64.tar.gz" | awk '{print $1}')"
SUMS=""
download() { [ -n "$SUMS" ] || return 1; printf '%s\n' "$SUMS" >"$2"; }
fails=0
check() { # name, expected status, then the environment's override
	got=0
	KDALUP_ALLOW_UNVERIFIED="$3" archive_verified "$T/kdal-9.9.9-linux-x86_64.tar.gz" v9.9.9 >/dev/null 2>&1 || got=$?
	if [ "$got" = "$2" ]; then echo "ok: $1"; else echo "FAIL: $1 (status $got, wanted $2)"; fails=$((fails + 1)); fi
}
SUMS="$good  kdal-9.9.9-linux-x86_64.tar.gz"
check "matching sum installs" 0 0
SUMS="$(printf '%064d' 0)  kdal-9.9.9-linux-x86_64.tar.gz"
check "wrong sum aborts" 1 0
check "wrong sum aborts even with the override" 1 1
SUMS="$good  kdal-9.9.9-linux-x86_64.tar.gz.sig"
check "no exact entry aborts" 1 0
SUMS=""
check "no SHA256SUMS aborts" 1 0
check "no SHA256SUMS installs with the override" 0 1
[ "$fails" -eq 0 ]
