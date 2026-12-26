#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# check_boot (scripts/ci/kunit-checks.sh) on made-up console logs: the
# verdicts that the independent review R4 found missing (R4-3, R4-4, R4-8,
# docs/r4-kdal-20261226.md). No QEMU; each case looks for one verdict line.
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
    d = {"description": desc, "region": region, "pages-count": pages, "attributes": "0x3"}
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
json.dump({"format": "kdal-demand/2", "device-regions": regs}, open(sys.argv[2], "w"))
PY
good_log() { # a log whose demand report is the one above
	echo "[    1.000000] KDAL-DEMAND| KDAL-DEMAND-BEGIN"
	sed 's/^/[    1.000001] KDAL-DEMAND| /' "$work/report.json"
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

[ "$bad" -eq 0 ] && echo "kunit checks: every case holds" || { echo "kunit checks: FAIL"; exit 1; }
