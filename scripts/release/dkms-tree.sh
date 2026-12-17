#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Write kdal.ko's source tree for DKMS into OUT: the kbuild Makefile, the
# licence, the kernel-side headers and sources, nothing else
# (docs/open-findings-20261217-packaging.md, D-a).
#
# Usage: scripts/release/dkms-tree.sh OUT
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:?usage: dkms-tree.sh OUT}

mkdir -p "$OUT/include" "$OUT/src"
cp "$ROOT/Makefile" "$ROOT/LICENSE" "$OUT/"
cp -R "$ROOT/include/kdal" "$OUT/include/"
for d in core backends drivers; do
	cp -R "$ROOT/src/$d" "$OUT/src/"
done
# build products a developer's checkout may hold
find "$OUT" \( -name '*.o' -o -name '*.ko' -o -name '*.mod*' -o -name '.*.cmd' \) -type f -delete
