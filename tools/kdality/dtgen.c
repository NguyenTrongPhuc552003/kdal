// SPDX-License-Identifier: GPL-2.0-only
/*
 * dtgen.c - kdality dt-gen subcommand.
 *
 * Generates a Device Tree Source overlay (.dtso) from a .kdh device header.
 *
 *   kdality dt-gen <file.kdh> [-o <outdir>] [--base-addr <hex>] [--irq <num>]
 *
 * This replaces manual DT overlay writing - newcomers can describe their
 * device in .kdh and auto-generate the DT binding. The .kdh is read by the
 * compiler's parser, so the full syntax (device class NAME, registers) and
 * the simplified one (device NAME, register_map) both work
 * (HAVEN's docs/methodology/stage2/20261114-kdal-dtgen).
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../compiler/include/codegen.h"
#include "paths.h"

/*
 * A whole string as an unsigned number in base (0: C prefixes), within
 * max; 0 on success. strtoul's errors are checked, which sscanf and atoi
 * cannot report.
 */
static int parse_number(const char *s, int base, unsigned long *out,
			unsigned long max)
{
	char *end;
	unsigned long v;

	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == '-' || *s == '\0')
		return -1;
	errno = 0;
	v = strtoul(s, &end, base);
	if (errno || end == s || v > max)
		return -1;
	while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
		end++;
	if (*end != '\0')
		return -1;
	*out = v;
	return 0;
}

/* A device name usable as a file name: letters, digits, '_' and '-'. */
static int is_safe_name(const char *s)
{
	if (!s || !*s)
		return 0;
	for (; *s; s++) {
		if (!(('a' <= *s && *s <= 'z') || ('A' <= *s && *s <= 'Z') ||
		      ('0' <= *s && *s <= '9') || *s == '_' || *s == '-'))
			return 0;
	}
	return 1;
}

/*
 * Create outdir/filename (one path component, so nothing outside outdir)
 * and open it for writing; full_path is set first, so a caller can name
 * the file whatever fails.
 */
static FILE *open_output_in_dir(const char *outdir, const char *filename,
				char *full_path, size_t full_path_size)
{
	int dirfd, fd;
	FILE *fp;

	if (snprintf(full_path, full_path_size, "%s/%s", outdir, filename) >=
	    (int)full_path_size) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	if (!*filename || filename[0] == '.' || strchr(filename, '/')) {
		errno = EINVAL;
		return NULL;
	}

	dirfd = open(outdir, O_RDONLY | O_DIRECTORY);
	if (dirfd < 0)
		return NULL;

	fd = openat(dirfd, filename, O_WRONLY | O_CREAT | O_TRUNC,
		    S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
	(void)close(dirfd);
	if (fd < 0)
		return NULL;

	fp = fdopen(fd, "w");
	if (!fp) {
		(void)close(fd);
		return NULL;
	}

	return fp;
}

/* ── From the AST ────────────────────────────────────────────────── */

/* The registers block's declarations, one after the other; each has an
 * offset ("@" or the simplified form's number) once no_offset() found
 * none without (K5-3). */
static const kdal_reg_decl_node_t *next_reg(const kdal_ast_t *r)
{
	for (; r; r = r->next) {
		if (r->type == KDAL_NODE_REGISTER_DECL)
			return (const kdal_reg_decl_node_t *)r;
	}
	return NULL;
}

static const kdal_reg_decl_node_t *first_reg(const kdal_device_node_t *dev)
{
	return dev->registers ? next_reg(dev->registers->child) : NULL;
}

/* The first register with no offset, or NULL. The overlay places every
 * register in its reg range, so one without an offset cannot be listed or
 * sized; it used to be left out without a word (K5-3,
 * docs/a5-kdal-tools-20261229.md). */
static const kdal_reg_decl_node_t *no_offset(const kdal_device_node_t *dev)
{
	for (const kdal_reg_decl_node_t *reg = first_reg(dev); reg;
	     reg = next_reg(reg->base.next)) {
		if (reg->offset == UINT64_MAX)
			return reg;
	}
	return NULL;
}

/* A register's bytes: its width, or for a bitfield 4, 8 when a member uses
 * bit 32 or above (A3-K5, docs/a3-minors-20261221.md). */
static unsigned int reg_bytes(const kdal_reg_decl_node_t *reg)
{
	if (reg->width > 0)
		return (unsigned int)reg->width / 8U;
	for (const kdal_ast_t *m = reg->members; m; m = m->next) {
		const kdal_bf_member_node_t *bf =
			(const kdal_bf_member_node_t *)m;
		if (bf->bit_lo >= 32 || bf->bit_hi >= 32)
			return 8;
	}
	return 4;
}

/* The overlay's reg size: the end of the last register (its offset plus
 * its bytes), at least 0x100; 0 when an end does not fit in 64 bits. One
 * function, so the file and the summary agree. */
static unsigned long long reg_size(const kdal_device_node_t *dev)
{
	unsigned long long size = 0x100;

	for (const kdal_reg_decl_node_t *reg = first_reg(dev); reg;
	     reg = next_reg(reg->base.next)) {
		unsigned int bytes = reg_bytes(reg);

		if (reg->offset > UINT64_MAX - bytes)
			return 0;
		if (reg->offset + bytes > size)
			size = reg->offset + bytes;
	}
	return size;
}

/* The specific compatible string: the .kdh's, without the lexer's quotes,
 * or "kdal,<name>". The overlay lists it before "kdal,device", the string
 * kdal.ko scans for (KD-03). */
static void compatible_of(const kdal_device_node_t *dev, char *out, size_t size)
{
	const char *c = dev->compatible;
	size_t len = c ? strlen(c) : 0;

	if (len >= 2 && c[0] == '"' && c[len - 1] == '"')
		(void)snprintf(out, size, "%.*s", (int)(len - 2), c + 1);
	else
		(void)snprintf(out, size, "kdal,%s", dev->name);
}

/* ── DT overlay generation ───────────────────────────────────────── */

struct dtgen_opts {
	const char *input; /* the .kdh */
	const char *outdir;
	unsigned long base_addr;
	int irq; /* -1: none */
	int irq_cells; /* the GIC's #interrupt-cells: 3, or 4 (CIX P1) */
};

/* The device node's properties: compatible, reg, status, interrupts and
 * the register map as a comment (split out of generate_dtso, R2-K2). */
static void write_node_props(FILE *fp, const kdal_device_node_t *dev,
			     const struct dtgen_opts *o, const char *compatible)
{
	if (strcmp(compatible, "kdal,device") == 0) /* once (R2-K2) */
		(void)fprintf(
			fp, "                compatible = \"kdal,device\";\n");
	else
		(void)fprintf(
			fp,
			"                compatible = \"%s\", \"kdal,device\";\n",
			compatible);
	/* two cells each for #address-cells and #size-cells = <2> (R2-K2) */
	(void)fprintf(fp,
		      "                reg = <0x%llx 0x%llx 0x%llx 0x%llx>;\n",
		      (unsigned long long)o->base_addr >> 32U,
		      (unsigned long long)o->base_addr & 0xFFFFFFFFULL,
		      reg_size(dev) >> 32U, reg_size(dev) & 0xFFFFFFFFULL);

	/* Status */
	(void)fprintf(fp, "                status = \"okay\";\n");

	/* Interrupts if signals contain irq */
	if (o->irq >= 0 && o->irq_cells == 4) {
		(void)fprintf(fp,
			      "                interrupts = <0x0 %d 0x4 0x0>; "
			      "/* SPI, level high, no PPI partition */\n",
			      o->irq);
	} else if (o->irq >= 0) {
		(void)fprintf(fp,
			      "                interrupts = <0x0 %d 0x4>; "
			      "/* SPI, level high */\n",
			      o->irq);
	}

	/* Register comments */
	if (first_reg(dev)) {
		(void)fprintf(
			fp, "\n                /* Register map from %s.kdh:\n",
			dev->name);
		for (const kdal_reg_decl_node_t *reg = first_reg(dev); reg;
		     reg = next_reg(reg->base.next))
			(void)fprintf(fp, "                 *   %s @ 0x%llx\n",
				      reg->name,
				      (unsigned long long)reg->offset);
		(void)fprintf(fp, "                 */\n");
	}
}

/* 0 when every register has an offset, the registers end below 2^64 and
 * the overlay's range [base, base + size) does too (K5-2, K5-3); -1 with a
 * message otherwise. */
static int check_regs(const kdal_device_node_t *dev, const struct dtgen_opts *o)
{
	const kdal_reg_decl_node_t *reg = no_offset(dev);
	unsigned long long size;

	if (reg) {
		(void)fprintf(stderr,
			      "dt-gen: %d:%d: register '%s' of '%s' has no offset "
			      "('@ <offset>', or the number after the name in "
			      "register_map)\n",
			      reg->base.line, reg->base.col, reg->name, dev->name);
		return -1;
	}
	size = reg_size(dev);
	if (size == 0) {
		(void)fprintf(stderr,
			      "dt-gen: a register of '%s' ends past 2^64\n",
			      dev->name);
		return -1;
	}
	if (size - 1 > ULLONG_MAX - (unsigned long long)o->base_addr) {
		(void)fprintf(stderr,
			      "dt-gen: --base-addr 0x%lx plus the reg size 0x%llx "
			      "ends past 2^64\n",
			      o->base_addr, size);
		return -1;
	}
	return 0;
}

static int generate_dtso(const kdal_device_node_t *dev,
			 const struct dtgen_opts *o, char *path,
			 size_t path_size)
{
	const unsigned long base_addr = o->base_addr;
	char filename[NAME_MAX + 1];
	char compatible[256];
	FILE *fp;
	int failed;

	if (!is_safe_name(dev->name)) {
		(void)fprintf(stderr, "dt-gen: invalid device name '%s'\n",
			      dev->name ? dev->name : "");
		return -1;
	}
	if (check_regs(dev, o))
		return -1;
	if (snprintf(filename, sizeof(filename), "%s.dtso", dev->name) >=
	    (int)sizeof(filename)) {
		(void)fprintf(stderr, "dt-gen: output filename too long\n");
		return -1;
	}
	fp = open_output_in_dir(o->outdir, filename, path, path_size);
	if (!fp) {
		(void)fprintf(stderr, "dt-gen: cannot create '%s': %s\n", path,
			      strerror(errno));
		return -1;
	}
	compatible_of(dev, compatible, sizeof(compatible));

	/* DT overlay header */
	(void)fprintf(fp, "/*\n");
	(void)fprintf(fp, " * %s.dtso - Device Tree overlay for %s\n",
		      dev->name, dev->name);
	(void)fprintf(fp, " * Auto-generated by: kdality dt-gen\n");
	(void)fprintf(fp, " * Source: %s.kdh\n", dev->name);
	(void)fprintf(fp, " */\n\n");
	(void)fprintf(fp, "/dts-v1/;\n");
	(void)fprintf(fp, "/plugin/;\n\n");

	(void)fprintf(fp, "/ {\n");
	(void)fprintf(fp, "    compatible = \"simple-bus\";\n");
	(void)fprintf(fp, "    #address-cells = <2>;\n");
	(void)fprintf(fp, "    #size-cells = <2>;\n\n");

	/* Fragment */
	(void)fprintf(fp, "    fragment@0 {\n");
	(void)fprintf(fp, "        target-path = \"/\";\n");
	(void)fprintf(fp, "        __overlay__ {\n");
	(void)fprintf(fp, "            %s@%lx {\n", dev->name, base_addr);
	write_node_props(fp, dev, o, compatible);

	(void)fprintf(fp, "            };\n");
	(void)fprintf(fp, "        };\n");
	(void)fprintf(fp, "    };\n");
	(void)fprintf(fp, "};\n");

	/* a failed write sets the stream's error flag; fclose reports the
	 * last flush */
	failed = ferror(fp);
	if (fclose(fp) != 0 || failed) {
		(void)fprintf(stderr, "dt-gen: cannot write '%s': %s\n", path,
			      strerror(errno));
		return -1;
	}
	return 0;
}

/* ── help ────────────────────────────────────────────────────────── */

static void dtgen_help(void)
{
	fprintf(stderr,
		"Usage: kdality dt-gen <file.kdh> [options]\n\n"
		"Generate a Device Tree Source overlay from a .kdh device header.\n\n"
		"Options:\n"
		"  -o <dir>           output directory (default: .)\n"
		"  --base-addr <hex>  base MMIO address, hexadecimal with or without\n"
		"                     0x, 4 KiB aligned (default: 0x10000000)\n"
		"  --irq <num>        GIC SPI number, INTID minus 32, 0 to 987\n"
		"                     (default: none)\n"
		"  --interrupt-cells <3|4>  the GIC's #interrupt-cells: 3 (QEMU virt,\n"
		"                     default) or 4 (CIX P1, a PPI partition cell)\n"
		"  -h, --help         show this help\n\n"
		"A long option's value may follow it or an '=' (--irq=7).\n\n"
		"Example:\n"
		"  kdality dt-gen myled.kdh -o dtbs/ --base-addr 0x40010000 --irq 7\n\n"
		"Output:\n"
		"  dtbs/myled.dtso    Device Tree Source overlay\n\n"
		"Compile the overlay:\n"
		"  dtc -I dts -O dtb -o myled.dtbo dtbs/myled.dtso\n");
}

/* ── main entry ──────────────────────────────────────────────────── */

/* A numeric option: its name, base and range, and the range as the
 * message says it. */
struct num_opt {
	const char *name;
	int base;
	unsigned long min, max;
	const char *range;
};

static const struct num_opt base_opt = { "--base-addr", 16, 0, ULONG_MAX,
					 " (hexadecimal, 0x optional)" };
/* the overlay writes <0 SPI flags>: SPIs are INTIDs 32 to 1019, so the SPI
 * number is 0 to 987 (KD-12) */
static const struct num_opt irq_opt = { "--irq", 10, 0, 987,
					" (SPI number, 0 to 987)" };
static const struct num_opt cells_opt = { "--interrupt-cells", 10, 3, 4,
					  " (3 or 4)" };

/* The number in v into *out: 0, or -1 with a message when it is not in
 * the option's range. */
static int opt_number(const struct num_opt *o, const char *v,
		      unsigned long *out)
{
	if (parse_number(v, o->base, out, o->max) || *out < o->min) {
		(void)fprintf(stderr, "dt-gen: invalid value for '%s'%s\n",
			      o->name, o->range);
		return -1;
	}
	return 0;
}

/* The base MMIO address: hexadecimal, with or without 0x (strtoul in base
 * 16 takes either), as the help says; base 0 read "40010000" as decimal
 * and "010000" as octal (K5-2). A partition is granted whole 4 KiB pages
 * (KDAL's demand report counts them), so the base must start one. */
static int opt_base(const char *v, unsigned long *out)
{
	if (opt_number(&base_opt, v, out))
		return -1;
	if (*out & 0xFFFUL) {
		(void)fprintf(stderr,
			      "dt-gen: --base-addr 0x%lx is not 4 KiB aligned\n",
			      *out);
		return -1;
	}
	return 0;
}

/* One option with its value v: 0, -1 with a message for a bad value. */
static int set_option(struct dtgen_opts *o, int which, const char *v)
{
	unsigned long n;

	switch (which) {
	case 0:
		o->outdir = v;
		return 0;
	case 1:
		return opt_base(v, &o->base_addr);
	case 2:
		if (opt_number(&irq_opt, v, &n))
			return -1;
		o->irq = (int)n;
		return 0;
	default:
		if (opt_number(&cells_opt, v, &n))
			return -1;
		o->irq_cells = (int)n;
		return 0;
	}
}

/* The options that take a value, in set_option's order. */
static const char *const value_opts[] = { "-o", "--base-addr", "--irq",
					  "--interrupt-cells" };

/* Which of value_opts arg names, as "--name", "--name=value" (*inline_v
 * set) or "-o"; -1 for any other option. */
static int option_index(const char *arg, const char **inline_v)
{
	const char *eq = strncmp(arg, "--", 2) == 0 ? strchr(arg, '=') : NULL;
	size_t len = eq ? (size_t)(eq - arg) : strlen(arg);

	*inline_v = eq ? eq + 1 : NULL;
	for (size_t i = 0; i < sizeof(value_opts) / sizeof(value_opts[0]); i++) {
		if (strlen(value_opts[i]) == len &&
		    strncmp(arg, value_opts[i], len) == 0)
			return (int)i;
	}
	return -1;
}

/* The options into *o: 0 to go on, 1 after the help, -1 on an error.
 * argv[0] is the subcommand's name ("dt-gen"), not an input. An option it
 * does not know, -x or --x=y included, is an error: they used to be
 * dropped without a word (K5-2). */
static int parse_args(int argc, char *const argv[], struct dtgen_opts *o)
{
	int argi = 1;

	while (argi < argc) {
		const char *arg = argv[argi++];
		const char *v;
		int which;

		if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
			dtgen_help();
			return 1;
		}
		if (arg[0] != '-') {
			if (o->input) {
				(void)fprintf(stderr,
					      "dt-gen: more than one input ('%s', '%s')\n",
					      o->input, arg);
				return -1;
			}
			o->input = arg;
			continue;
		}
		which = option_index(arg, &v);
		if (which < 0) {
			(void)fprintf(stderr, "dt-gen: unknown option '%s'\n",
				      arg);
			return -1;
		}
		if (!v && argi >= argc) {
			(void)fprintf(stderr, "dt-gen: missing value for '%s'\n",
				      arg);
			return -1;
		}
		if (!v)
			v = argv[argi++];
		if (set_option(o, which, v))
			return -1;
	}

	return 0;
}

static void print_summary(const kdal_device_node_t *dev,
			  const struct dtgen_opts *o, const char *path)
{
	char compatible[256];

	compatible_of(dev, compatible, sizeof(compatible));
	printf("Generated %s\n", path);
	printf("  compatible: %s, kdal,device\n", compatible);
	printf("  base addr:  0x%lx\n", o->base_addr);
	printf("  reg size:   0x%llx\n", reg_size(dev));
	if (o->irq >= 0)
		printf("  irq:        %d\n", o->irq);
	printf("\nCompile with: dtc -I dts -O dtb -o %s.dtbo %s\n", dev->name,
	       path);
}

int kdality_dtgen(int argc, char *const argv[])
{
	struct dtgen_opts o = { NULL, ".", 0x10000000, -1, 3 };
	char resolved_input[PATH_MAX];
	char resolved_outdir[PATH_MAX];
	char path[PATH_MAX];
	kdal_arena_t *arena = NULL;
	kdal_file_node_t *file;
	const kdal_device_node_t *dev;
	int ret = parse_args(argc, argv, &o);

	if (ret)
		return ret < 0 ? 1 : 0;
	if (!o.input) {
		fprintf(stderr, "dt-gen: no input .kdh file\n\n");
		dtgen_help();
		return 1;
	}

	if (!realpath(o.input, resolved_input)) {
		(void)fprintf(stderr, "dt-gen: cannot resolve '%s': %s\n",
			      o.input, strerror(errno));
		return 1;
	}

	if (kdality_ensure_dir("dt-gen", o.outdir) != 0)
		return 1;

	if (!realpath(o.outdir, resolved_outdir)) {
		(void)fprintf(
			stderr,
			"dt-gen: cannot resolve output directory '%s': %s\n",
			o.outdir, strerror(errno));
		return 1;
	}
	o.outdir = resolved_outdir;

	file = kdal_parse_file("dt-gen", resolved_input, &arena);
	if (!file)
		return 1;
	/* duplicate registers, bad bitfield ranges: sema reports them, and
	 * the overlay of such a header is refused (K5-4) */
	if (kdal_sema(file, resolved_input) < 0) {
		(void)fprintf(stderr, "dt-gen: '%s' has semantic errors\n",
			      resolved_input);
		kdal_arena_free(arena);
		return 1;
	}
	dev = (const kdal_device_node_t *)file->device;
	if (!dev)
		(void)fprintf(stderr,
			      "dt-gen: no 'device' declaration in '%s'\n",
			      resolved_input);
	ret = dev && generate_dtso(dev, &o, path, sizeof(path)) == 0 ? 0 : 1;
	if (!ret)
		print_summary(dev, &o, path);
	kdal_arena_free(arena);
	return ret;
}
