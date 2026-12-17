# Open findings, 2026-12-13 (board readiness, part 1)

**Status:** findings and expectations, written before any change (owner,
2026-12-13: stabilize the ecosystem before the board arrives). Found by
an independent read-only review of KDAL. The full list, with the items
left for later, is in the owner's records (`STABILIZATION.md`, KD-01 to
KD-12). **[F]** observed, **[I]** inference, **[P]** proposal.

This part fixes the findings that are small and need no design decision.
The demand scan model (KD-02), the lossy report (KD-06), packaging for the
board (KD-07), the device node's permissions (KD-09) and the optional QEMU
backend (KD-11) come later.

## B1. kdal.ko does not build before Linux 6.13 (KD-01) [F]

`Makefile` adds `-I$(PWD)/include`. Before 6.13 Kbuild reads the Makefile
again from the kernel's directory, so the flag names the kernel's own
`include/`, and `src/core/module.c` stops at `kdal/core/kdal.h`. Reproduced
against Linux v6.6 (arm64 defconfig, `modules_prepare`). The CIX vendor
kernels are 6.1 and 6.6. `scripts/env/kernel.sh` also names a make target
`module` that does not exist.

**Proposal [P]:** `-I$(src)/include`, as the kernel's own documentation
writes it; the hint names `modules`; a CI job builds kdal.ko against
Linux v6.6 (commit `ffc25326`, build only).

## B2. dt-gen's overlay is never picked up by kdal.ko (KD-03) [F]

`kdality dt-gen` writes `compatible = "kdal,<Name>"` (or the `.kdh`'s own
string); kdal.ko scans only `"kdal,device"`. `dtgen-check.sh` asserts the
single string.

**Proposal [P]:** dt-gen writes the specific string first and
`"kdal,device"` second; the check asserts both.

## B3. Disabled device-tree nodes are scanned and reported (KD-05) [F]

`for_each_compatible_node` ignores `status`. **Proposal [P]:** skip nodes
that `of_device_is_available()` rejects.

## B4. Interrupts are translated as if every parent were a GIC (KD-04) [F]

The demand turns `<type number flags>` into `number + 32` or `+ 16`
whatever the parent controller is, maps the GICv3 extended ranges wrongly,
and skips `of_node_put` on the `continue` path.

**Proposal [P]:** count only interrupts whose parent is an Arm GIC
(`arm,gic-v3`, `arm,gic-400`, `arm,cortex-a15-gic`); types 0 (SPI, +32),
1 (PPI, +16), 2 (extended SPI, +4096) and 3 (extended PPI, +1056); any
other is left out with a warning naming the node; the node reference is
released on every path.

## B5. A failed device-tree scan leaks what it registered (KD-10) [F]

`kdal_core_init` jumps past `kdal_devicetree_cleanup()` when the scan
fails part-way. **Proposal [P]:** the scan cleans up after itself before
returning an error.

## B6. dt-gen accepts any `--irq` (KD-12, part) [F]

`--irq` is the GIC SPI number (INTID minus 32) but accepts up to `INT_MAX`.
**Proposal [P]:** accept 0 to 987 and say "SPI number" in the help and the
error. The cell declarations are left for the demand work.

## B7. CI does not fail on a kernel Oops or warning (KD-08, part) [F]

`kunit-qemu.sh` prints `Oops|BUG:` lines with `|| true`. **Proposal [P]:**
the job fails when the console holds `Oops`, `BUG:`, `Call trace:` or
`Kernel panic`. Unloading and reloading the module in the init program is
left out here: HAVEN's Linux partition runs the same init, and its markers
would change.

## B8. KDAL's SDK pin is a tag, and not the build HAVEN boots (XC-1, XC-10) [F]

The kernel-tree action pulls `elmos-sdk:linux-6.18-4` by tag; HAVEN boots
`linux-6.18-5` by digest. `kernel-prepare.sh` falls back to a Codeberg
copy that no longer exists.

**Proposal [P]:** pull `linux-6.18-5` by HAVEN's digest
(`sha256:cea68ea3…`) and check that its manifest names run 5; drop the
Codeberg fallback. SDK runs 3 to 5 built byte-identical kernels (HAVEN's
records), so KUnit results should not change [I].

## Expectations

| Row | Check | Expected |
| - | - | - |
| X1 | the new v6.6 build job on this branch before B1's fix | fails at `kdal/core/kdal.h` (the review's reproduction) |
| X2 | the same job after B1 | passes; no new warning in KDAL's files |
| X3 | `dtgen-check.sh` after B2 | passes, asserting `"<specific>", "kdal,device"` |
| X4 | KUnit in QEMU (v6.18) after B3 to B5 and B8 | the same test totals as `main`, all passing; no Oops, BUG, call trace or panic (B7 now fails on them) |
| X5 | `kdality dt-gen --irq 988` and `--irq 2000` | exit 1, "invalid value for '--irq'"; `--irq 0` and `--irq 987` accepted |
| X6 | every other CI job | as on `main` |

## Results (pull request #66)

| Row | Result |
| - | - |
| X1 | holds: the same v6.6 build of `main` stops at `kdal/core/kdal.h` in every file (run in the review's scratch tree, arm64 defconfig, GCC 13.3) [F] |
| X2 | holds: the v6.6 job passes in CI; locally `kdal.ko` links with only the known format-attribute hint on `put()` (W=1) [F] |
| X3 | holds: `dtgen-check.sh` passes, both overlays carry `"<specific>", "kdal,device"` [F] |
| X4 | holds: KUnit in QEMU passes on the digest-pinned SDK run 5 (`kdal-demand: pass:2`, the pl061 demand MMIO 0x9030000 and INTID 39); no Oops, BUG, call trace or panic [F] |
| X5 | holds: `--irq 0` and `987` accepted, `988` and `2000` refused with the message [F] |
| X6 | holds: quality gate, smoke tests and end-to-end suites pass [F] |
