// SPDX-License-Identifier: GPL-2.0-only
/*
 * KDAL - libFuzzer target for `kdality lint` (A4-K1).
 *
 * The editor plugins run lint on every save. The last input byte picks
 * .kdc or .kdh and --strict; the rest is the file, so a source file is a
 * seed as it is.
 */
#include "fuzz_tool.h"

int kdality_lint(int argc, char *const argv[]);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	unsigned int pick = size ? data[size - 1] : 0;
	const char *in = fuzz_input(pick & 1 ? "in.kdh" : "in.kdc", data, size ? size - 1 : 0);
	char *argv[4] = { "lint", (char *)in, NULL, NULL };
	int argc = 2;

	if (pick & 2)
		argv[argc++] = "--strict";
	(void)kdality_lint(argc, argv);
	return 0;
}
