# KUnit on a debug kernel (2026-12-25)

**[F]** observed, **[S]** read in the source, **[I]** inference, **[P]**
proposal.

**Why.** KDAL's KUnit run boots the SDK kernel, a defconfig without the
kernel's own bug detectors, so a use-after-free, a lock taken in the wrong
order, a sleep in atomic context or a leak in `kdal.ko` passes unless it
crashes. Nothing ran the module's exit path either: the module stayed
loaded until the power-off [S]. (HAVEN's records, CI-IMPROVEMENTS, item 3.)

**The change [P].**

- `scripts/ci/kunit-init.c` unloads the module after the demand report and
  the device-node check, so `kdal_core_exit` runs in every KUnit boot; on
  a kernel with kmemleak it scans before and after the unload and prints
  the result as `KDAL-LEAK|` records.
- `scripts/ci/kunit-qemu.sh` checks every boot for `rmmod ok`, and, when
  there are `KDAL-LEAK|` records, fails on an unreferenced object whose
  trace names KDAL (or, after the unload, a new object with a bare address
  where KDAL's frames were). The Oops, `BUG:`, call trace and panic check
  already catches KASAN, lockdep and atomic-sleep reports. `KDAL_QEMU_MEM`
  and `KDAL_QEMU_TIMEOUT` raise the 512 MiB and 300 s for the debug kernel.
- `scripts/ci/kernel-debug.sh` rebuilds the pinned v6.18 tree with the
  SDK's config plus KASAN (generic, inline), `PROVE_LOCKING`,
  `DEBUG_ATOMIC_SLEEP`, `DEBUG_LIST` and kmemleak (no timer scan), checks
  that olddefconfig kept them, builds `Image` and prepares the tree with
  the new kernel's symbol list.
- `.github/workflows/kunit-debug.yml` runs that once a week (Wednesdays)
  and on request; not a required check.

| Row | Check | Expected | Result |
|---|---|---|---|
| D1 | the debug build on the branch (workflow dispatched) | the five options set, `Image` built | |
| D2 | KUnit on the debug kernel, the same run | 6 suites pass; no KASAN, lockdep or sleep report; kmemleak: no KDAL object | |
| D3 | the normal KUnit job on the pull request, with the unload | passes; "unload: rmmod ok" | |
| D4 | a probe branch whose `gpu_remove` keeps its state (no `kfree`), debug workflow dispatched there | fails: kmemleak names the object as KDAL's | |
| D5 | the weekly stress workflow, which shares the boot checks, on the branch | 0 failed boots | |

If D2 finds something in the kernel itself (a report from code that is
not KDAL's), the run fails as well; that is a finding about the SDK kernel
and is recorded, not filtered.
