#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# The kdal-dkms package, built and tried on this machine's own kernel
# (docs/open-findings-20261217-packaging.md, P1 to P4 and P6).
#
# Usage: scripts/ci/dkms-check.sh OUTDIR
# Needs root (sudo), debhelper, dh-dkms, dkms, cmake, gcc and the headers
# of the running kernel (linux-headers-$(uname -r)).
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$(mkdir -p "${1:?usage: dkms-check.sh OUTDIR}" && cd "$1" && pwd)
VERSION=$(cat "$ROOT/VERSION")
KVER=$(uname -r)
fail() { echo "FAIL: $*"; exit 1; }

echo "== P1: the module's tree"
tree_sh=$ROOT/scripts/release/dkms-tree.sh
rm -rf "$OUT/tree" && "$tree_sh" "$OUT/tree"
(cd "$OUT/tree" && find . -type f | sort) >"$OUT/tree.txt"
top=$(cut -d/ -f2 "$OUT/tree.txt" | sort -u | tr '\n' ' ')
[ "$top" = "LICENSE Makefile include src " ] || fail "top level is: $top"
[ "$(cut -d/ -f3 "$OUT/tree.txt" | grep -v '^$' | sort -u | tr '\n' ' ')" = "backends core drivers kdal " ] ||
	fail "second level: $(cut -d/ -f3 "$OUT/tree.txt" | sort -u | tr '\n' ' ')"
echo "ok: $(wc -l <"$OUT/tree.txt") files, only Makefile, LICENSE, include/kdal and src/{core,backends,drivers}"

echo "== P6, P2: the packages"
rm -rf "$OUT/src" && mkdir -p "$OUT/src"
git -C "$ROOT" ls-files -z | (cd "$ROOT" && xargs -0 tar -cf -) | tar -xf - -C "$OUT/src"
(cd "$OUT/src" && cp -r packaging/debian . && dpkg-buildpackage -us -uc -b -d >"$OUT/dpkg-build.log" 2>&1) ||
	{ tail -30 "$OUT/dpkg-build.log"; fail "dpkg-buildpackage"; }
debs=$(cd "$OUT" && ls ./*.deb | sed 's|^\./||; s|_.*||' | sort | tr '\n' ' ')
[ "$debs" = "kdal kdal-dev kdal-dkms " ] || fail "packages: $debs"
# lists go to files first: grep -q would close the pipe under pipefail
dpkg-deb -c "$OUT"/kdal_*.deb >"$OUT/kdal-deb.txt"
grep -q ' ./usr/bin/kdalc$' "$OUT/kdal-deb.txt" || fail "kdal has no kdalc"
grep -q ' ./usr/bin/kdality$' "$OUT/kdal-deb.txt" || fail "kdal has no kdality"
deb=$(ls "$OUT"/kdal-dkms_"$VERSION"-1_all.deb)
dpkg-deb -f "$deb" Architecture | grep -qx all || fail "kdal-dkms is not Architecture: all"
dpkg-deb -f "$deb" Depends | grep -q '^dkms' || fail "kdal-dkms does not depend on dkms"
dpkg-deb -c "$deb" | awk '{print $6}' >"$OUT/dkms-deb.txt"
for f in dkms.conf Makefile LICENSE src/core/demand.c include/kdal/core/kdal.h; do
	grep -qx "./usr/src/kdal-$VERSION/$f" "$OUT/dkms-deb.txt" || fail "kdal-dkms has no $f"
done
dpkg-deb --fsys-tarfile "$deb" | tar -xOf - "./usr/src/kdal-$VERSION/dkms.conf" >"$OUT/dkms.conf"
grep -qx "PACKAGE_VERSION=\"$VERSION\"" "$OUT/dkms.conf" || fail "dkms.conf has no PACKAGE_VERSION=\"$VERSION\""
echo "ok: kdal, kdal-dev and kdal-dkms; kdal-dkms is all, depends on dkms, holds the tree and dkms.conf $VERSION"

echo "== P3: install on $KVER"
# the logs are this user's files: only apt-get runs as root
sudo apt-get install -y -q "$deb" 2>&1 | cat >"$OUT/install.log" ||
	{ tail -40 "$OUT/install.log"; cat /var/lib/dkms/kdal/"$VERSION"/build/make.log 2>/dev/null | tail -40; fail "install"; }
dkms status kdal | tee "$OUT/dkms-status.txt"
grep -q "kdal/$VERSION, $KVER, .*: installed" "$OUT/dkms-status.txt" || fail "dkms status"
modinfo -k "$KVER" kdal | tee "$OUT/modinfo.txt"
grep -qE "^version: +$VERSION$" "$OUT/modinfo.txt" || fail "modinfo version"
grep -qE "^description: " "$OUT/modinfo.txt" || fail "modinfo description"
echo "ok: kdal.ko built and installed by DKMS for $KVER"

echo "== P4: remove"
sudo apt-get remove -y -q kdal-dkms 2>&1 | cat >"$OUT/remove.log" || { tail -20 "$OUT/remove.log"; fail "remove"; }
[ -z "$(dkms status kdal)" ] || fail "dkms still lists kdal: $(dkms status kdal)"
ls -d /usr/src/kdal-* >/dev/null 2>&1 && fail "/usr/src/kdal-* left behind"
echo "ok: removed, nothing left"
echo "dkms-check: PASS"
