#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check_boot (scripts/ci/kunit-checks.sh) on made-up console logs: the
# verdicts that the independent review R4 found missing (R4-3, R4-4, R4-8,
# docs/r4-kdal-20261226.md) and those of the audit K5 (K5-1, K5-5, K5-6,
# K5-8 to K5-10, docs/a5-kdal-20261229.md). No QEMU; each case looks for
# one verdict line.
# Usage: scripts/ci/test-kunit-checks.sh   (exit 0 if every case holds)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SUITES="kdal-registry"
# shellcheck source=scripts/ci/kunit-checks.sh
. "$ROOT/scripts/ci/kunit-checks.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
bad=0

# a demand report that passes E1 to E6, as KDAL-DEMAND lines
python3 - "$ROOT/scripts/ci/qemu-test-device.json" "$work/report.json" <<'PY'
import json, sys
t = json.load(open(sys.argv[1]))
def r(desc, base=None, pages=0, irqs=None, region=0, **kw):
    d = {"description": desc, "node": kw.pop("node", "/" + desc), "region": region,
         "pages-count": pages, "attributes": "0x3"}
    if base is not None:
        d["base-address"] = base
    if irqs is not None:
        d["interrupts"] = [{"id": i} for i in irqs]
    d.update(kw)
    return d
regs = [r("pl011@9000000", "0x9000000", 1, [33]), r("pl031@9010000", "0x9010000", 1, [34]),
        r(t["over"], t["base"], 1, [t["intid"]]), r(t["node"], t["base"], 1, [t["intid"]]),
        r("intc@8000000", "0x8000000", 16, []), r("intc@8000000", "0x8010000", 16, region=1),
        r("flash@0", "0x0", 16384), r("flash@0", "0x4000000", 16384, region=1),
        r("pcie@10000000", "0x4010000000", 65536, []), r("timer", None, 0, [29, 30, 27, 26]),
        r("pmu", None, 0, [23])]
regs += [r("virtio_mmio@a%06x" % (0x3e00 - 0x200 * i), "0xa003000" if i == 0 else "0xa%06x" % ((0x3e00 - 0x200 * i) & ~0xfff), 1, [79 - i]) for i in range(32)]
regs += [r("kdal-multi@c100000", "0xc100000", 1, list(range(132, 138)), **{"smmu-id": 0, "stream-ids": [8, 9], "smmu-node": "/kdal-iommu@c120000"}),
         r("kdal-multi@c100000", "0xc110000", 2, region=1),
         r("kdal-multi@c100000", None, 0, region=2, **{"smmu-id": 1, "stream-ids": [5]})]
# the rest of the CI tree's regions (E7 to E9, docs/a5-kdal-20261229.md)
regs += [r("fw-cfg@9020000", "0x9020000", 1), r("v2m@8020000", "0x8020000", 1, node="/intc@8000000/v2m@8020000"),
         r("kdal-iommu@c120000", "0xc120000", 1), r("kdal-iommu@c130000", "0xc130000", 1),
         r("kdal-iommu@c1a0000", "0xc1a0000", 1),
         r("dup@0", "0xc160000", 1, node="/kdal-bus-a/dup@0"), r("dup@0", "0xc170000", 1, node="/kdal-bus-b/dup@0"),
         r("a-name-longer-than-kdal-keeps@1000", "0xc161000", 1, node="/kdal-bus-a/a-name-longer-than-kdal-keeps@1000"),
         r("kdal-irqs@c190000", "0xc190000", 1, [139], **{"other-interrupts": 2}),
         r("kdal-mcell@c1b0000", "0xc1b0000", 1, **{"smmu-id": 0, "smmu-node": "/kdal-iommu@c120000",
                                                    "stream-ids": [7], "other-iommus": 1})]
json.dump({"format": "kdal-demand/2", "device-regions": regs}, open(sys.argv[2], "w"))
# K5-6 and K5-9 variants: a region left out; PPI 20 and SPI 990 read as INTIDs
json.dump({"format": "kdal-demand/2", "device-regions": regs[:-3] + regs[-2:]}, open(sys.argv[2] + ".short", "w"))
regs[-2]["interrupts"] = [{"id": 36}, {"id": 1022}, {"id": 139}]
del regs[-2]["other-interrupts"]
json.dump({"format": "kdal-demand/2", "device-regions": regs}, open(sys.argv[2] + ".intid", "w"))
PY
good_log() { # a log whose demand report is the one above (or report.json$1)
	echo "[    1.000000] KDAL-DEMAND| KDAL-DEMAND-BEGIN"
	sed 's/^/[    1.000001] KDAL-DEMAND| /' "$work/report.json${1:-}"
	echo
	echo "[    1.000002] KDAL-DEMAND| KDAL-DEMAND-END"
	echo "KDAL-CI: insmod ok"
}
# expect NAME LOG JSON PATTERN: check_boot's output holds PATTERN
expect() {
	local out
	# shellcheck disable=SC2034 # check_boot reads and sets it
	fail=0
	out=$(check_boot "$2" "$3" 2>&1 || true)
	if grep -qE "$4" <<<"$out"; then
		echo "ok   $1"
	else
		echo "FAIL $1: no line matching '$4'"
		grep -E "demand|kmemleak|report" <<<"$out" | sed 's/^/     /' || true
		bad=1
	fi
}

# R4-3: the report of this boot is broken; a good report from the boot
# before is still in the JSON file
good_log >"$work/boot1.log"
expect "control: a good report passes E1 to E6" "$work/boot1.log" "$work/stress.json" "demand: E1 to E6 hold"
{ echo "KDAL-CI: insmod ok"; echo "[    1.000001] KDAL-DEMAND| {\"format\": \"kdal-demand/2\", \"device-re"; } >"$work/boot2.log"
expect "R4-3: a broken report fails, whatever the file holds" "$work/boot2.log" "$work/stress.json" "demand: FAIL"
echo "KDAL-CI: insmod ok" >"$work/boot3.log"
expect "R4-3: no report fails" "$work/boot3.log" "$work/stress.json" "demand: FAIL"

# R4-4: the init program cut a line at its record size
{ good_log; echo "KDAL-CI: report line too long"; } >"$work/cut.log"
expect "R4-4: a line cut by the init program fails" "$work/cut.log" "$work/cut.json" "demand: FAIL \(truncated"
{ good_log; echo "KDAL-CI: demand truncated"; } >"$work/cut2.log"
expect "control: a truncated report fails" "$work/cut2.log" "$work/cut2.json" "demand: FAIL \(truncated"

# R4-8: on a kernel with kmemleak, a run without a scan fails
{ good_log; echo "[    0.500000] kmemleak: Kernel memory leak detector initialized (mem pool available: 65536)"; } >"$work/noscan.log"
expect "R4-8: kmemleak present, no scan" "$work/noscan.log" "$work/n.json" "kmemleak: FAIL \(no scan"
{ good_log; echo "KDAL-CI: no kmemleak"; } >"$work/nokml.log"
KDAL_KUNIT_KMEMLEAK=1 expect "R4-8: the debug job, no kmemleak" "$work/nokml.log" "$work/m.json" "kmemleak: FAIL \(no scan"
{ good_log; echo "KDAL-CI: kmemleak scan ok"; echo "KDAL-CI: kmemleak scan ok"; echo "KDAL-CI: kmemleak report truncated"; } >"$work/kcut.log"
expect "R4-8: a cut kmemleak report fails" "$work/kcut.log" "$work/k.json" "kmemleak: FAIL \(report truncated"
{ good_log; echo "KDAL-CI: cannot read kmemleak"; } >"$work/kread.log"
expect "R4-8: an unreadable kmemleak report fails" "$work/kread.log" "$work/r.json" "kmemleak: FAIL \(cannot read"
{ good_log; echo "[    0.500000] kmemleak: Kernel memory leak detector initialized (mem pool available: 65536)"; echo "KDAL-CI: kmemleak scan ok"; echo "KDAL-CI: kmemleak scan ok"; } >"$work/scanned.log"
expect "control: kmemleak scanned twice passes its check" "$work/scanned.log" "$work/s.json" "kmemleak: scanned"

# expect_not NAME LOG JSON PATTERN: check_boot's output has no PATTERN
expect_not() {
	local out
	# shellcheck disable=SC2034 # check_boot reads and sets it
	fail=0
	out=$(check_boot "$2" "$3" 2>&1 || true)
	if grep -qE "$4" <<<"$out"; then
		echo "FAIL $1: a line matches '$4'"
		grep -E "$4" <<<"$out" | sed 's/^/     /'
		bad=1
	else
		echo "ok   $1"
	fi
}

# K5-6 (docs/a5-kdal-20261229.md): every case of a suite ran, none skipped,
# as many as its source has (kdal-registry: tests/kunit/test_registry.c)
want=$(grep -o 'KUNIT_CASE[A-Z_]*(' "$ROOT/tests/kunit/test_registry.c" | wc -l | tr -d ' ')
suite() { # suite TOTALS: a log with the kdal-registry suite's totals
	good_log
	echo "    # Subtest: kdal-registry"
	echo "# Totals: $1"
}
suite "pass:$want fail:0 skip:0 total:$want" >"$work/suite.log"
expect "control: every case passed" "$work/suite.log" "$work/s1.json" "^kdal-registry: pass:$want fail:0 skip:0 total:$want$"
expect_not "control: every case passed, no FAIL" "$work/suite.log" "$work/s1.json" "kdal-registry: FAIL"
suite "pass:0 fail:0 skip:$want total:$want" >"$work/skip.log"
expect "K5-6: an all-skipped suite fails" "$work/skip.log" "$work/s2.json" "kdal-registry: FAIL \(expected pass:$want"
suite "pass:$((want - 1)) fail:0 skip:1 total:$want" >"$work/skip1.log"
expect "K5-6: one skipped case fails" "$work/skip1.log" "$work/s3.json" "kdal-registry: FAIL"
suite "pass:$((want - 1)) fail:0 skip:0 total:$((want - 1))" >"$work/few.log"
expect "K5-6: a case that did not run fails" "$work/few.log" "$work/s4.json" "kdal-registry: FAIL"

# K5-6, K5-9: exactly the regions of the CI tree; out-of-range interrupts
# are not INTIDs
expect "control: the full report passes E7 to E9" "$work/boot1.log" "$work/e7.json" "demand: E7 to E9 hold \(56 regions"
good_log .short >"$work/short.log"
expect "K5-6: a region missing fails" "$work/short.log" "$work/e7s.json" "demand: FAIL \(E7: 55 regions, 56 expected; missing \[\('/kdal-bus-a/a-name"
good_log .intid >"$work/intid.log"
expect "K5-9: PPI 20 and SPI 990 as INTIDs fail" "$work/intid.log" "$work/e8.json" "demand: FAIL \(E7 to E9"

# K5-1: /dev/kmsg kept its rate limit
{ good_log; echo "KDAL-CI: devkmsg ratelimited"; } >"$work/rl.log"
expect "K5-1: a ratelimited /dev/kmsg fails" "$work/rl.log" "$work/rl.json" "demand: FAIL \(devkmsg ratelimited"
expect_not "control: no ratelimit line, no K5-1 failure" "$work/boot1.log" "$work/rl0.json" "devkmsg ratelimited"

# K5-5, K5-10: the device list
devlist() { # devlist NAME...: KDAL-DEV records
	for d in "$@"; do echo "[    1.000003] KDAL-DEV| $d class=0 power=0 driver=(none)"; done
}
long="r-than-kdal-keeps@1000~e48c2398"
{ good_log; devlist kdal-gpio@9030000 kdal-bus-a/dup@0 "$long" kdal-bus-b/dup@0 uart0; } >"$work/dev.log"
expect "control: the device list passes" "$work/dev.log" "$work/d1.json" "devices: K5-5 and K5-10 hold \(5 devices"
{ good_log; devlist kdal-gpio@9030000 dev@c158000 kdal-bus-a/dup@0 "$long" kdal-bus-b/dup@0; } >"$work/off.log"
expect "K5-5: a device under a disabled bus fails" "$work/off.log" "$work/d2.json" "devices: FAIL \(K5-5"
{ good_log; devlist kdal-gpio@9030000 dup@0 "$long"; echo "kdal: DT node dup@0 - register failed (-17)"; } >"$work/dup.log"
expect "K5-10: one dup@0 under the node name fails" "$work/dup.log" "$work/d3.json" "devices: FAIL \(K5-10: not both"
{ good_log; devlist kdal-gpio@9030000 kdal-bus-a/dup@0 kdal-bus-b/dup@0 a-name-longer-than-kdal-keeps@1; } >"$work/cut.log"
expect "K5-10: a long path cut to 31 characters fails" "$work/cut.log" "$work/d4.json" "devices: FAIL \(K5-10: the long path"
{ good_log; } >"$work/nodev.log"
expect "control: no device list fails" "$work/nodev.log" "$work/d5.json" "devices: FAIL \(no kdal-gpio"

# K5-8: debugfs comes up after /dev/kdal, which comes after the drivers
order() { # order LINE...: the init lines, in this order
	good_log
	for l in "$@"; do echo "[    0.900000] kdal: $l"; done
}
order "gpu driver registered" "/dev/kdal registered" "debugfs mounted at /sys/kernel/debug/kdal" >"$work/o1.log"
expect "control: debugfs last" "$work/o1.log" "$work/o1.json" "init order: K5-8 holds"
order "debugfs mounted at /sys/kernel/debug/kdal" "gpu driver registered" "/dev/kdal registered" >"$work/o2.log"
expect "K5-8: debugfs first fails" "$work/o2.log" "$work/o2.json" "init order: FAIL \(K5-8"
order "gpu driver registered" "/dev/kdal registered" >"$work/o3.log"
expect "K5-8: no debugfs line fails" "$work/o3.log" "$work/o3.json" "init order: FAIL \(K5-8"

[ "$bad" -eq 0 ] && echo "kunit checks: every case holds" || { echo "kunit checks: FAIL"; exit 1; }
