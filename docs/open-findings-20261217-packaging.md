# Open findings, 2026-12-17 (board readiness, part 3: kdal.ko on the board)

**Status:** design and expectations, written before any change.
**[F]** observed, **[I]** inference, **[P]** proposal.

## The problem (KD-07) [F]

There is no way to install `kdal.ko` on an arm64 board. The release builds
a `kdal` deb and an rpm for the compiler and the tools (`Architecture:
any`, built on x86_64), and nothing for the module. On the Orange Pi 6 Plus
the native kernel is the vendor's (6.1 or 6.6 line), so the module has to
be built on the board, against that kernel's headers. Inside HAVEN's
partition A the module is the one built for the ELMOS SDK kernel and
carried in the initramfs; that path is HAVEN's board kit and is not
changed here.

## The design [P]

- **D-a.** `scripts/release/dkms-tree.sh OUT` writes the module's source
  tree: the kbuild `Makefile`, `LICENSE`, `include/kdal/` and
  `src/{core,backends,drivers}/`; no compiler, no tests, no tools.
- **D-b.** A Debian binary package `kdal-dkms` (`Architecture: all`,
  depends on `dkms`) installs that tree in `/usr/src/kdal-<version>/` with
  a `dkms.conf` (`packaging/debian/kdal-dkms.dkms`), and `dh_dkms` adds and
  builds it for the installed kernels. `dkms.conf` calls the Makefile's
  `all` target with `KDIR` set to the kernel DKMS builds for, so a kernel
  other than the running one works.
- **D-c.** The release workflow builds it with the other debs (`-b`).
  The rpm is not changed: the board's images are Debian or Ubuntu.
- **D-d.** CI checks it on every pull request (`scripts/ci/dkms-check.sh`,
  job `dkms`): builds the package, installs it on the runner's own kernel
  (Ubuntu 24.04, x86_64), checks `dkms status` and `modinfo`, removes it.
  The Linux v6.6 arm64 job builds `kdal.ko` from the tree D-a writes, not
  from the checkout, so a file the tree leaves out fails there.

## Expectations

| # | Expectation | How it is checked |
|---|---|---|
| P1 | `dkms-tree.sh` writes only the files listed in D-a | `dkms-check.sh` lists the tree: no `compiler/`, `tests/`, `tools/` |
| P2 | `kdal-dkms_<version>-1_all.deb` holds `usr/src/kdal-<version>/dkms.conf` with the version filled in, the Makefile and the sources | `dpkg-deb -c`, `dpkg-deb -I` (Architecture: all, Depends: dkms) |
| P3 | installing it builds and installs `kdal.ko` for the runner's kernel; `dkms status` says installed; `modinfo -k` gives version 0.2.0 and the module's description | `dkms-check.sh` |
| P4 | removing it leaves no `kdal` in `dkms status` and no `/usr/src/kdal-*` | `dkms-check.sh` |
| P5 | the Linux v6.6 arm64 job builds `kdal.ko` from the tree | CI `module-6-6` |
| P6 | a full build (`-b`) still gives `kdal` and `kdal-dev`, and `kdal-dkms` is the only new package; `kdal` still holds `kdalc` and `kdality` | `dkms-check.sh` |

Unknown before the run: whether kdal.ko builds against the runner's x86_64
kernel (6.8 or later, Azure). Nothing in the module is arm64-only [I, read
from `src/`]; if it fails, the failure is recorded and the check moves to
building against the ELMOS SDK kernel tree, which is arm64.

## Results (pull request #68)

| # | Result |
|---|---|
| P1 | holds: 30 files, only `Makefile`, `LICENSE`, `include/kdal/` and `src/{core,backends,drivers}/` (CI and locally) [F] |
| P2 | holds: `kdal-dkms_0.2.0-1_all.deb`, `Architecture: all`, `Depends: dkms (>= 2.1.0.0)`, `dkms.conf` with `PACKAGE_VERSION="0.2.0"`, the Makefile and the sources [F] |
| P3 | holds: DKMS built and installed kdal.ko for the runner's kernel, `7.0.0-1020-azure` (x86_64): `dkms status` "installed", `modinfo` version 0.2.0 and "Kernel Device Abstraction Layer" [F]. Locally DKMS also built it for an Ubuntu `6.8.0-155-generic` kernel (x86_64) [F]. The open question is answered: nothing in the module stops an x86_64 build |
| P4 | holds: after removal `dkms status` lists nothing and `/usr/src/kdal-*` is gone [F] |
| P5 | holds: the Linux v6.6 arm64 job builds kdal.ko from the tree (also locally from the package's own files: 468368 bytes) [F] |
| P6 | holds: `kdal`, `kdal-dev` and `kdal-dkms`; `kdal` still holds `kdalc` and `kdality` [F] |

On the board itself the check is still to do: `apt install ./kdal-dkms_*.deb`
with the vendor kernel's headers installed, then `modprobe kdal` and the
demand report (HAVEN's board kit, after first light).
