# dt-gen can write the board GIC's four interrupt cells (XC-4, 2026-12-19)

**[F]** observed, **[S]** source, **[I]** inference, **[P]** proposal.

**The problem [F].** `kdality dt-gen --irq N` writes `interrupts = <0x0 N
0x4>`, three cells, as QEMU virt's GIC takes. The CIX P1's GIC has
`#interrupt-cells = <4>` (the fourth cell names a PPI partition; SPIs use
0), as in the mainline v7.3 `sky1.dtsi` (`interrupts = <GIC_SPI 286
IRQ_TYPE_LEVEL_HIGH 0>`) [S]. At `main` (`99d8b22`), dt-gen's overlay for
`tests/dtgen/led.kdh --irq 7`, compiled and applied with `fdtoverlay` to a
small tree whose GIC has four cells, gives the device `interrupts = 0 7 4`,
three cells under a four-cell controller [F]; Linux would then find no
complete interrupt specifier and the device would get no interrupt [I].

**The change [P].** `--interrupt-cells 3|4` (default 3, so every existing
output stays byte for byte the same): with 4 the overlay writes `<0x0 N
0x4 0x0>`. Other values are refused. Not in this change: merging the
overlay into HAVEN's partition A tree for the board, which waits for the
board's KDAL device (O1, KD-03); the finding's second half stays open.

| Row | Check | Expected | Result |
|---|---|---|---|
| D1 | the two dt-gen check files, default options | output identical to `main`'s | holds: both files, with and without `--irq 7`, identical to `main`'s output [F] |
| D2 | `--irq 7 --interrupt-cells 4`, applied to the four-cell tree | `interrupts = 0 7 4 0`, four cells | holds: `0 7 4 0` [F] |
| D3 | `--interrupt-cells 2`, `5`, `x` | refused with "invalid value for '--interrupt-cells'", exit 1 | holds: all three refused with the message [F, `dtgen-check.sh`] |
| D4 | CI (with the D2 and D3 cases in `dtgen-check.sh`) | passes | holds after one fix: run 50509415947 failed the quality gate (`parse_args` complexity 17, an increment inside a condition); with one helper for the numeric options run 50509944910 passes [F] |
