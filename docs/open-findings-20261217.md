# Open findings, 2026-12-17 (board readiness, part 2: the demand model)

**Status:** design and expectations, written before any change. The owner
decided on 2026-12-17 (records, `STABILIZATION.md`, decision O1) that KDAL
reports the demand of every enabled device-tree node, not only of
`kdal,device` nodes. **[F]** observed, **[I]** inference, **[P]** proposal.

## The problem

**KD-02 [F].** The demand report (`/sys/kernel/debug/kdal/demand`) lists
only devices KDAL registered, and the device-tree backend registers only
nodes compatible with `"kdal,device"`. The board's device tree (Linux v7.3,
CIX P1) has none, so on the board the report is empty and HAVEN's demand
check (M5) passes for the wrong reason: nothing is asked.

**KD-06 [F].** What is reported is lossy:

- only the first `reg` entry of a node;
- at most 4 interrupts and 4 StreamIDs per device;
- `smmu-id` is always 0, whichever SMMU the `iommus` phandle names;
- debugfs formats into a fixed 8 KiB buffer and the CI init program reads
  at most 8 KiB: a longer report is cut without any sign.

## The design [P]

**D-a. What is reported.** Every device-tree node that is enabled (it and
every ancestor pass `of_device_is_available()`) and that has at least one
`reg` entry the kernel can translate to a CPU address, a GIC interrupt or
an `iommus` entry. Left out: the root, RAM (`device_type = "memory"`), the
subtrees of `/cpus` and `/reserved-memory`, nodes whose `reg` does not
translate (children of I2C or SPI buses, for example). Devices registered
with a `struct kdal_demand` by other code are still reported as before.
The device-tree backend no longer attaches a demand to the `kdal,device`
nodes it registers: those nodes are reported by the device-tree walk, once.

**D-b. Every `reg` entry.** One FF-A device region per `reg` entry, in
order. The first carries the node's interrupts and StreamIDs; the others
carry `"region": N`. Each region has `"description"` (the node's name with
its unit address, as before) and `"node"` (the full path).

**D-c. Interrupts.** Every interrupt whose parent is an Arm GIC, with no
upper limit, translated as in part 1 (B4). The GIC's own interrupts (its
maintenance interrupt) are left out: they belong to whoever runs at EL2,
never to a partition. Interrupts with another parent are counted in
`"other-interrupts"`.

**D-d. StreamIDs.** `smmu-id` is the index of the IOMMU node among the
nodes that have `#iommu-cells`, in tree order; `"smmu-node"` names it.
StreamIDs behind a second IOMMU go into an extra region with
`"pages-count": 0`, so each region names one SMMU, as the FF-A binding
does.

**D-e. No silent truncation.** `kdal_demand_format()` follows `snprintf()`:
it returns the length of the whole report even when the buffer is too
short (`kdal_demand_format(NULL, 0)` measures). debugfs sizes its buffer
from that. The CI init program reads up to 64 KiB, says
`KDAL-CI: demand truncated` when the report fills it and
`KDAL-CI: demand line too long` when a line does not fit one kernel log
record; `kunit-qemu.sh` fails on either.

**D-f. Format.** `"kdal-demand/2"`. HAVEN's `demand_check.py` accepts
`kdal-demand/*` and reads `description`, `base-address`, `pages-count`,
`attributes`, `interrupts`, `stream-ids`; the new keys are ignored there
[I, read from HAVEN `tools/readback/demand_check.py` at `e03e4fb`].

Known gaps, left out on purpose: PCIe host bridge windows (`ranges`) and
`iommu-map` are not reported (the BARs behind a bridge are not in `reg`);
`dma-ranges` is not reported. On the board these matter only for PCIe
devices given to a partition, which R1 does not do.

## Expectations

The KUnit job (`scripts/ci/kunit-qemu.sh`) boots QEMU `virt` (cortex-a72,
GICv2 `arm,cortex-a15-gic`, the tree dumped by QEMU 8.2.2 and read before
this record). The job adds test nodes to it: `kdal-multi@c100000`
(compatible `"kdal,test"`, two `reg` entries 0xc100000+0x1000 and
0xc110000+0x2000, SPIs 100 to 105, `iommus` = two StreamIDs 8 and 9 on
`kdal-iommu@c120000` and StreamID 5 on `kdal-iommu@c130000`), the two
IOMMU nodes (`#iommu-cells = <1>`), `kdal-off@c140000` (disabled) and a
disabled bus `kdal-offbus` with an enabled child `child@c150000`.

| # | Expectation | How it is checked |
|---|---|---|
| E1 | `pl011@9000000`: 0x9000000, 1 page, INTID 33; `pl031@9010000`: 0x9010000, INTID 34; `pl061@9030000` and `kdal-gpio@9030000`: 0x9030000, INTID 39 | kunit-qemu.sh |
| E2 | `intc@8000000` gives two regions, 0x8000000 and 0x8010000, 16 pages each, no interrupts; `flash@0` two regions of 16384 pages; `pcie@10000000` 0x4010000000, 65536 pages | kunit-qemu.sh |
| E3 | `timer`: no MMIO, INTIDs 29, 30, 27, 26 in that order; `pmu`: INTID 23 | kunit-qemu.sh |
| E4 | 32 `virtio_mmio` regions, INTIDs 48 to 79; `virtio_mmio@a003e00` reported from 0xa003000, 1 page | kunit-qemu.sh |
| E5 | Not reported: `memory@40000000`, `cpu@0`, `cpu@1`, `psci`, `chosen`, `platform-bus@c000000`, `gpio-keys`, `apb-pclk`, `kdal-off@c140000`, `child@c150000` | kunit-qemu.sh |
| E6 | `kdal-multi@c100000`: region 0 0xc100000 1 page with INTIDs 132 to 137 (six, past the old cap of 4), `smmu-id` 0 and StreamIDs [8, 9]; region 1 0xc110000 2 pages; an extra region with 0 pages, `smmu-id` 1, StreamIDs [5] | kunit-qemu.sh |
| E7 | `kdal_demand_format()` into 16 bytes returns the whole length (more than 15), leaves 15 characters and a NUL; `(NULL, 0)` returns the same length; the KUnit run reports no `memory` or `/cpus` node | KUnit `kdal-demand`, 3 cases |
| E8 | The report is valid JSON with `"format": "kdal-demand/2"`, no `KDAL-CI: demand` line, no Oops; every suite passes | kunit-qemu.sh |
| E9 | kdal.ko still builds against Linux v6.6 (the CIX vendor kernel line) | CI `module-6-6` |
| E10 | HAVEN is not affected until its pin moves: its pin stays at `eb5b89d`; at the move the M5 baseline changes (the GIC regions, the UART and the timer appear) and is reviewed then | HAVEN, next pin move |

Code is expected to grow by about 200 lines in `src/core/demand.c` and to
shrink by about 60 in the device-tree backend.

## Results (pull request #67)

CI on the pull request: the KUnit job (Linux 6.18, the ELMOS SDK kernel of
run 5) and the Linux v6.6 build. **[F]** unless marked.

| # | Result |
|---|---|
| E1 | holds: the four regions with their base, 1 page and INTIDs 33, 34, 39, 39 |
| E2 | holds: `intc@8000000` two regions of 16 pages and no interrupts; `flash@0` two of 16384; `pcie@10000000` 0x4010000000, 65536 pages |
| E3 | holds: `timer` with no MMIO and INTIDs 29, 30, 27, 26 in that order; `pmu` INTID 23 |
| E4 | holds: 32 `virtio_mmio` regions, INTIDs 48 to 79; `virtio_mmio@a003e00` from 0xa003000, 1 page |
| E5 | holds: none of the ten nodes is reported |
| E6 | holds: region 0 with six INTIDs 132 to 137, `smmu-id` 0, StreamIDs [8, 9], `smmu-node` `/kdal-iommu@c120000`; region 1 0xc110000, 2 pages; region 2 with 0 pages, `smmu-id` 1, StreamIDs [5] |
| E7 | holds: `kdal-demand` pass 3 of 3, none skipped (the device-tree case ran) |
| E8 | holds: format `kdal-demand/2`, valid JSON, 50 regions (the 45 of QEMU's tree with the GPIO node, and 5 from the test nodes, as counted from the tree before the run); no `KDAL-CI: demand` line; no Oops, BUG, call trace or panic; every suite passes (registry 9, event 6, core 10, driver 8, accel 5, demand 3) |
| E9 | holds: kdal.ko builds against Linux v6.6 (also locally, with W=1: no warning once `put()` carries the printf attribute) |
| E10 | open: HAVEN's pin stays at `eb5b89d` until its next move |
