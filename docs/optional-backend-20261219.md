# The QEMU backend and the example drivers can be left out (KD-11, 2026-12-19)

**[F]** observed, **[I]** inference, **[P]** proposal.

**The problem [F].** `Kconfig` offers `KDAL_QEMU_BACKEND` and
`KDAL_EXAMPLE_DRIVERS`, and the kbuild `Makefile` drops their objects when
they are `n`, but `src/core/kdal.c` calls their start-up and shut-down
functions unconditionally. Built against Linux v6.6 (arm64 defconfig,
`modules_prepare`) with `CONFIG_KDAL_QEMU_BACKEND=n
CONFIG_KDAL_EXAMPLE_DRIVERS=n`, at `main` (`99d8b22`): the build finishes
(the module has no `Module.symvers` to check against, so modpost only
warns), and `nm -u kdal.ko` lists 10 KDAL functions it does not contain
(`kdal_qemu_backend_init` and `_exit`, and the four example drivers' init
and exit): the module would not load. So both parts are always built in,
and a board kdal.ko carries the QEMU ring backend and four example
devices it has no use for.

The example drivers allocate their rings from the QEMU backend
(`kdal_qemu_alloc_ring`), so they need it [F, read].

**The change [P].** The Makefile defines `KDAL_QEMU_BACKEND` and
`KDAL_EXAMPLE_DRIVERS` for the C code when the options are `y` (out of
tree they still default to `y`; in tree Kconfig sets them), and stops with
an error when the examples are asked for without the backend; `Kconfig`
says the same with `depends on`. `include/kdal/core/internal.h` gives
empty inline start-up and shut-down functions for a part that is left
out. KUnit's accelerator suite tests the GPU example, so it is built only
with the examples. The defaults do not change, so nothing in CI changes
except one new build.

| Row | Check | Expected | Result |
|---|---|---|---|
| O1 | default build, v6.6 | the same object list and the same defined symbols (`nm --defined-only`) as at `main` | holds: identical object list and defined symbols [F, local] |
| O2 | both off, v6.6 | builds; `nm -u` lists no `kdal_` symbol; no `kdal_qemu_`, `kdal_uart_`, `kdal_i2c_`, `kdal_spi_`, `kdal_gpu_` symbol defined | holds: 0 undefined KDAL symbols (10 at `main`), none of those defined [F, local and CI] |
| O3 | examples on, backend off | make stops before compiling, naming the dependency | holds: "CONFIG_KDAL_EXAMPLE_DRIVERS=y needs CONFIG_KDAL_QEMU_BACKEND=y. Stop.", no object built [F] |
| O4 | CI: KUnit in QEMU, the v6.6 build (plus a new both-off build with the O2 checks), DKMS, the gate | pass; KUnit's suite and case counts as before | holds: run 50509238972 passes; 6 suites, 42 cases, all pass, as `main`'s run 50499444026; the lean build's checks pass [F] |
