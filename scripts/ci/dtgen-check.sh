#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# kdality dt-gen on both .kdh syntaxes: the full one
# (examples/kdc_hello/uart_hello.kdh) and the simplified one
# (tests/dtgen/led.kdh, the language guide's LED header). Each must give
# <Name>.dtso with its compatible string, every register listed and the
# reg size it prints; dtc, when installed, must compile it. A missing
# output directory and a file that does not parse must fail with a message.
# Run by scripts/ci/test.sh (CI) and scripts/e2e/test_compiler.sh; rows T1
# to T4 and T6 of HAVEN's docs/methodology/stage2/20261114-kdal-dtgen.
#
# Usage: dtgen-check.sh KDALITY

set -eu

KDALITY=$1
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
FAILS=0

bad() {
	echo "FAIL: $*"
	FAILS=$((FAILS + 1))
}

# check FILE.kdh NAME COMPATIBLE NREGS
check() {
	before=$FAILS
	if ! "$KDALITY" dt-gen "$1" -o "$OUT" >"$OUT/$2.out" 2>&1; then
		bad "dt-gen $(basename "$1"): $(cat "$OUT/$2.out")"
		return 0
	fi
	f="$OUT/$2.dtso"
	if [ ! -f "$f" ]; then
		bad "$(basename "$1"): no $2.dtso"
		return 0
	fi
	# the specific string, then the one kdal.ko scans for (KD-03)
	grep -q "compatible = \"$3\", \"kdal,device\";" "$f" ||
		bad "$2.dtso: no compatible \"$3\", \"kdal,device\""
	n=$(grep -c '^ *\*   [A-Za-z_0-9]* @ 0x' "$f" || true)
	[ "$n" = "$4" ] || bad "$2.dtso: $n registers listed, expected $4"
	size=$(sed -n 's/.*reg = <0x0 0x[0-9a-f]* 0x0 \(0x[0-9a-f]*\)>;.*/\1/p' "$f")
	grep -q "reg size: *$size\$" "$OUT/$2.out" ||
		bad "$2: the printed reg size differs from the file's ($size)"
	if command -v dtc >/dev/null 2>&1; then
		dtc -q -@ -I dts -O dtb -o "$OUT/$2.dtbo" "$f" || bad "dtc rejects $2.dtso"
	else
		echo "note: dtc not installed; $2.dtso not compiled"
	fi
	[ "$FAILS" -ne "$before" ] || echo "ok: $(basename "$1") -> $2.dtso"
}

check "$ROOT/examples/kdc_hello/uart_hello.kdh" UartHello "kdal,UartHello" 6
check "$ROOT/tests/dtgen/led.kdh" led "example,led-gpio" 2

# a missing output directory is created (docs/first-project-journey.md);
# one that cannot be created is an error that names it
if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/absent" >"$OUT/dir.out" 2>&1 &&
	[ -f "$OUT/absent/led.dtso" ]; then
	echo "ok: a missing output directory is created"
else
	bad "dt-gen did not create a missing output directory: $(cat "$OUT/dir.out")"
fi
if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/dir.out/sub" >"$OUT/dir2.out" 2>&1; then
	bad "dt-gen accepted an output directory under a file"
elif ! grep -q "dir.out/sub" "$OUT/dir2.out"; then
	bad "the output-directory message does not name it: $(cat "$OUT/dir2.out")"
else
	echo "ok: an output directory that cannot be made is refused"
fi

# a file that does not parse: an error, no output file
printf 'device ../x {\n}\n' >"$OUT/bad.kdh"
if "$KDALITY" dt-gen "$OUT/bad.kdh" -o "$OUT" >"$OUT/bad.out" 2>&1; then
	bad "dt-gen accepted a file that does not parse"
elif [ ! -s "$OUT/bad.out" ]; then
	bad "dt-gen refused a bad file without a message"
else
	echo "ok: a file that does not parse is refused"
fi

# --irq is the GIC SPI number: 0 to 987 (KD-12)
for irq in 0 987; do
	if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/irq" --irq "$irq" >"$OUT/irq.out" 2>&1; then
		echo "ok: --irq $irq accepted"
	else
		bad "--irq $irq refused: $(cat "$OUT/irq.out")"
	fi
done
for irq in 988 2000; do
	if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/irq" --irq "$irq" >"$OUT/irq.out" 2>&1; then
		bad "--irq $irq accepted"
	elif ! grep -q "invalid value for '--irq'" "$OUT/irq.out"; then
		bad "--irq $irq refused without the message: $(cat "$OUT/irq.out")"
	else
		echo "ok: --irq $irq refused"
	fi
done

# --interrupt-cells 4 for the CIX P1 GIC (XC-4,
# docs/dtgen-interrupt-cells-20261219.md, D2 and D3)
if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/cells" --irq 7 --interrupt-cells 4 >"$OUT/cells.out" 2>&1 &&
	grep -q "interrupts = <0x0 7 0x4 0x0>;" "$OUT/cells/led.dtso"; then
	echo "ok: --interrupt-cells 4 writes four cells"
else
	bad "--interrupt-cells 4: $(cat "$OUT/cells.out")"
fi
for cells in 2 5 x; do
	if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/cells" --interrupt-cells "$cells" >"$OUT/cells.out" 2>&1; then
		bad "--interrupt-cells $cells accepted"
	elif ! grep -q "invalid value for '--interrupt-cells'" "$OUT/cells.out"; then
		bad "--interrupt-cells $cells refused without the message: $(cat "$OUT/cells.out")"
	else
		echo "ok: --interrupt-cells $cells refused"
	fi
done

# R2-K2 (docs/r2-minors-20261220.md): a base above 4 GiB in two cells; a
# kdal,device compatible written once
if "$KDALITY" dt-gen "$ROOT/tests/dtgen/led.kdh" -o "$OUT/high" --base-addr 0x100000000 >"$OUT/high.out" 2>&1 &&
	grep -q "reg = <0x1 0x0 0x0 0x100>;" "$OUT/high/led.dtso" &&
	{ ! command -v dtc >/dev/null || dtc -q -@ -I dts -O dtb -o "$OUT/high/led.dtbo" "$OUT/high/led.dtso"; }; then
	echo "ok: a base above 4 GiB in two cells"
else
	bad "--base-addr 0x100000000: $(cat "$OUT/high.out"; grep reg "$OUT/high/led.dtso" 2>/dev/null)"
fi
sed 's/compatible "example,led-gpio";/compatible "kdal,device";/' "$ROOT/tests/dtgen/led.kdh" >"$OUT/plain.kdh"
if "$KDALITY" dt-gen "$OUT/plain.kdh" -o "$OUT/plain" >"$OUT/plain.out" 2>&1 &&
	grep -q 'compatible = "kdal,device";' "$OUT/plain/led.dtso"; then
	echo "ok: a kdal,device compatible written once"
else
	bad "kdal,device compatible: $(cat "$OUT/plain.out"; grep compatible "$OUT/plain/led.dtso" 2>/dev/null)"
fi

# A3-K5 (docs/a3-minors-20261221.md, M3): a register counts its own bytes;
# an end past 2^64 is refused
cat >"$OUT/wide.kdh" <<'EOF'
kdal_version: "0.1";
device class Wide {
    registers {
        CTRL : u32 @ 0x000 rw;
        CNT  : u64 @ 0xff8 ro;
    }
}
EOF
if "$KDALITY" dt-gen "$OUT/wide.kdh" -o "$OUT/wide" >"$OUT/wide.out" 2>&1 &&
	grep -q "reg = <0x0 0x[0-9a-f]* 0x0 0x1000>;" "$OUT/wide/Wide.dtso"; then
	echo "ok: a u64 at 0xff8 gives reg size 0x1000"
else
	bad "u64 at 0xff8: $(cat "$OUT/wide.out"; grep reg "$OUT/wide/Wide.dtso" 2>/dev/null)"
fi
sed 's/u64 @ 0xff8/u64 @ 0xfffffffffffffffc/' "$OUT/wide.kdh" >"$OUT/end.kdh"
if "$KDALITY" dt-gen "$OUT/end.kdh" -o "$OUT/end" >"$OUT/end.out" 2>&1; then
	bad "dt-gen accepted a register that ends past 2^64"
elif grep -q "ends past 2^64" "$OUT/end.out"; then
	echo "ok: a register that ends past 2^64 is refused"
else
	bad "a register past 2^64 refused without the message: $(cat "$OUT/end.out")"
fi

# K5-2 to K5-4 (docs/a5-kdal-tools-20261229.md)
LED="$ROOT/tests/dtgen/led.kdh"
# gives NAME PATTERN ARGS...: dt-gen ARGS succeeds and led.dtso holds PATTERN
gives() {
	name=$1
	want=$2
	shift 2
	rm -rf "$OUT/k5"
	if "$KDALITY" dt-gen -o "$OUT/k5" "$@" >"$OUT/k5.out" 2>&1 &&
		grep -q "$want" "$OUT/k5"/*.dtso; then
		echo "ok: $name"
	else
		bad "$name: $(cat "$OUT/k5.out"; cat "$OUT/k5"/*.dtso 2>/dev/null | grep -E '@|reg =|interrupts')"
	fi
}
# refuses NAME MESSAGE ARGS...: dt-gen ARGS fails with MESSAGE, writes no file
refuses() {
	name=$1
	want=$2
	shift 2
	rm -rf "$OUT/k5"
	if "$KDALITY" dt-gen -o "$OUT/k5" "$@" >"$OUT/k5.out" 2>&1; then
		bad "$name: accepted"
	elif ! grep -qF -- "$want" "$OUT/k5.out"; then
		bad "$name: refused without '$want': $(cat "$OUT/k5.out")"
	elif ls "$OUT/k5"/*.dtso >/dev/null 2>&1; then
		bad "$name: refused, but wrote $(ls "$OUT/k5")"
	else
		echo "ok: $name"
	fi
}
# K5-2: an option dt-gen does not know is refused (it used to be dropped);
# a long option's value may follow '='; --base-addr is hexadecimal
gives "--irq=7 is honoured" "interrupts = <0x0 7 0x4>;" "$LED" --irq=7
gives "--interrupt-cells=4 is honoured" "interrupts = <0x0 7 0x4 0x0>;" "$LED" --irq 7 --interrupt-cells=4
gives "--base-addr=0x40010000 is honoured" "led@40010000 {" "$LED" --base-addr=0x40010000
gives "--base-addr 40010000 is hexadecimal" "reg = <0x0 0x40010000 0x0 0x100>;" "$LED" --base-addr 40010000
gives "--base-addr 010000 is hexadecimal, not octal" "led@10000 {" "$LED" --base-addr 010000
for opt in --bogus -x --bogus=1 --irqs=7 -o=dir; do
	refuses "unknown option $opt" "unknown option '$opt'" "$LED" "$opt"
done
refuses "an option's value missing" "missing value for '--irq'" "$LED" --irq
refuses "two inputs" "more than one input" "$LED" "$LED"
refuses "--base-addr 0x40010010 (not 4 KiB aligned)" "is not 4 KiB aligned" "$LED" --base-addr 0x40010010
refuses "--base-addr 4001000g" "invalid value for '--base-addr'" "$LED" --base-addr 4001000g
refuses "--base-addr 0x" "invalid value for '--base-addr'" "$LED" --base-addr 0x
# the range [base, base + size) must end at 2^64 at most: 0x1000 bytes at
# 0xfffffffffffff000 fit, 0x1004 do not
gives "a range that ends at 2^64" "reg = <0xffffffff 0xfffff000 0x0 0x1000>;" "$OUT/wide.kdh" --base-addr 0xfffffffffffff000
sed 's/u64 @ 0xff8/u32 @ 0x1000/' "$OUT/wide.kdh" >"$OUT/past.kdh"
refuses "a range past 2^64" "ends past 2^64" "$OUT/past.kdh" --base-addr 0xfffffffffffff000
# K5-3: a register named with a keyword, a second register block, a second
# device and a register without an offset are errors, not left out
refuses "registers named config and level" "expected a register name, got 'config' (a keyword)" "$ROOT/tests/dtgen/keyword-regs.kdh"
refuses "a second register block" "a second register block ('register_map'); the first is at line" "$ROOT/tests/dtgen/two-blocks.kdh"
refuses "a second device" "unexpected 'device'" "$ROOT/tests/dtgen/two-devices.kdh"
refuses "a register without an offset" "register 'DATA' of 'nooff' has no offset" "$ROOT/tests/dtgen/no-offset.kdh"
# K5-4: dt-gen runs the semantic analysis
refuses "a duplicate register" "duplicate register name 'CTRL'" "$ROOT/tests/lint/duplicate-reg.kdh"

if [ "$FAILS" -ne 0 ]; then
	echo "dt-gen check: $FAILS failed"
	exit 1
fi
echo "dt-gen check: all passed"
