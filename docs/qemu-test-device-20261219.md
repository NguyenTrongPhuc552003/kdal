# One copy of KDAL's QEMU test device (XC-18, 2026-12-19)

**[F]** observed, **[P]** proposal.

**The problem [F].** KDAL's test device on QEMU virt (a `kdal,device`
node over the PL061 GPIO: MMIO 0x9030000, size 0x1000, SPI 7 = INTID 39)
is typed by hand in KDAL's `scripts/ci/kunit-qemu.sh` (the node and its
E1 check) and in ELMOS's `.github/workflows/demo-release.yml` (four
`fdtput` lines for the demo's `virt-kdal.dtb`). HAVEN's
`tools/campaign/linux2.py` names it too, but as the expected findings of
its baseline, an independent oracle that should stay typed.

**The change [P].** `scripts/ci/qemu-test-device.json` holds the device;
`kunit-qemu.sh` builds the node and the E1 row from it, and ELMOS's demo
release reads it from the KDAL checkout it already makes (at HAVEN's KDAL
pin).

| Row | Check | Expected | Result |
|---|---|---|---|
| Q1 | `kunit-qemu.sh`'s device tree before and after (QEMU 8.2.2 virt dump) | the same `kdal.dtb` source text | holds: identical text [F, local] |
| Q2 | CI: KUnit in QEMU | 6 suites, 42 cases pass; the demand rows E1 to E8 pass | holds: run 50512259983, 6 suites and 42 cases pass, "demand: E1 to E6 hold (50 regions)" (E7 is the `kdal-demand` suite, 3 of 3; E8 the report format the same step asserts) [F] |
