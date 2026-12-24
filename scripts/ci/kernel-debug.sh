#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Build the debug kernel KDAL's KUnit suites run on once a week
# (docs/kunit-debug-20261225.md): the prepared v6.18 tree of
# kernel-prepare.sh, with the SDK's config plus KASAN (generic, inline),
# lockdep (PROVE_LOCKING), the atomic-sleep checks, list debugging and
# kmemleak (scanned by the test's /init, not on a timer). Builds Image, so
# a 4-core runner needs about half an hour, then prepares the tree for
# external modules with the new kernel's own symbol versions.
#
# Usage: scripts/ci/kernel-debug.sh KDIR
# Prints the KDIR and IMAGE paths on its last two lines (the rest on stderr).
set -euo pipefail
# probe run: D4 of docs/kunit-debug-20261225.md

KDIR=$(cd "${1:?usage: kernel-debug.sh KDIR}" && pwd)
cd "$KDIR"
./scripts/config --file .config \
	-e KASAN -e KASAN_GENERIC -e KASAN_INLINE \
	-e PROVE_LOCKING -e DEBUG_ATOMIC_SLEEP -e DEBUG_LIST \
	-e DEBUG_FS -e DEBUG_KMEMLEAK -d DEBUG_KMEMLEAK_DEFAULT_OFF \
	-d DEBUG_KMEMLEAK_AUTO_SCAN --set-val DEBUG_KMEMLEAK_MEM_POOL_SIZE 65536
make ARCH=arm64 LLVM=1 olddefconfig >/dev/null
# what the build really has: olddefconfig drops an option whose dependencies fail
for o in KASAN_GENERIC PROVE_LOCKING DEBUG_ATOMIC_SLEEP DEBUG_KMEMLEAK KUNIT; do
	grep -q "^CONFIG_$o=y" .config || { echo "kernel-debug: CONFIG_$o is not set" >&2; exit 1; }
done
if grep -q "^CONFIG_DEBUG_KMEMLEAK_DEFAULT_OFF=y" .config; then
	echo "kernel-debug: kmemleak would be off by default" >&2
	exit 1
fi
grep -E "^CONFIG_DEBUG_KMEMLEAK" .config >&2
make ARCH=arm64 LLVM=1 -j"$(nproc)" Image >build-debug.log 2>&1 ||
	{ tail -40 build-debug.log >&2; exit 1; }
# the module build checks symbols against this kernel's own list (KASAN
# exports its __asan_* helpers), not the SDK kernel's Module.symvers
cp vmlinux.symvers Module.symvers
make ARCH=arm64 LLVM=1 modules_prepare >/dev/null
echo "kernel-debug: $(cat include/config/kernel.release), $(grep -c '^CONFIG_.*=y' .config) options set" >&2
echo "$KDIR"
echo "$KDIR/arch/arm64/boot/Image"
