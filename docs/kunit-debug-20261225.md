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
| D1 | the debug build on the branch (workflow dispatched) | the five options set, `Image` built |  holds (run 51641025444): the five options checked set, "kernel-debug: 6.18.0, 3321 options set"; the build took 38 min on the 4-core runner [F] |
| D2 | KUnit on the debug kernel, the same run | 6 suites pass; no KASAN, lockdep or sleep report; kmemleak: no KDAL object |  holds (same run): six suites pass, demand E1 to E6, A1, M1, M2, "unload: rmmod ok", "kmemleak: 0 unreferenced objects, 0 KDAL's"; no Oops, BUG or call trace; the KUnit boot took 63 s [F] |
| D3 | the normal KUnit job on the pull request, with the unload | passes; "unload: rmmod ok" |  holds (run 51641025384): KUnit PASS, "unload: rmmod ok" [F] |
| D4 | a probe branch whose `gpu_remove` keeps its state (no `kfree`), debug workflow dispatched there | fails: kmemleak names the object as KDAL's |  holds on the third try (run 51656311230) [F]: "kmemleak: 1 unreferenced objects, 1 KDAL's", the 32-byte `gpu_state`, "kmemleak: FAIL", KUnit FAIL. The first two tries passed with "0 unreferenced objects": kmemleak needs two scans to report an object (the first records its contents), and the run could not tell a quiet kmemleak from an off one; /init now scans twice and reports a refused scan, and the pool is 65536 objects. The probe pull request (kdal #86) was closed unmerged |
| D5 | the weekly stress workflow, which shares the boot checks, on the branch | 0 failed boots |  holds (run 51640975718): 4 shards x 10 boots, "stress: 0 of 10 boots failed", "unload: rmmod ok" [F] |

If D2 finds something in the kernel itself (a report from code that is
not KDAL's), the run fails as well; that is a finding about the SDK kernel
and is recorded, not filtered.
