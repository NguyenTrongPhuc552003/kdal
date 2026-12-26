// SPDX-License-Identifier: GPL-2.0-only
/*
 * KDAL - libFuzzer target for `kdality dt-gen` (A4-K1).
 *
 * dt-gen writes partition A's KDAL overlay for the board (XC-4). The last
 * input byte picks the options (base address, SPI, interrupt cells), the
 * rest is the .kdh, so a .kdh file is a seed as it is (its last newline
 * becomes the options); the overlay goes to the private directory.
 */
#include "fuzz_tool.h"

int kdality_dtgen(int argc, char *const argv[]);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const char *const bases[] = { "0x10000000", "0x0", "0xfffffffffffff000",
					     "0x9000000", "0xffffffff" };
	static const char *const irqs[] = { "0", "987", "33", "-1" };
	static char outdir[PATH_MAX];
	const char *in;
	unsigned int pick = size ? data[size - 1] : 0;
	char *argv[12];
	int argc = 0;

	in = fuzz_input("in.kdh", data, size ? size - 1 : 0);
	if (snprintf(outdir, sizeof(outdir), "%s/out", fuzz_workdir()) >= (int)sizeof(outdir))
		abort();
	argv[argc++] = "dt-gen";
	argv[argc++] = (char *)in;
	argv[argc++] = "-o";
	argv[argc++] = outdir;
	argv[argc++] = "--base-addr";
	argv[argc++] = (char *)bases[pick % 5];
	if (pick & 0x20) {
		argv[argc++] = "--irq";
		argv[argc++] = (char *)irqs[(pick >> 3) % 4];
	}
	argv[argc++] = "--interrupt-cells";
	argv[argc++] = pick & 0x40 ? "4" : "3";
	argv[argc] = NULL;
	(void)kdality_dtgen(argc, argv);
	return 0;
}
