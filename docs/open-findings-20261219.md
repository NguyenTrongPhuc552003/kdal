# Open findings, 2026-12-19 (the device node's access, KD-09)

**Status:** design and expectations, written before any change.
**[F]** observed, **[I]** inference, **[P]** proposal.

## The problem [F]

`src/core/chardev.c` registers `/dev/kdal` with `.mode = 0666`: any user
can select a device, change its power state and read or write it. Its
ioctl handler passes every command it does not know to the selected
driver's `ioctl`, whatever its type, so a driver sees command numbers
that are not KDAL's. Today no example driver handles a command of its own
(each handles `KDAL_IOCTL_GET_INFO`, which the core answers first, and
returns `-ENOTTY` otherwise), so nothing uses the forwarding yet [F, read].
On the board, partition A's Linux is the only user, and as root [I].

## The change [P]

- `/dev/kdal` is `0600`: root only. A board that wants a group can add a
  udev rule.
- Only commands of KDAL's ioctl type (`'K'`, `KDAL_IOCTL_MAGIC`) reach a
  driver; any other is `-ENOTTY` at the core
  (`kdal_ioctl_forwardable()`).
- The CI init program mounts devtmpfs once the demand is printed and
  prints the node's mode; `kunit-qemu.sh` checks it.

## Expectations

| # | Expectation | How it is checked |
|---|---|---|
| A1 | `/dev/kdal` is `crw-------` (mode 020600) in the KUnit boot | `KDAL-CI: /dev/kdal mode 020600` in the log, checked by `kunit-qemu.sh` |
| A2 | `kdal_ioctl_forwardable()`: a `'K'` command yes; `TCGETS` and `_IO('X', 1)` no | KUnit `kdal-core`, new case |
| A3 | every suite passes; the demand checks (E1 to E8 of 2026-12-17) unchanged; the module still builds on v6.6 | CI |

Before the change the mode would read `020666` [I, from the code]; no run
of the old code printed it, since the print is new.

## Results (pull request #70)

| # | Result |
|---|---|
| A1 | holds: `KDAL-CI: /dev/kdal mode 020600` in the KUnit boot (the console line shares its line with a kernel log record, as console and kmsg interleave; `kunit-qemu.sh` found it) [F] |
| A2 | holds: `kdal-core` pass 11 of 11 with `test_ioctl_forwardable` (was 10) [F] |
| A3 | holds: every suite passes (registry 9, event 6, core 11, driver 8, accel 5, demand 3); E1 to E6 hold (50 regions); the v6.6 build passes; the DKMS check passes [F] |
