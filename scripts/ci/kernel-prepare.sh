#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Prepare the pinned arm64 kernel that KDAL's KUnit run builds against.
#
# The kernel itself (Image, .config, Module.symvers) is built by ELMOS's CI
# (Linux v6.18, arm64 defconfig + CONFIG_KUNIT=y, LLVM) and published as the
# private package ghcr.io/nguyentrongphuc552003/elmos-sdk; KDAL's CI pulls a
# pinned tag into WORKDIR first (docs/ci-sdk.md), and so does a local run
# (the pull command is printed when a file is missing). The older hand-made
# release "ci-kernel-v6.18-kunit" no longer exists, so there is no download
# fallback (A3-K13, docs/a3-minors-2-20261225.md). The script checks the
# hashes, fetches the matching v6.18 source and runs modules_prepare, so a
# small runner never compiles the kernel.
#
# Usage: scripts/ci/kernel-prepare.sh [WORKDIR]   (default: build/ci-kernel)
# Prints the KDIR and IMAGE paths on its last two lines.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${1:-$ROOT/build/ci-kernel}
# The source tarball and its SHA-256 from kernel.org's sha256sums.asc, the
# value ELMOS's SDK build checks (sdk/versions.env); another URL needs its
# own hash (docs/kernel-source-hash-20261219.md, XC-9)
LINUX_VERSION=6.18
LINUX_SHA256=9106a4605da9e31ff17659d958782b815f9591ab308d03b0ee21aad6c7dced4b
SRC_URL=${KDAL_CI_KERNEL_SRC:-https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$LINUX_VERSION.tar.xz}
if [ -n "${KDAL_CI_KERNEL_SRC:-}" ]; then
	LINUX_SHA256=${KDAL_CI_KERNEL_SRC_SHA256:?KDAL_CI_KERNEL_SRC needs KDAL_CI_KERNEL_SRC_SHA256}
fi
mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
cd "$WORK"

for f in SHA256SUMS Image.gz config Module.symvers kernel.release; do
	# the pinned SDK's files, pulled by the kernel-tree action or by hand
	if [ ! -s "$f" ]; then
		sdk=$(sed -n 's/^ *SDK: *\(ghcr\.io[^ ]*\).*/\1/p' "$ROOT/.github/actions/kernel-tree/action.yml" | sed -n 1p)
		echo "kernel-prepare: $WORK/$f is missing; pull the pinned SDK first:" >&2
		echo "  oras pull ${sdk:-<the SDK reference in .github/actions/kernel-tree/action.yml>} -o $WORK" >&2
		echo "(docs/ci-sdk.md; the SDK package is private)" >&2
		exit 1
	fi
done
sha256sum -c SHA256SUMS
REL=$(cat kernel.release)
case "$REL" in
"$LINUX_VERSION".*) ;;
*) echo "kernel.release $REL is not Linux $LINUX_VERSION, the source this script pins" >&2; exit 1 ;;
esac

if [ ! -d "linux-$LINUX_VERSION" ]; then
	curl -fsSL -o "linux-$LINUX_VERSION.tar.xz" "$SRC_URL"
	echo "$LINUX_SHA256  linux-$LINUX_VERSION.tar.xz" | sha256sum -c - ||
		{ rm -f "linux-$LINUX_VERSION.tar.xz"; echo "kernel source: SHA-256 differs from the pin" >&2; exit 1; }
	tar -xJf "linux-$LINUX_VERSION.tar.xz"
	rm -f "linux-$LINUX_VERSION.tar.xz"
fi
KDIR=$WORK/linux-$LINUX_VERSION
cp config "$KDIR/.config"
# The release string must match the Image (the old hand-made release
# carries "-dirty" from ELMOS's macOS host patch; the SDK kernel has none);
# LOCALVERSION reproduces it on a clean tree.
LV=${REL#"$LINUX_VERSION".0}
make -C "$KDIR" ARCH=arm64 LLVM=1 LOCALVERSION="$LV" olddefconfig >/dev/null
make -C "$KDIR" ARCH=arm64 LLVM=1 LOCALVERSION="$LV" modules_prepare >/dev/null
cp Module.symvers "$KDIR/Module.symvers"
got=$(cat "$KDIR/include/config/kernel.release")
if [ "$got" != "$REL" ]; then
	echo "kernel release $got does not match the Image ($REL)" >&2
	exit 1
fi
[ -f Image ] || gunzip -k Image.gz
echo "$KDIR"
echo "$WORK/Image"
