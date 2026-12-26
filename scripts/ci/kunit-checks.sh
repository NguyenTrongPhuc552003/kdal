# SPDX-License-Identifier: GPL-2.0-only
# shellcheck shell=bash disable=SC2034 # fail is check_boot's result: the caller reads it
# check_boot for scripts/ci/kunit-qemu.sh, in its own file so that
# scripts/ci/test-kunit-checks.sh can run it on made-up logs (R4-3, R4-4,
# R4-8, docs/r4-kdal-20261226.md). Sourced, not run: it needs ROOT and
# SUITES from the caller.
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
	# the report's own lines, tagged (scripts/ci/demand-extract.py). The
	# file goes first: a boot whose report does not parse must not be
	# checked against the previous boot's file (R4-3)
	rm -f "$json"
	if ! python3 "$ROOT/scripts/ci/demand-extract.py" "$log" "$json"; then
		echo "demand: FAIL (no report that parses in $log)"
		fail=1
	elif python3 - "$json" "$ROOT/scripts/ci/qemu-test-device.json" <<'PY'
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
	# a report cut by the init program's buffer or a line by its record
	# size (KD-06; the second message changed name in kdal #84, R4-4)
	if grep -qE "KDAL-CI: (demand truncated|report line too long)" "$log"; then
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
	# a kernel with kmemleak, or the debug job (KDAL_KUNIT_KMEMLEAK=1),
	# must show both scans; a report cut or not read is no result (R4-8)
	scans=$(grep -c "KDAL-CI: kmemleak scan ok" "$log" || true)
	if [ "${KDAL_KUNIT_KMEMLEAK:-0}" = 1 ] || grep -q "kmemleak: Kernel memory leak detector initialized" "$log"; then
		if [ "$scans" -ge 2 ]; then
			echo "kmemleak: scanned ($scans scans)"
		else
			echo "kmemleak: FAIL (no scan: $scans of 2 'scan ok' lines)"
			fail=1
		fi
	fi
	if grep -q "KDAL-CI: kmemleak report truncated" "$log"; then
		echo "kmemleak: FAIL (report truncated at the init program's buffer)"
		fail=1
	fi
	if grep -q "KDAL-CI: cannot read kmemleak" "$log"; then
		echo "kmemleak: FAIL (cannot read the kmemleak report)"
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
