#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Build kdal.ko with its KUnit suites, boot it in QEMU (arm64 virt) and
# check the KTAP results.
#
# Usage: scripts/ci/kunit-qemu.sh KDIR IMAGE [OUTDIR]
#   KDIR   prepared arm64 kernel tree (modules_prepare done, Module.symvers)
#   IMAGE  arm64 kernel Image built from the same tree, CONFIG_KUNIT=y
#   OUTDIR where the log and summary go (default: build/kunit)
#
# Needs clang, ld.lld, GNU make 4+, python3, dtc and qemu-system-aarch64.
# The guest device tree gets one "kdal,device" node over QEMU's PL061 GPIO
# (MMIO 0x9030000, SPI 7 = INTID 39) and test nodes with several reg
# entries, interrupts and IOMMUs, some disabled, so the run also checks the
# resource demand KDAL reports for every enabled node (debugfs "demand",
# FF-A vocabulary; docs/open-findings-20261217.md, E1 to E8). A
# "kdal,soc-glue" node names a clock no driver provides, so the SoC glue
# meets -EPROBE_DEFER at load (A3-K4, docs/a3-minors-20261221.md). The
# nodes after it are the cases of docs/a5-kdal-20261229.md: a kdal,device
# under a disabled bus (K5-5), two kdal,device nodes named dup@0 on two
# buses and one whose path is too long for a device name (K5-10), a PPI and an SPI out of range (K5-9) and a two-cell IOMMU
# specifier (K5-9). A second boot without printk.devkmsg=on gets the same
# checks (K5-1).
# Exit 0 only if every expected suite ran and no case failed.
set -euo pipefail

KDIR=$(cd "$1" && pwd)
IMAGE=$2
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${3:-$ROOT/build/kunit}
SUITES="kdal-registry kdal-event kdal-core kdal-driver kdal-accel kdal-demand"
mkdir -p "$OUT"

echo "== build kdal.ko (KDAL_KUNIT=y) against $KDIR"
make -C "$KDIR" M="$ROOT" ARCH=arm64 LLVM=1 KDAL_KUNIT=y modules >"$OUT/build.log" 2>&1 ||
	{ tail -30 "$OUT/build.log"; exit 1; }

echo "== build /init and the initramfs"
clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static -O2 \
	-fno-stack-protector -fuse-ld=lld -Wl,-e,_start \
	-o "$OUT/init" "$ROOT/scripts/ci/kunit-init.c"
python3 "$ROOT/scripts/ci/mkcpio.py" "$OUT/initramfs.cpio" "$OUT/init" "$ROOT/kdal.ko"

echo "== device tree with a kdal,device node"
# the debug kernel (docs/kunit-debug-20261225.md) needs more memory (KASAN's
# shadow, kmemleak's pool) and time
QEMU_MEM=${KDAL_QEMU_MEM:-512}
QEMU_TIMEOUT=${KDAL_QEMU_TIMEOUT:-300}
QEMU_MACHINE=(-M virt -cpu cortex-a72 -smp 2 -m "$QEMU_MEM" -nographic -no-reboot -nic none)
qemu-system-aarch64 "${QEMU_MACHINE[@]}" -machine dumpdtb="$OUT/virt.dtb" >/dev/null 2>&1
dtc -q -I dtb -O dts -o "$OUT/virt.dts" "$OUT/virt.dtb"
python3 - "$OUT/virt.dts" "$ROOT/scripts/ci/qemu-test-device.json" <<'PY'
import json, sys
p = sys.argv[1]
t = json.load(open(sys.argv[2]))  # docs/qemu-test-device-20261219.md
s = open(p).read().rstrip()
assert s.endswith("};")
node = f"""
	{t["node"]} {{
		compatible = "{t["compatible"]}";
		reg = <0x00 {t["base"]} 0x00 {t["size"]}>;
		interrupts = <0x00 {t["spi"]:#04x} {t["flags"]:#04x}>;
	}};
""" + """
	kdal-multi@c100000 {
		compatible = "kdal,test";
		reg = <0x00 0xc100000 0x00 0x1000>, <0x00 0xc110000 0x00 0x2000>;
		interrupts = <0x00 100 0x04>, <0x00 101 0x04>, <0x00 102 0x04>,
			     <0x00 103 0x04>, <0x00 104 0x04>, <0x00 105 0x04>;
		iommus = <0x9001 8>, <0x9001 9>, <0x9002 5>;
	};

	kdal-iommu@c120000 {
		compatible = "kdal,test-iommu";
		reg = <0x00 0xc120000 0x00 0x1000>;
		#iommu-cells = <1>;
		phandle = <0x9001>;
	};

	kdal-iommu@c130000 {
		compatible = "kdal,test-iommu";
		reg = <0x00 0xc130000 0x00 0x1000>;
		#iommu-cells = <1>;
		phandle = <0x9002>;
	};

	kdal-off@c140000 {
		compatible = "kdal,test";
		status = "disabled";
		reg = <0x00 0xc140000 0x00 0x1000>;
		interrupts = <0x00 106 0x04>;
	};

	kdal-clk-absent {
		compatible = "kdal,test-clock";
		#clock-cells = <0>;
		phandle = <0x9003>;
	};

	kdal-soc-glue {
		compatible = "kdal,soc-glue";
		clocks = <0x9003>;
	};

	kdal-offbus {
		compatible = "simple-bus";
		status = "disabled";
		#address-cells = <2>;
		#size-cells = <2>;
		ranges;

		child@c150000 {
			compatible = "kdal,test";
			reg = <0x00 0xc150000 0x00 0x1000>;
		};

		dev@c158000 {
			compatible = "kdal,device";
			reg = <0x00 0xc158000 0x00 0x1000>;
		};
	};

	kdal-bus-a {
		compatible = "simple-bus";
		#address-cells = <1>;
		#size-cells = <1>;
		ranges = <0x0 0x00 0xc160000 0x2000>;

		dup@0 {
			compatible = "kdal,device";
			reg = <0x0 0x1000>;
		};

		a-name-longer-than-kdal-keeps@1000 {
			compatible = "kdal,device";
			reg = <0x1000 0x1000>;
		};
	};

	kdal-bus-b {
		compatible = "simple-bus";
		#address-cells = <1>;
		#size-cells = <1>;
		ranges = <0x0 0x00 0xc170000 0x1000>;

		dup@0 {
			compatible = "kdal,device";
			reg = <0x0 0x1000>;
		};
	};

	kdal-irqs@c190000 {
		compatible = "kdal,test";
		reg = <0x00 0xc190000 0x00 0x1000>;
		interrupts = <0x01 20 0x04>, <0x00 990 0x04>, <0x00 107 0x04>;
	};

	kdal-iommu@c1a0000 {
		compatible = "kdal,test-iommu";
		reg = <0x00 0xc1a0000 0x00 0x1000>;
		#iommu-cells = <2>;
		phandle = <0x9004>;
	};

	kdal-mcell@c1b0000 {
		compatible = "kdal,test";
		reg = <0x00 0xc1b0000 0x00 0x1000>;
		iommus = <0x9004 3 0xff>, <0x9001 7>;
	};
"""
open(p, "w").write(s[:-2] + node + "};\n")
PY
dtc -q -I dts -O dtb -o "$OUT/kdal.dtb" "$OUT/virt.dts"

# boot NAME [APPEND]: one boot, its console in $OUT/NAME.log
APPEND="console=ttyAMA0 panic=-1 rdinit=/init printk.devkmsg=on"
boot() {
	timeout "$QEMU_TIMEOUT" qemu-system-aarch64 "${QEMU_MACHINE[@]}" -dtb "$OUT/kdal.dtb" \
		-kernel "$IMAGE" -initrd "$OUT/initramfs.cpio" \
		-append "${2:-$APPEND}" >"$OUT/$1.raw" 2>&1 || true
	tr -d '\r' <"$OUT/$1.raw" >"$OUT/$1.log"
}

echo "== boot in QEMU"
boot console

# check_boot LOG JSON: scripts/ci/kunit-checks.sh
# shellcheck source=scripts/ci/kunit-checks.sh
. "$ROOT/scripts/ci/kunit-checks.sh"

echo "== results"
fail=0
check_boot "$OUT/console.log" "$OUT/demand.json"
{
	echo "kernel: $(set +o pipefail; strings "$IMAGE" 2>/dev/null | grep -m1 '^Linux version')"
	for s in $SUITES; do
		awk -v s="$s" '$0 ~ "# Subtest: "s"$" {f=1} f && /# Totals:/ {sub(/.*# Totals: /,""); print s": "$0; exit}' "$OUT/console.log"
	done
} >"$OUT/summary.txt"
if [ "$fail" -ne 0 ]; then
	echo "KUnit: FAIL (log: $OUT/console.log)"
	exit 1
fi
echo "KUnit: PASS"

# K5-1 (docs/a5-kdal-20261229.md): without printk.devkmsg=on, as HAVEN
# boots partition A, /dev/kmsg keeps 10 records per 5 s of each open file
# and drops the rest; the init program turns the limit off itself, so this
# boot must pass every check too
echo "== a boot without printk.devkmsg=on"
boot ratelimit "console=ttyAMA0 panic=-1 rdinit=/init"
fail=0
check_boot "$OUT/ratelimit.log" "$OUT/ratelimit.json"
if [ "$fail" -ne 0 ]; then
	echo "KUnit: FAIL without printk.devkmsg=on (log: $OUT/ratelimit.log)"
	exit 1
fi
echo "KUnit: PASS without printk.devkmsg=on"

# Stress (docs/open-findings-20261121.md, row O6): KDAL_KUNIT_BOOTS more
# boots of the same build; each gets every check of the first boot
# (A3-K9).
boots=${KDAL_KUNIT_BOOTS:-0}
if [ "$boots" -gt 0 ]; then
	bad=0
	for i in $(seq 1 "$boots"); do
		boot stress
		fail=0
		check_boot "$OUT/stress.log" "$OUT/stress.json" >"$OUT/stress-check.log"
		if [ "$fail" -ne 0 ]; then
			bad=$((bad + 1))
			cp "$OUT/stress.log" "$OUT/stress-fail-$i.log"
			grep -E "FAIL|MISSING" "$OUT/stress-check.log" | sed "s/^/boot $i: /" || true
		fi
	done
	echo "stress: $bad of $boots boots failed"
	[ "$bad" -eq 0 ] || exit 1
fi
