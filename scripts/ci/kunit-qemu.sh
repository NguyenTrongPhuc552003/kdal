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
# meets -EPROBE_DEFER at load (A3-K4, docs/a3-minors-20261221.md).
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
	};
"""
open(p, "w").write(s[:-2] + node + "};\n")
PY
dtc -q -I dts -O dtb -o "$OUT/kdal.dtb" "$OUT/virt.dts"

echo "== boot in QEMU"
timeout "$QEMU_TIMEOUT" qemu-system-aarch64 "${QEMU_MACHINE[@]}" -dtb "$OUT/kdal.dtb" \
	-kernel "$IMAGE" -initrd "$OUT/initramfs.cpio" \
	-append "console=ttyAMA0 panic=-1 rdinit=/init printk.devkmsg=on" >"$OUT/console.raw" 2>&1 || true
tr -d '\r' <"$OUT/console.raw" >"$OUT/console.log"

# check_boot LOG JSON: every check of a boot, the same for the first boot
# and each stress boot (A3-K9, docs/a3-minors-20261221.md); sets fail=1 on
# any failure
check_boot() {
	log=$1
	json=$2
	for s in $SUITES; do
		# KTAP: "    # Subtest: <suite>" ... "# Totals: pass:N fail:N skip:N total:N"
		totals=$(awk -v s="$s" '
			$0 ~ "# Subtest: "s"$" { in_s = 1 }
			in_s && /# Totals:/ { sub(/.*# Totals: /, ""); print; exit }' "$log")
		if [ -z "$totals" ]; then
			echo "MISSING $s"
			fail=1
			continue
		fi
		echo "$s: $totals"
		case "$totals" in
		*"fail:0 "*) ;;
		*) fail=1 ;;
		esac
	done
	# the report's own lines, tagged (scripts/ci/demand-extract.py)
	python3 "$ROOT/scripts/ci/demand-extract.py" "$log" "$json" || true
	if python3 - "$json" "$ROOT/scripts/ci/qemu-test-device.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
t = json.load(open(sys.argv[2]))
assert d["format"] == "kdal-demand/2", d["format"]
regs = d["device-regions"]
def one(desc, region=0):
    got = [r for r in regs if r["description"] == desc and r.get("region", 0) == region]
    assert len(got) == 1, (desc, region, got)
    return got[0]
def mmio(r, base, pages):
    assert r["base-address"] == base and r["pages-count"] == pages, r
def irqs(r, ids):
    assert [i["id"] for i in r.get("interrupts", [])] == ids, r
# E1
for desc, base, intid in (("pl011@9000000", "0x9000000", 33), ("pl031@9010000", "0x9010000", 34),
                          (t["over"], t["base"], t["intid"]), (t["node"], t["base"], t["intid"])):
    r = one(desc); mmio(r, base, 1); irqs(r, [intid])
# E2
r = one("intc@8000000"); mmio(r, "0x8000000", 16); irqs(r, [])
mmio(one("intc@8000000", 1), "0x8010000", 16)
mmio(one("flash@0"), "0x0", 16384); mmio(one("flash@0", 1), "0x4000000", 16384)
r = one("pcie@10000000"); mmio(r, "0x4010000000", 65536); irqs(r, [])
# E3
r = one("timer"); assert r["pages-count"] == 0 and "base-address" not in r, r; irqs(r, [29, 30, 27, 26])
irqs(one("pmu"), [23])
# E4
virtio = [r for r in regs if r["description"].startswith("virtio_mmio@")]
assert len(virtio) == 32, len(virtio)
assert sorted(r["interrupts"][0]["id"] for r in virtio) == list(range(48, 80)), virtio
mmio(one("virtio_mmio@a003e00"), "0xa003000", 1)
# E5
names = {r["description"] for r in regs}
gone = {"memory@40000000", "cpu@0", "cpu@1", "psci", "chosen", "platform-bus@c000000", "gpio-keys",
        "apb-pclk", "kdal-off@c140000", "child@c150000"}
assert not names & gone, names & gone
# E6
r = one("kdal-multi@c100000"); mmio(r, "0xc100000", 1); irqs(r, list(range(132, 138)))
assert r["smmu-id"] == 0 and r["stream-ids"] == [8, 9] and r["smmu-node"] == "/kdal-iommu@c120000", r
mmio(one("kdal-multi@c100000", 1), "0xc110000", 2)
r = one("kdal-multi@c100000", 2)
assert r["pages-count"] == 0 and r["smmu-id"] == 1 and r["stream-ids"] == [5], r
print(f"demand: E1 to E6 hold ({len(regs)} regions)")
PY
	then :; else echo "demand: FAIL ($json)"; fail=1; fi
	grep -E "not ok [0-9]+ test_" "$log" || true
	grep -E "Oops|BUG:|KDAL-CI:" "$log" || true
	# /dev/kdal root only (KD-09, docs/open-findings-20261219.md, A1)
	if grep -q "KDAL-CI: /dev/kdal mode 020600" "$log"; then
		echo "devnode: A1 holds (crw-------)"
	else
		echo "devnode: FAIL ($(grep -o 'KDAL-CI: [a-z/ ]*dev[a-z/ ]*[0-9]*' "$log" | head -1))"
		fail=1
	fi
	# a report cut by the init program's buffer or by a kernel log record (KD-06)
	if grep -q "KDAL-CI: demand" "$log"; then
		echo "demand: FAIL (truncated report or line)"
		fail=1
	fi
	# a kernel Oops, BUG, warning (it prints a call trace) or panic fails the
	# job, even after the KUnit totals (KD-08)
	if grep -qE "Oops|BUG:|Call trace:|Kernel panic" "$log"; then
		echo "kernel: FAIL (Oops, BUG, call trace or panic in $log)"
		fail=1
	fi
	# /dev/kdal comes up last, after every driver (A3-K3, M1)
	gpu=$(grep -m1 -n "kdal: gpu driver registered" "$log" | cut -d: -f1 || true)
	dev=$(grep -m1 -n "kdal: /dev/kdal registered" "$log" | cut -d: -f1 || true)
	if [ -n "$gpu" ] && [ -n "$dev" ] && [ "$dev" -gt "$gpu" ]; then
		echo "init order: M1 holds (/dev/kdal registered last)"
	else
		echo "init order: FAIL (gpu driver line ${gpu:-none}, /dev/kdal line ${dev:-none})"
		fail=1
	fi
	# the module unloads, so its exit path runs under the same checks
	# (docs/kunit-debug-20261225.md, D3)
	if grep -q "KDAL-CI: rmmod ok" "$log"; then
		echo "unload: rmmod ok"
	else
		echo "unload: FAIL (no 'rmmod ok')"
		fail=1
	fi
	# kmemleak (debug kernel only): it scanned, and found no unreferenced
	# object KDAL allocated
	grep -E "kmemleak: |KDAL-CI: kmemleak" "$log" | grep -v "KDAL-LEAK" | head -5 || true
	if grep -q "KDAL-CI: kmemleak scan refused" "$log"; then
		echo "kmemleak: FAIL (the scan was refused: kmemleak is off)"
		fail=1
	fi
	if grep -q "KDAL-LEAK| " "$log"; then
		if python3 - "$log" <<'PY'; then
import re, sys
# objects per scan; after the unload KDAL's frames print as bare addresses
# ("0x..."), so an object new there with such a frame counts as KDAL's too
scans, cur = {}, None
for line in open(sys.argv[1], errors="replace"):
    m = re.search(r"KDAL-LEAK\| (.*)", line)
    if not m:
        continue
    text = m.group(1).strip()
    if text.startswith("scan-"):
        scan = scans.setdefault(text, {})
    elif text.startswith("unreferenced object"):
        cur = scan.setdefault(text.split()[2], [])
        cur.append(text)
    elif cur is not None and text != "end":
        cur.append(text)
loaded = scans.get("scan-loaded", {})
ours = [b for b in loaded.values() if any("kdal" in t for t in b)]
for addr, b in scans.get("scan-unloaded", {}).items():
    bare = any(re.fullmatch(r"(\[<[0-9a-f]+>\] )?0x[0-9a-f]+", t) for t in b)
    if addr not in loaded and (bare or any("kdal" in t for t in b)):
        ours.append(b)
total = len(set(loaded) | set(scans.get("scan-unloaded", {})))
print(f"kmemleak: {total} unreferenced objects, {len(ours)} KDAL's")
for b in ours[:3]:
    print("  " + "\n  ".join(b[:12]))
sys.exit(1 if ours else 0)
PY
			echo "kmemleak: no KDAL object"
		else
			echo "kmemleak: FAIL"
			fail=1
		fi
	fi
	# a SoC glue clock with no provider does not fail the load (A3-K4, M2)
	if grep -q "kdal: SoC glue: clock not available (-517)" "$log"; then
		echo "soc glue: M2 holds (deferred clock, load went on)"
	else
		echo "soc glue: FAIL (no deferred-clock line)"
		fail=1
	fi
}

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

# Stress (docs/open-findings-20261121.md, row O6): KDAL_KUNIT_BOOTS more
# boots of the same build; each gets every check of the first boot
# (A3-K9).
boots=${KDAL_KUNIT_BOOTS:-0}
if [ "$boots" -gt 0 ]; then
	bad=0
	for i in $(seq 1 "$boots"); do
		timeout "$QEMU_TIMEOUT" qemu-system-aarch64 "${QEMU_MACHINE[@]}" -dtb "$OUT/kdal.dtb" \
			-kernel "$IMAGE" -initrd "$OUT/initramfs.cpio" \
			-append "console=ttyAMA0 panic=-1 rdinit=/init printk.devkmsg=on" >"$OUT/stress.raw" 2>&1 || true
		tr -d '\r' <"$OUT/stress.raw" >"$OUT/stress.log"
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
