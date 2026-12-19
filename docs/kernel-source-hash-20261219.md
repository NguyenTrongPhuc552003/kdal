# The kernel source KDAL's CI downloads is checked (XC-9, 2026-12-19)

**[F]** observed, **[P]** proposal.

**The problem [F].** `scripts/ci/kernel-prepare.sh` checks the SDK's files
(`SHA256SUMS`) but pipes the Linux source tarball from kernel.org straight
into `tar`, unchecked, and names 6.18 in three places without checking it
against the kernel it prepares. HAVEN runs this script for its Linux
partition (`.github/actions/linux-partition`).

**The change [P].** The script pins the tarball's SHA-256, the value
ELMOS's SDK build checks (`sdk/versions.env`, `LINUX_SHA256`, from
kernel.org's `sha256sums.asc`), downloads to a file, checks it, and only
then unpacks. The SDK's `kernel.release` must start with that version,
else the script stops before downloading. `KDAL_CI_KERNEL_SRC` (another
URL) needs `KDAL_CI_KERNEL_SRC_SHA256` with it.

| Row | Check | Expected | Result |
|---|---|---|---|
| Y1 | a tarball with another hash (`file://`, local) | refused before `tar`, no `linux-6.18/` written | holds: "SHA-256 differs from the pin", exit 1, no source tree [F] |
| Y2 | a `kernel.release` of another version | refused before the download | holds: "kernel.release 6.12.0 is not Linux 6.18", exit 1 [F] |
| Y3 | CI (KUnit job, v6.6 build, DKMS) | passes; the source checks out | holds: every job passes; the KUnit job downloads the tarball (no cache) and the script stops on a mismatch, so the pin matches kernel.org's file (the "OK" line itself is cut by the action's `tail -2`) [F] |
