// SPDX-License-Identifier: GPL-2.0-only
/*
 * init.c - kdality init subcommand.
 *
 * Scaffolds a new KDAL driver project:
 *   kdality init <name> [--class <class>] [--vendor <vendor>]
 *
 * Creates a directory with:
 *   <name>.kdh          - device header
 *   <name>_driver.kdc   - driver stub
 *   Makefile             - build orchestration
 *   README.md            - project documentation
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "templates.h"

/* ── helpers ─────────────────────────────────────────────────────── */

static int write_file(const char *dir, const char *filename,
		      const char *content)
{
	char path[PATH_MAX];
	char resolved_dir[PATH_MAX];
	int dirfd, fd;
	FILE *fp;

	if (!realpath(dir, resolved_dir)) {
		(void)fprintf(stderr, "cannot resolve directory %s: %s\n", dir,
			      strerror(errno));
		return -1;
	}

	if (snprintf(path, sizeof(path), "%s/%s", resolved_dir, filename) >=
	    (int)sizeof(path)) {
		(void)fprintf(stderr, "cannot create %s/%s: path too long\n",
			      resolved_dir, filename);
		return -1;
	}

	dirfd = open(resolved_dir, O_RDONLY | O_DIRECTORY);
	if (dirfd < 0) {
		(void)fprintf(stderr, "cannot open %s: %s\n", resolved_dir,
			      strerror(errno));
		return -1;
	}

	/* never over an existing file (A3-K8, docs/a3-minors-20261221.md) */
	fd = openat(dirfd, filename, O_WRONLY | O_CREAT | O_EXCL,
		    S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
	close(dirfd);
	if (fd < 0) {
		(void)fprintf(stderr, "cannot create %s: %s\n", path,
			      strerror(errno));
		return -1;
	}

	fp = fdopen(fd, "w");
	if (!fp) {
		close(fd);
		(void)fprintf(stderr, "cannot create %s: %s\n", path,
			      strerror(errno));
		return -1;
	}
	if (fputs(content, fp) < 0 || fclose(fp) != 0) {
		(void)fprintf(stderr, "cannot write %s: %s\n", path,
			      strerror(errno));
		return -1;
	}
	return 0;
}

static const char *valid_classes[] = { "uart", "i2c", "spi", "gpio",
				       "gpu",  "npu", NULL };

static int is_valid_class(const char *cls)
{
	for (int i = 0; valid_classes[i]; i++) {
		if (strcmp(cls, valid_classes[i]) == 0)
			return 1;
	}
	return 0;
}

/* The first of the project's four files that already exists in @name/, or
 * NULL; init writes none of them then (A3-K8). */
static const char *existing_file(const char *name)
{
	static char path[PATH_MAX];
	/* "<name>.kdh", "<name>_driver.kdc", then two fixed names */
	static const char *const file[] = { ".kdh", "_driver.kdc", "Makefile",
					    "README.md" };

	for (size_t i = 0; i < sizeof(file) / sizeof(file[0]); i++) {
		(void)snprintf(path, sizeof(path), "%s/%s%s", name,
			       i < 2 ? name : "", file[i]);
		if (access(path, F_OK) == 0)
			return path;
	}
	return NULL;
}

static int is_ascii_letter(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* A C identifier of 64 characters at most: the file names built from it
 * must fit (A3-K8). */
static int is_valid_name(const char *name)
{
	if (!name || !is_ascii_letter(name[0]) || strlen(name) > 64)
		return 0;
	/* only letters, digits and underscores after the first letter */
	for (int i = 1; name[i]; i++) {
		char c = name[i];
		if (!is_ascii_letter(c) && !(c >= '0' && c <= '9') && c != '_')
			return 0;
	}
	return 1;
}

/* ── init_help ───────────────────────────────────────────────────── */

static void init_help(void)
{
	(void)fprintf(
		stderr,
		"Usage: kdality init <name> [options]\n\n"
		"Scaffold a new KDAL driver project.\n\n"
		"Options:\n"
		"  --class <class>    device class (uart, i2c, spi, gpio, gpu, npu)\n"
		"                     default: gpio\n"
		"  --vendor <vendor>  vendor prefix for DT compatible string\n"
		"                     default: example\n"
		"  -h, --help         show this help\n\n"
		"Example:\n"
		"  kdality init myled --class gpio --vendor acme\n\n"
		"Creates myled/ with:\n"
		"  myled.kdh          device header\n"
		"  myled_driver.kdc   driver stub\n"
		"  Makefile           build rules\n"
		"  README.md          documentation\n");
}

/* ── main entry ──────────────────────────────────────────────────── */

int kdality_init(int argc, char *const argv[])
{
	const char *name = NULL;
	const char *class = "gpio";
	const char *vendor = "example";
	char buf[4096];
	char filename[256];
	const char *existing;
	int argi = 1; /* argv[0] is the subcommand's name */

	/* Parse args */
	while (argi < argc) {
		const char *arg = argv[argi++];

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			init_help();
			return 0;
		} else if (strcmp(arg, "--class") == 0) {
			if (argi >= argc) {
				(void)fprintf(
					stderr,
					"kdality init: missing value for '--class'\n");
				return 1;
			}
			class = argv[argi++];
		} else if (strcmp(arg, "--vendor") == 0) {
			if (argi >= argc) {
				(void)fprintf(
					stderr,
					"kdality init: missing value for '--vendor'\n");
				return 1;
			}
			vendor = argv[argi++];
		} else if (arg[0] == '-') {
			(void)fprintf(stderr,
				      "kdality init: unknown option '%s'\n\n",
				      arg);
			init_help();
			return 1;
		} else if (name) {
			(void)fprintf(
				stderr,
				"kdality init: more than one name ('%s', '%s')\n\n",
				name, arg);
			init_help();
			return 1;
		} else {
			name = arg;
		}
	}

	if (!name) {
		(void)fprintf(stderr,
			      "kdality init: project name required\n\n");
		init_help();
		return 1;
	}

	if (!is_valid_name(name)) {
		(void)fprintf(
			stderr,
			"kdality init: invalid name '%s' "
			"(must start with a letter, contain only [a-zA-Z0-9_], "
			"64 characters at most)\n",
			name);
		return 1;
	}

	if (!is_valid_class(class)) {
		(void)fprintf(stderr,
			      "kdality init: unknown class '%s'\n"
			      "Valid classes: uart, i2c, spi, gpio, gpu, npu\n",
			      class);
		return 1;
	}

	existing = existing_file(name);
	if (existing) {
		(void)fprintf(
			stderr,
			"kdality init: '%s' already exists; not overwriting "
			"(choose another name or move it away)\n",
			existing);
		return 1;
	}

	/* Create project directory */
	if (mkdir(name, 0755) != 0 && errno != EEXIST) {
		(void)fprintf(
			stderr,
			"kdality init: cannot create directory '%s': %s\n",
			name, strerror(errno));
		return 1;
	}

	/* Write .kdh */
	snprintf(buf, sizeof(buf), tmpl_kdh, name, name, name, name, class,
		 vendor, name);
	snprintf(filename, sizeof(filename), "%s.kdh", name);
	if (write_file(name, filename, buf) != 0)
		return 1;

	/* Write .kdc */
	snprintf(buf, sizeof(buf), tmpl_kdc, name, name, name, name, name, name,
		 name, name);
	snprintf(filename, sizeof(filename), "%s_driver.kdc", name);
	if (write_file(name, filename, buf) != 0)
		return 1;

	/* Write Makefile */
	snprintf(buf, sizeof(buf), tmpl_makefile, name, name);
	if (write_file(name, "Makefile", buf) != 0)
		return 1;

	/* Write README.md */
	snprintf(buf, sizeof(buf), tmpl_readme, name, name, name, name, name);
	if (write_file(name, "README.md", buf) != 0)
		return 1;

	printf("Created KDAL project '%s/' with:\n", name);
	printf("  %s/%s.kdh             device header\n", name, name);
	printf("  %s/%s_driver.kdc      driver stub\n", name, name);
	printf("  %s/Makefile            build rules\n", name);
	printf("  %s/README.md           documentation\n", name);
	printf("\nNext steps:\n");
	printf("  cd %s\n", name);
	printf("  # Edit %s.kdh to describe your hardware\n", name);
	printf("  # Edit %s_driver.kdc to add driver logic\n", name);
	printf("  make compile           # generate kernel C code\n");
	printf("  make module KDIR=...   # build the .ko module (does not build yet: O7)\n");

	return 0;
}
