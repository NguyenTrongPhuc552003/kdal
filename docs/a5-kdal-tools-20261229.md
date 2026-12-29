# Audit K5, the kdality tools findings (2026-12-29)

**[F]** observed, **[S]** read in the code, **[P]** proposal.

An independent read-only audit of KDAL at `7f3d05b` (K5) found ten
defects; this record covers the three of `kdality` (dt-gen, lint and the
compiler's parser and semantic analysis they read `.kdh` files with): K5-2
to K5-4. The module and CI findings are in `docs/a5-kdal-20261229.md`.

`compiler/` is frozen since 2026-11-01 (README, "Layout"). dt-gen and lint
read `.kdh` files with the compiler's parser and `kdal_sema`, and dt-gen
writes partition A's KDAL overlay for HAVEN (XC-4), so K5-3 and K5-4 are
fixed there; the change is kept to what the findings need (the register
block, the end of the file, `kdal_sema`'s result for a header).

## Findings and fixes

| ID | Defect | Fix |
|---|---|---|
| K5-2 | `tools/kdality/dtgen.c`: an option it did not know (`-x`, `--bogus`, `--irq=7`) was dropped without a word; `--base-addr` was read with `strtoul` base 0, so `40010000` became `0x2628110` and `010000` became `0x1000` (octal), though the help says hexadecimal; no alignment or wrap check [F, local, rows T1 to T4] | an unknown option is an error; a long option's value may follow it or an `=` (`--irq=7`); `--base-addr` is hexadecimal with or without `0x`, must be 4 KiB aligned (a partition is granted whole pages; KDAL's demand report counts them), and `[base, base + reg size)` must end at 2^64 at most; a second input is an error |
| K5-3 | `compiler/parser.c`: a token in a register block that is no identifier was skipped, so registers named with keywords (`config`, `level`, `on`, `read`, ...) vanished; a second register block replaced the first; input after the first device or driver was ignored, a second device included. A register without an offset kept `UINT64_MAX` and dt-gen left it out of the overlay (`next_reg`) [F, local, the audit's `dev1.kdh`, `dev3.kdh`, `dev4.kdh`] | each is an error with its line: "expected a register name, got 'config' (a keyword)" (the declaration is skipped to its `;` at the same brace depth), "a second register block ('register_map'); the first is at line N", "unexpected 'device': a file holds one device or one driver, after its imports". dt-gen refuses a register without an offset, naming it |
| K5-4 | `tools/kdality/lint.c` discarded `kdal_sema`'s result, and `kdal_sema` returned 0 for a header whatever its errors (`compiler/sema.c`, README's known limit of 2026-12-03): a duplicate register and a bitfield range 7..3 printed their errors and then "OK (0 warnings)", exit 0. dt-gen never ran the semantic analysis. `MAX_REGS` 32 stopped lint's register list silently, so W003, W004 and W007 missed every register after the 32nd [F, local, the audit's `dev2.kdh`] | `kdal_sema` returns a header's errors, and an error when its table (256 names) is full; lint turns them into an E003 (exit 1); dt-gen refuses such a header; lint keeps 256 registers and says E004 past that. README's limit text says the limit is gone |

The four `.kdh` inputs of the audit are fixtures: `tests/dtgen/keyword-regs.kdh`,
`tests/dtgen/two-blocks.kdh`, `tests/dtgen/two-devices.kdh` and
`tests/lint/duplicate-reg.kdh`; `tests/dtgen/no-offset.kdh` is the register
without an offset alone (in `two-blocks.kdh` the second block is reported
first).

## The tests

`scripts/ci/dtgen-check.sh` (CI's smoke tests and the compiler e2e suite)
and `scripts/e2e/test_compiler.sh` (the e2e job). Expected results were
written before the CI run; "observed" is local (gcc, the release preset).

| Row | Case | Expected | `main` [F, local] | With the change [F, local] |
|---|---|---|---|---|
| T1 | K5-2: `--irq=7`; `--irq 7 --interrupt-cells=4` | honoured: `interrupts = <0x0 7 0x4>;`, four cells | dropped: no `interrupts`; three cells | honoured |
| T2 | K5-2: `--base-addr=0x40010000`, `--base-addr 40010000`, `--base-addr 010000` | `led@40010000`, `reg = <0x0 0x40010000 ...>`, `led@10000` | dropped; `led@2628110`; `led@1000` | as expected |
| T3 | K5-2: `--bogus`, `-x`, `--bogus=1`, `--irqs=7`, `-o=dir`, two inputs, `--irq` with no value | "unknown option", "more than one input", "missing value", no file | accepted (all but the missing value) | refused |
| T4 | K5-2: `--base-addr 0x40010010`, `4001000g`, `0x`; a range past 2^64; `0x1000` bytes at `0xfffffffffffff000` | refused, refused, refused, refused; the last accepted, `reg = <0xffffffff 0xfffff000 0x0 0x1000>;` | unaligned and past 2^64 accepted | as expected |
| T5 | K5-3: `keyword-regs.kdh` (dt-gen and lint) | "expected a register name, got 'config' (a keyword)", exit 1, no file | exit 0, the overlay lists `ctrl` and `status` only | as expected, `level` reported too |
| T6 | K5-3: `two-blocks.kdh`, `two-devices.kdh` | "a second register block", "unexpected 'device'" | exit 0, one block, one device | as expected |
| T7 | K5-3: `no-offset.kdh` | "register 'DATA' of 'nooff' has no offset" | exit 0, `DATA` not listed | as expected |
| T8 | K5-4: `duplicate-reg.kdh`, lint | E003, "duplicate register name 'CTRL'", exit 1 | the errors printed, then "OK (0 warnings)", exit 0 | as expected |
| T9 | K5-4: `duplicate-reg.kdh`, dt-gen | refused | exit 0, an overlay | refused |
| T10 | K5-4: a `.kdc` writing the 40th `ro` register of its header, lint | W003 for `R39` | no W003 | W003 |

`dtgen-check.sh` against `main`'s build: 18 cases fail; the compiler e2e
suite: 3 of 52 fail. With the change both pass, and so do
`scripts/ci/test.sh` and the eight e2e suites. Every `.kdh` and `.kdc` in
the repository gives the same dt-gen and lint exit status as at `main`.

## Not done here, or judged differently

- The other blocks of a device (signals, capabilities, power, config) still
  skip a token that is not a name, as before: the freeze keeps the change to
  the register block. That rule hides a defect in the standard library:
  `lang/stdlib/gpu.kdh` declares the capability `64bit_addresses`, which the
  lexer reads as the number 64 and the name `bit_addresses`; with the same
  check in the capabilities block that file would no longer parse. Not
  fixed here (frozen `lang/`); a finding for the owner.
- K5-2's alignment is 4 KiB, a judgment: a base inside a page cannot be
  granted to a partition alone. A device whose registers start inside a
  page needs `--base-addr` at the page and register offsets from there.
- `kdal_sema` has no limit change: past 256 names it now reports an error
  instead of checking nothing.

## CI

Pull request #95 at `a8801ac`, every check passed [F, CI]: the smoke tests
and the e2e job ran `dtgen-check.sh` ("dt-gen check: all passed", T1 to T7
and T9), the compiler suite passed 52 of 52 with "kdality lint: a duplicate
register is E003, exit 1" and "W003 on a header's 40th register" (T8,
T10), and eight suites passed. The quality gate: no new CRITICAL or MAJOR
finding (MAJOR 183, one fewer than `main`'s 184: an ignored `fprintf`
result in dt-gen's old option parser is gone; MINOR 57). The
`clang-analyzer-valist.Uninitialized` report of a local clang-tidy 18 run
did not appear with the gate's pinned 23.1.
