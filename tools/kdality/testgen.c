// SPDX-License-Identifier: GPL-2.0-only
/*
 * testgen.c - kdality test-gen subcommand.
 *
 * Auto-generates KUnit test stubs from a .kdc driver file.
 *
 *   kdality test-gen <file.kdc> [-o <outdir>]
 *
 * Scans the .kdc for event handlers and generates a KUnit test file
 * with one test case per handler, plus setup/teardown scaffolding.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#include "paths.h"

#define NAME_LEN 64
#define MAX_HANDLERS 32

static int is_safe_filename_component(const char *s)
{
	if (!s || !*s)
		return 0;
	if (strstr(s, "..") || strchr(s, '/') || strchr(s, '\\'))
		return 0;
	return 1;
}

struct handler_info {
	char event[NAME_LEN]; /* e.g. "probe", "read(DEV.DATA)" */
	char label[NAME_LEN]; /* its C name: "probe", "read_DEV_DATA" */
};

struct kdc_info {
	char driver_name[NAME_LEN];
	char device_name[NAME_LEN];
	struct handler_info handlers[MAX_HANDLERS];
	int nhandlers;
};

/* ── handler names (A3-K7, docs/a3-minors-2-20261225.md) ─────────── */

static int is_ident_char(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_';
}

/* @text as a C identifier part: other characters become one '_', none at
 * either end ("read(DEV.DATA)" gives "read_DEV_DATA"). */
static void to_c_name(const char *text, char *out, size_t outsz)
{
	size_t n = 0;

	for (const char *c = text; *c && n + 1 < outsz; c++) {
		if (is_ident_char(*c))
			out[n++] = *c;
		else if (n > 0 && out[n - 1] != '_')
			out[n++] = '_';
	}
	while (n > 0 && out[n - 1] == '_')
		n--;
	out[n] = '\0';
}

static int label_used(const struct kdc_info *info, const char *label)
{
	for (int i = 0; i < info->nhandlers; i++) {
		if (strcmp(info->handlers[i].label, label) == 0)
			return 1;
	}
	return 0;
}

/* After "on" and blanks, the handler's kind, or NULL: "on read(X) {" and
 * "on probe {" are handlers, a state rule "on : allowed;" is not. */
static const char *handler_start(const char *p)
{
	if (strncmp(p, "on", 2) != 0 || (p[2] != ' ' && p[2] != '\t'))
		return NULL;
	p += 2;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
		return NULL;
	return p;
}

/* The event's length: the text before '{' or the line's end, no trailing
 * blanks, shorter than NAME_LEN. */
static size_t event_len(const char *p)
{
	size_t n = 0;

	while (p[n] && p[n] != '{' && p[n] != '\n' && n + 1 < NAME_LEN)
		n++;
	while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t'))
		n--;
	return n;
}

/*
 * @p (indentation skipped) as a handler into @h: the event is the text
 * before '{', the label its C name, numbered when two handlers give the
 * same one. 0 when @p is not a handler.
 */
static int parse_handler(const char *p, const struct kdc_info *info,
			 struct handler_info *h)
{
	char name[NAME_LEN];
	size_t n;

	p = handler_start(p);
	if (!p)
		return 0;
	n = event_len(p);
	memcpy(h->event, p, n);
	h->event[n] = '\0';
	/* the event goes into a C comment */
	for (char *c = h->event; (c = strstr(c, "*/")) != NULL;)
		c[1] = ' ';
	to_c_name(h->event, name, sizeof(name));
	(void)snprintf(h->label, NAME_LEN, "%s", name);
	for (int k = 2; label_used(info, h->label); k++)
		(void)snprintf(h->label, NAME_LEN, "%.50s_%d", name, k);
	return 1;
}

/* ── .kdc scanner ────────────────────────────────────────────────── */

static int parse_kdc(const char *path, struct kdc_info *info)
{
	FILE *fp;
	char line[512];

	memset(info, 0, sizeof(*info));

	fp = fopen(path, "r");
	if (!fp) {
		fprintf(stderr, "test-gen: cannot open '%s': %s\n", path,
			strerror(errno));
		return -1;
	}

	while (fgets(line, sizeof(line), fp)) {
		char *p = line;
		while (*p == ' ' || *p == '\t')
			p++;

		if (*p == '\n' || *p == '\0' || *p == '/')
			continue;

		/* Parse the driver declaration line. */
		if (strncmp(p, "driver ", 7) == 0) {
			sscanf(p, "driver %63s for %63[^ {]", info->driver_name,
			       info->device_name);
			continue;
		}

		/* Parse an event handler declaration line. */
		if (info->nhandlers < MAX_HANDLERS &&
		    parse_handler(p, info, &info->handlers[info->nhandlers]))
			info->nhandlers++;
	}

	fclose(fp);

	if (!info->driver_name[0]) {
		fprintf(stderr, "test-gen: no 'driver' found in '%s'\n", path);
		return -1;
	}

	/* the name starts C identifiers and the file name */
	for (const char *c = info->driver_name; *c; c++) {
		if (!is_ident_char(*c)) {
			(void)fprintf(stderr,
				      "test-gen: invalid driver name '%s' in '%s'\n",
				      info->driver_name, path);
			return -1;
		}
	}
	for (char *c = info->device_name; (c = strstr(c, "*/")) != NULL;)
		c[1] = ' ';

	return 0;
}

/* ── KUnit test generation ───────────────────────────────────────── */

static int generate_kunit(const struct kdc_info *info, const char *outdir)
{
	char path[PATH_MAX];
	char base[PATH_MAX];
	char filename[NAME_LEN + 16];
	FILE *fp;

	if (!kdality_path_ok(outdir)) {
		fprintf(stderr, "test-gen: invalid output directory '%s'\n",
			outdir ? outdir : "(null)");
		return -1;
	}

	if (kdality_ensure_dir("test-gen", outdir) != 0)
		return -1;

	if (!is_safe_filename_component(info->driver_name)) {
		fprintf(stderr, "test-gen: invalid driver name '%s'\n",
			info->driver_name);
		return -1;
	}

	if (!realpath(outdir, base)) {
		fprintf(stderr,
			"test-gen: cannot resolve output directory '%s': %s\n",
			outdir, strerror(errno));
		return -1;
	}

	if (snprintf(filename, sizeof(filename), "test_%s.c",
		     info->driver_name) >= (int)sizeof(filename)) {
		fprintf(stderr, "test-gen: output filename too long\n");
		return -1;
	}

	if (snprintf(path, sizeof(path), "%s/%s", base, filename) >=
	    (int)sizeof(path)) {
		fprintf(stderr, "test-gen: output path too long\n");
		return -1;
	}

	{
		int dirfd = open(base, O_RDONLY | O_DIRECTORY);
		int fd;
		if (dirfd < 0) {
			fprintf(stderr,
				"test-gen: cannot open output directory '%s': %s\n",
				base, strerror(errno));
			return -1;
		}

		fd = openat(dirfd, filename, O_WRONLY | O_CREAT | O_TRUNC,
			    S_IRUSR | S_IWUSR);
		if (fd < 0) {
			fprintf(stderr, "test-gen: cannot create '%s': %s\n",
				path, strerror(errno));
			close(dirfd);
			return -1;
		}
		close(dirfd);

		fp = fdopen(fd, "w");
		if (!fp) {
			fprintf(stderr,
				"test-gen: cannot create stream for '%s': %s\n",
				path, strerror(errno));
			close(fd);
			return -1;
		}
	}

	/* Header */
	(void)fprintf(fp, "// SPDX-License-Identifier: GPL-2.0-only\n");
	fprintf(fp, "/*\n");
	fprintf(fp, " * test_%s.c - KUnit tests for %s driver\n",
		info->driver_name, info->driver_name);
	fprintf(fp, " * Auto-generated by: kdality test-gen\n");
	fprintf(fp, " *\n");
	fprintf(fp, " * Device: %s\n", info->device_name);
	fprintf(fp, " * Handlers tested: %d\n", info->nhandlers);
	fprintf(fp, " */\n\n");

	fprintf(fp, "#include <kunit/test.h>\n");
	fprintf(fp, "#include <linux/module.h>\n\n");

	/* Placeholder for project-specific includes. */
	fprintf(fp,
		"/* Add the generated driver header here before using this stub. */\n\n");

	/* Setup / teardown */
	fprintf(fp, "struct %s_test_ctx {\n", info->driver_name);
	fprintf(fp, "\t/* TODO: Add test context fields */\n");
	fprintf(fp, "\tint dummy;\n");
	fprintf(fp, "};\n\n");

	fprintf(fp, "static int %s_test_init(struct kunit *test)\n",
		info->driver_name);
	fprintf(fp, "{\n");
	fprintf(fp, "\tstruct %s_test_ctx *ctx;\n\n", info->driver_name);
	fprintf(fp, "\tctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);\n");
	fprintf(fp, "\tKUNIT_ASSERT_NOT_ERR_OR_NULL(test, ctx);\n");
	fprintf(fp, "\ttest->priv = ctx;\n\n");
	fprintf(fp, "\treturn 0;\n");
	fprintf(fp, "}\n\n");

	/* Test cases - one per handler */
	for (int i = 0; i < info->nhandlers; i++) {
		const struct handler_info *h = &info->handlers[i];

		fprintf(fp, "static void %s_test_%s(struct kunit *test)\n",
			info->driver_name, h->label);
		fprintf(fp, "{\n");
		fprintf(fp, "\t/* Test: on %s handler */\n", h->event);
		fprintf(fp, "\t/* TODO: Set up mock device, call handler, "
			    "assert register state */\n");
		fprintf(fp, "\tKUNIT_EXPECT_EQ(test, 0, 0); "
			    "/* placeholder */\n");
		fprintf(fp, "}\n\n");
	}

	/* Test suite registration */
	fprintf(fp, "static struct kunit_case %s_test_cases[] = {\n",
		info->driver_name);
	for (int i = 0; i < info->nhandlers; i++) {
		fprintf(fp, "\tKUNIT_CASE(%s_test_%s),\n", info->driver_name,
			info->handlers[i].label);
	}
	fprintf(fp, "\t{}\n");
	fprintf(fp, "};\n\n");

	fprintf(fp, "static struct kunit_suite %s_test_suite = {\n",
		info->driver_name);
	fprintf(fp, "\t.name = \"%s\",\n", info->driver_name);
	fprintf(fp, "\t.init = %s_test_init,\n", info->driver_name);
	fprintf(fp, "\t.test_cases = %s_test_cases,\n", info->driver_name);
	fprintf(fp, "};\n\n");

	fprintf(fp, "kunit_test_suites(&%s_test_suite);\n\n",
		info->driver_name);
	fprintf(fp, "MODULE_LICENSE(\"GPL\");\n");
	fprintf(fp, "MODULE_DESCRIPTION(\"KUnit tests for %s driver\");\n",
		info->driver_name);

	fclose(fp);
	return 0;
}

/* ── help ────────────────────────────────────────────────────────── */

static void testgen_help(void)
{
	fprintf(stderr,
		"Usage: kdality test-gen <file.kdc> [options]\n\n"
		"Generate KUnit test stubs from a .kdc driver file.\n\n"
		"Options:\n"
		"  -o <dir>    output directory (default: .)\n"
		"  -h, --help  show this help\n\n"
		"Example:\n"
		"  kdality test-gen examples/kdc_hello/uart_hello.kdc -o tests/\n\n"
		"Output:\n"
		"  tests/test_uart_hello_driver.c    KUnit test file\n");
}

int kdality_testgen(int argc, char *const argv[])
{
	const char *input = NULL;
	const char *outdir = ".";
	int argi = 1; /* argv[0] is the subcommand's name */

	while (argi < argc) {
		const char *arg = argv[argi++];

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			testgen_help();
			return 0;
		} else if (strcmp(arg, "-o") == 0) {
			if (argi >= argc) {
				fprintf(stderr,
					"test-gen: missing value for '-o'\n");
				return 1;
			}
			outdir = argv[argi++];
		} else if (arg[0] == '-') {
			(void)fprintf(stderr,
				      "test-gen: unknown option '%s'\n\n", arg);
			testgen_help();
			return 1;
		} else if (input) {
			(void)fprintf(
				stderr,
				"test-gen: more than one input ('%s', '%s')\n\n",
				input, arg);
			testgen_help();
			return 1;
		} else {
			input = arg;
		}
	}

	if (!input) {
		fprintf(stderr, "test-gen: no input .kdc file\n\n");
		testgen_help();
		return 1;
	}

	char resolved_input[PATH_MAX];

	if (!kdality_path_ok(input) || !realpath(input, resolved_input)) {
		(void)fprintf(stderr, "test-gen: cannot resolve '%s': %s\n",
			      input, strerror(errno));
		return 1;
	}

	struct kdc_info info;
	if (parse_kdc(resolved_input, &info) != 0)
		return 1;

	if (generate_kunit(&info, outdir) != 0)
		return 1;

	printf("Generated %s/test_%s.c\n", outdir, info.driver_name);
	printf("  driver: %s\n", info.driver_name);
	printf("  test cases: %d\n", info.nhandlers);
	for (int i = 0; i < info.nhandlers; i++)
		printf("    - %s_test_%s\n", info.driver_name,
		       info.handlers[i].label);

	return 0;
}
