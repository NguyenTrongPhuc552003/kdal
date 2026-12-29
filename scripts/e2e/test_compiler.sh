#!/bin/sh
# E2E Test - Compiler & Language Toolchain
#
# Simulates: A developer using the KDAL compiler pipeline to translate
# .kdc driver files into kernel C modules, using kdality subcommands.
#
# Usage: ./scripts/e2e/test_compiler.sh

set -eu

# shellcheck disable=SC2034
E2E_SUITE="compiler"
. "$(dirname "$0")/lib.sh"

e2e_mktemp
SANDBOX="$E2E_TMPDIR"

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 1: Compiler source structure"
# ══════════════════════════════════════════════════════════════════════

COMP_DIR="$E2E_ROOT/compiler"

assert_dir_exists "$COMP_DIR" "compiler/"
assert_file_exists "$COMP_DIR/main.c" "compiler/main.c"
assert_file_exists "$COMP_DIR/CMakeLists.txt" "compiler/CMakeLists.txt"
assert_dir_exists "$COMP_DIR/include" "compiler/include/"

# Compiler headers
for hdr in ast.h token.h codegen.h; do
	assert_file_exists "$COMP_DIR/include/$hdr" "compiler/include/$hdr"
done

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 2: Build compiler"
# ══════════════════════════════════════════════════════════════════════

# KDAL_BUILD_DIR: another build of the same tree (the quality gate's deep tier
# points it at a sanitizer build)
BUILD_DIR="${KDAL_BUILD_DIR:-$E2E_ROOT/build/release}"
if [ ! -f "${BUILD_DIR}/CMakeCache.txt" ]; then
	(cd "$E2E_ROOT" && cmake --preset release) >/dev/null 2>&1 || true
fi

if cmake --build "$BUILD_DIR" --target kdalc >/dev/null 2>&1; then
	e2e_pass "compiler builds"
	KDALC="$BUILD_DIR/compiler/kdalc"
	assert_executable "$KDALC" "kdalc"
	assert_file_exists "$BUILD_DIR/compiler/libkdalc.a" "libkdalc.a"
else
	e2e_fail "compiler build failed"
	KDALC=""
fi

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 3: kdalc CLI"
# ══════════════════════════════════════════════════════════════════════

if [ -n "$KDALC" ] && [ -x "$KDALC" ]; then
	# Help output
	assert_cmd_output "kdalc -h" "Usage\|kdalc\|kdc" "$KDALC" -h
	# the release job runs kdalc -h without || true (A3-K13)
	if "$KDALC" -h >/dev/null 2>&1; then
		e2e_pass "kdalc -h exits 0"
	else
		e2e_fail "kdalc -h exits non-zero"
	fi

	# No-args should show usage
	assert_cmd_output "kdalc no-args shows usage" "no input\|Usage\|kdc" "$KDALC"

	# Invalid file extension warning
	touch "$SANDBOX/test.txt"
	assert_cmd_output "kdalc warns on wrong extension" "warning\|expected\|kdc\|kdh" \
		"$KDALC" "$SANDBOX/test.txt"
else
	e2e_fail "kdalc not built - no CLI tests"
fi

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 4: Compile example .kdc files"
# ══════════════════════════════════════════════════════════════════════

KDC_EXAMPLES="$E2E_ROOT/examples/kdc_hello"

if [ -n "$KDALC" ] && [ -x "$KDALC" ]; then
	for kdc in "$KDC_EXAMPLES"/*.kdc; do
		if [ ! -f "$kdc" ]; then
			e2e_skip "no .kdc files in examples/kdc_hello/"
			continue
		fi

		_name="$(basename "$kdc")"
		OUT_DIR="$SANDBOX/compile_${_name%.kdc}"
		mkdir -p "$OUT_DIR"

		if "$KDALC" -o "$OUT_DIR" "$kdc" >/dev/null 2>&1; then
			e2e_pass "kdalc compiles $_name"

			# Check generated output
			_gen_c="$(find "$OUT_DIR" -name '*.c' | head -1)"
			if [ -n "$_gen_c" ]; then
				e2e_pass "$_name → generated C file"
				assert_file_not_empty "$_gen_c" "generated C source"

				# Generated C should have module_init / platform_driver
				assert_file_contains "$_gen_c" \
					"module_init\|module_platform_driver\|MODULE_LICENSE" \
					"generated C has kernel module boilerplate"
			else
				e2e_fail "$_name → no C file generated"
			fi

			# Check for Makefile.kbuild
			if [ -f "$OUT_DIR/Makefile.kbuild" ]; then
				e2e_pass "$_name → Makefile.kbuild generated"
				assert_file_contains "$OUT_DIR/Makefile.kbuild" "obj-m" \
					"Makefile.kbuild has obj-m"
			else
				e2e_skip "$_name → no Makefile.kbuild"
			fi
		else
			e2e_fail "kdalc failed on $_name"
		fi
	done
else
	e2e_fail "kdalc not built - no compilation tests"
fi

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 5: kdality subcommands"
# ══════════════════════════════════════════════════════════════════════

# Build kdality via cmake
if cmake --build "$BUILD_DIR" --target kdality >/dev/null 2>&1; then
	KDALITY="$BUILD_DIR/kdality"
else
	KDALITY=""
fi

if [ -x "$KDALITY" ]; then

	# compile subcommand
	for kdc in "$KDC_EXAMPLES"/*.kdc; do
		[ -f "$kdc" ] || continue
		_name="$(basename "$kdc")"
		_out="$SANDBOX/kdality_${_name%.kdc}"
		mkdir -p "$_out"
		if "$KDALITY" compile -o "$_out" "$kdc" >/dev/null 2>&1; then
			e2e_pass "kdality compile $_name"
		else
			e2e_fail "kdality compile $_name"
		fi
		break # Just test first example
	done

	# lint subcommand
	for kdh in "$E2E_ROOT/lang/stdlib"/*.kdh; do
		[ -f "$kdh" ] || continue
		_name="$(basename "$kdh")"
		if "$KDALITY" lint "$kdh" >/dev/null 2>&1; then
			e2e_pass "kdality lint $_name"
		else
			e2e_fail "kdality lint $_name"
		fi
		break
	done

	# A3-K1 (docs/a3-majors-20261221.md): an import path longer than lint's
	# buffer is an E002, not a stack overflow
	_long="$(mktemp -d)"
	printf 'import "%s.kdh";\n' "$(printf '%02000d' 0 | tr 0 A)" >"$_long/long.kdc"
	"$KDALITY" lint "$_long/long.kdc" >"$_long/out" 2>&1 || true
	if grep -q "E002: import path too long" "$_long/out"; then
		e2e_pass "kdality lint: a 2000-character import is E002"
	else
		e2e_fail "kdality lint: a 2000-character import: $(head -3 "$_long/out")"
	fi
	rm -rf "$_long"

	# K5-4 (docs/a5-kdal-tools-20261229.md): the semantic analysis' errors
	# fail the lint; a duplicate register gave "OK (0 warnings)", exit 0
	_dup="$(mktemp -d)"
	if "$KDALITY" lint "$E2E_ROOT/tests/lint/duplicate-reg.kdh" >"$_dup/out" 2>&1; then
		e2e_fail "kdality lint: a duplicate register exits 0: $(head -3 "$_dup/out")"
	elif grep -q "E003: 2 semantic error(s)" "$_dup/out" &&
		grep -q "duplicate register name 'CTRL'" "$_dup/out"; then
		e2e_pass "kdality lint: a duplicate register is E003, exit 1"
	else
		e2e_fail "kdality lint: a duplicate register: $(head -3 "$_dup/out")"
	fi
	# K5-4: W003 on the 40th register of a header (lint kept 32)
	{
		echo 'device class Many {'
		echo '    registers {'
		_i=0
		while [ "$_i" -lt 40 ]; do
			printf '        R%d : u32 @ 0x%x ro;\n' "$_i" $((_i * 4))
			_i=$((_i + 1))
		done
		echo '    }'
		echo '}'
	} >"$_dup/many.kdh"
	printf 'import "many.kdh" as DEV;\ndriver D for DEV.Many {\n    probe { write(DEV.R39, 1); }\n    remove { }\n}\n' >"$_dup/many.kdc"
	"$KDALITY" lint "$_dup/many.kdc" >"$_dup/many.out" 2>&1 || true
	if grep -q "W003: write to read-only register 'R39'" "$_dup/many.out"; then
		e2e_pass "kdality lint: W003 on a header's 40th register"
	else
		e2e_fail "kdality lint: no W003 on the 40th register: $(grep -v W007 "$_dup/many.out" | head -3)"
	fi
	rm -rf "$_dup"

	# A3-K6 (docs/a3-minors-20261221.md, M4): 64-bit literals keep their
	# bits; a prefix without digits and a value past 64 bits are errors
	_num="$(mktemp -d)"
	_ex="$E2E_ROOT/examples/kdc_hello"
	cp "$_ex/uart_hello.kdh" "$_num/"
	for _case in "0xFFFFFFFFFFFFFFFF:0xffffffffffffffffULL" \
		"0x:number prefix without digits" \
		"99999999999999999999:integer literal out of range"; do
		_lit="${_case%%:*}"
		_want="${_case#*:}"
		sed "s/write(DEV.IMSC, 0x0010);/write(DEV.IMSC, $_lit);/" \
			"$_ex/uart_hello.kdc" >"$_num/uart_hello.kdc"
		rm -rf "$_num/out"
		"$KDALITY" compile -o "$_num/out" "$_num/uart_hello.kdc" >"$_num/log" 2>&1 || true
		if cat "$_num/log" "$_num"/out/*.c 2>/dev/null | grep -q "$_want"; then
			e2e_pass "literal $_lit: $_want"
		else
			e2e_fail "literal $_lit: no '$_want' in: $(head -2 "$_num/log")"
		fi
	done
	rm -rf "$_num"

	# simulate subcommand (just check it doesn't crash on --help)
	assert_cmd_output "kdality simulate -h" "Usage\|simulate\|help" \
		"$KDALITY" simulate -h

	# dt-gen subcommand: both .kdh syntaxes, the same check as CI's
	if sh "$E2E_ROOT/scripts/ci/dtgen-check.sh" "$KDALITY"; then
		e2e_pass "kdality dt-gen (both .kdh syntaxes)"
	else
		e2e_fail "kdality dt-gen (both .kdh syntaxes)"
	fi

	# test-gen subcommand: every .kdc gives C that compiles (A3-K7,
	# docs/a3-minors-2-20261225.md); the stub headers stand in for KUnit
	_stub="$E2E_ROOT/scripts/e2e/kunit-stub"
	for kdc in "$KDC_EXAMPLES"/*.kdc "$E2E_ROOT/init/init.kdc"; do
		[ -f "$kdc" ] || continue
		TG_OUT="$SANDBOX/testgen_out/$(basename "$kdc" .kdc)"
		mkdir -p "$TG_OUT"
		if ! "$KDALITY" test-gen -o "$TG_OUT" "$kdc" >/dev/null 2>&1; then
			e2e_fail "kdality test-gen $(basename "$kdc")"
		elif ! command -v gcc >/dev/null 2>&1; then
			e2e_pass "kdality test-gen $(basename "$kdc") (no gcc: not compiled)"
		elif gcc -fsyntax-only -Wall -Werror -I"$_stub" "$TG_OUT"/*.c >"$TG_OUT/gcc.log" 2>&1; then
			e2e_pass "kdality test-gen $(basename "$kdc"): the C compiles"
		else
			e2e_fail "kdality test-gen $(basename "$kdc"): the C does not compile: $(head -1 "$TG_OUT/gcc.log")"
		fi
	done
else
	e2e_fail "kdality not built - no subcommand tests"
fi

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 6: Standard library .kdh files"
# ══════════════════════════════════════════════════════════════════════

STDLIB="$E2E_ROOT/lang/stdlib"

assert_file_count "$STDLIB" "*.kdh" 7 "stdlib .kdh files"

# Each stdlib file should have kdal_version declaration
for kdh in "$STDLIB"/*.kdh; do
	_name="$(basename "$kdh")"
	assert_file_contains "$kdh" "kdal_version\|device class\|device" \
		"$_name has device definition"
done

# ══════════════════════════════════════════════════════════════════════
e2e_section "Step 7: Example projects"
# ══════════════════════════════════════════════════════════════════════

# kdc_hello has README
assert_file_exists "$E2E_ROOT/examples/kdc_hello/README.md" "kdc_hello README"

# minimaldriver builds (as a standalone check)
MINIDRV="$E2E_ROOT/examples/minimaldriver"
assert_file_exists "$MINIDRV/driver.c" "minimaldriver/driver.c"
assert_file_exists "$MINIDRV/Makefile" "minimaldriver/Makefile"
assert_file_contains "$MINIDRV/driver.c" "MODULE_LICENSE" "driver.c has MODULE_LICENSE"

# accel_demo
assert_dir_exists "$E2E_ROOT/examples/accel_demo" "accel_demo/"

# ══════════════════════════════════════════════════════════════════════
e2e_summary
