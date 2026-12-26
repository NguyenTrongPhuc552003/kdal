/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * KDAL - shared part of the kdality fuzz targets (A4-K1,
 * docs/a4-tool-fuzz-20261226.md).
 *
 * A target writes the input to a file in a private directory and runs one
 * kdality subcommand on it, as a user would. Built with KDAL_FUZZ (clang,
 * libFuzzer, AddressSanitizer and UBSan); with KDAL_FUZZ_STANDALONE it is a
 * plain program that replays the files named on its command line, for
 * compilers without libFuzzer.
 */
#ifndef KDAL_FUZZ_TOOL_H
#define KDAL_FUZZ_TOOL_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char fuzz_dir[PATH_MAX];

/* the private directory, made once; stdout (summaries) goes to /dev/null */
static const char *fuzz_workdir(void)
{
	if (!fuzz_dir[0]) {
		char tmpl[] = "/tmp/kdal-fuzz-XXXXXX";

		if (!mkdtemp(tmpl))
			abort();
		(void)snprintf(fuzz_dir, sizeof(fuzz_dir), "%s", tmpl);
		if (!freopen("/dev/null", "w", stdout))
			abort();
	}
	return fuzz_dir;
}

/* writes data to <workdir>/name and returns the path (static storage) */
static const char *fuzz_input(const char *name, const uint8_t *data, size_t size)
{
	static char path[PATH_MAX];
	FILE *fp;

	if (snprintf(path, sizeof(path), "%s/%s", fuzz_workdir(), name) >= (int)sizeof(path))
		abort();
	fp = fopen(path, "wb");
	if (!fp)
		abort();
	if (size && fwrite(data, 1, size, fp) != size)
		abort();
	if (fclose(fp))
		abort();
	return path;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#ifdef KDAL_FUZZ_STANDALONE
int main(int argc, char **argv)
{
	int i;

	for (i = 1; i < argc; i++) {
		FILE *fp = fopen(argv[i], "rb");
		static uint8_t buf[1 << 20];
		size_t n;

		if (!fp) {
			perror(argv[i]);
			return 1;
		}
		n = fread(buf, 1, sizeof(buf), fp);
		(void)fclose(fp);
		(void)LLVMFuzzerTestOneInput(buf, n);
	}
	(void)fprintf(stderr, "replayed %d inputs\n", argc - 1);
	return 0;
}
#endif

#endif /* KDAL_FUZZ_TOOL_H */
