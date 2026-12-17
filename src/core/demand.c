// SPDX-License-Identifier: GPL-2.0-only
/*
 * Resource demand report.
 *
 * kdal_demand_format() writes, as JSON in the vocabulary of Arm's FF-A
 * partition manifest binding (device-regions with base-address,
 * pages-count, attributes, interrupts, smmu-id, stream-ids):
 *
 * - the demand of every registered device that declares one;
 * - the demand of every enabled device-tree node: each "reg" entry the
 *   kernel can translate, every interrupt whose parent is an Arm GIC and
 *   every "iommus" StreamID (docs/open-findings-20261217.md).
 *
 * debugfs exposes it as /sys/kernel/debug/kdal/demand; a host tool
 * compares it with the hypervisor's grant written in the same vocabulary.
 */

#include <linux/kernel.h>
#include <linux/sizes.h>

#ifdef CONFIG_OF
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#endif

#include <kdal/core/kdal.h>

struct demand_ctx {
	char *buf;
	size_t len;
	size_t pos;		/* length of the whole report so far */
	unsigned int count;
};

/* Appends like snprintf(): pos keeps counting past the end of buf. */
static __printf(2, 3) void put(struct demand_ctx *c, const char *fmt, ...)
{
	size_t room = c->pos < c->len ? c->len - c->pos : 0;
	va_list ap;

	va_start(ap, fmt);
	c->pos += vsnprintf(room ? c->buf + c->pos : NULL, room, fmt, ap);
	va_end(ap);
}

/* base-address and pages-count of [base, base + size), in whole pages */
static void put_mmio(struct demand_ctx *c, u64 start, u64 size)
{
	u64 base = round_down(start, SZ_4K);
	u64 end = round_up(start + size, SZ_4K);

	put(c, ", \"base-address\": \"0x%llx\", \"pages-count\": %llu",
	    base, (end - base) / SZ_4K);
}

static int demand_one(struct kdal_device *dev, void *data)
{
	struct demand_ctx *c = data;
	const struct kdal_demand *d = dev->demand;
	u32 i;

	if (!d)
		return 0;

	put(c, "%s\n  {\"description\": \"%s\"", c->count ? "," : "", dev->name);
	if (d->size)
		put_mmio(c, d->base, d->size);
	else
		put(c, ", \"pages-count\": 0");
	put(c, ", \"attributes\": \"0x%x\"", d->attributes);
	if (d->nr_irqs) {
		put(c, ", \"interrupts\": [");
		for (i = 0; i < d->nr_irqs && i < KDAL_DEMAND_MAX_IRQS; i++)
			put(c, "%s{\"id\": %u}", i ? ", " : "", d->irqs[i]);
		put(c, "]");
	}
	if (d->nr_streams) {
		put(c, ", \"smmu-id\": %u, \"stream-ids\": [", d->smmu_id);
		for (i = 0; i < d->nr_streams && i < KDAL_DEMAND_MAX_STREAMS; i++)
			put(c, "%s%u", i ? ", " : "", d->streams[i]);
		put(c, "]");
	}
	put(c, "}");
	c->count++;
	return 0;
}

#ifdef CONFIG_OF
/* Upper bound on the entries read from one property, against a bad tree. */
#define DT_MAX_ENTRIES	1024

static bool dt_is_gic(const struct device_node *np)
{
	return of_device_is_compatible(np, "arm,gic-v3") ||
	       of_device_is_compatible(np, "arm,gic-400") ||
	       of_device_is_compatible(np, "arm,cortex-a15-gic");
}

/*
 * The GIC INTID of one parsed interrupt, or -1 when its parent is not an
 * Arm GIC or its type is unknown. GIC bindings: type 0 SPI (INTID 32 + n),
 * 1 PPI (16 + n), 2 extended SPI (4096 + n), 3 extended PPI (1056 + n).
 */
static int dt_gic_intid(const struct of_phandle_args *args)
{
	static const unsigned int base[] = { 32, 16, 4096, 1056 };

	if (!args->np || args->args_count < 2 || !dt_is_gic(args->np))
		return -1;
	if (args->args[0] >= ARRAY_SIZE(base))
		return -1;
	return base[args->args[0]] + args->args[1];
}

/*
 * A node whose demand is reported: not the root, not RAM, not under /cpus
 * or /reserved-memory, and enabled together with every ancestor.
 */
static bool dt_node_wanted(struct device_node *np)
{
	struct device_node *p;

	if (of_node_is_root(np) || of_node_is_type(np, "memory"))
		return false;
	for (p = of_node_get(np); p; p = of_get_next_parent(p)) {
		if (!of_device_is_available(p) ||
		    (p->parent && of_node_is_root(p->parent) &&
		     (of_node_name_eq(p, "cpus") ||
		      of_node_name_eq(p, "reserved-memory")))) {
			of_node_put(p);
			return false;
		}
	}
	return true;
}

/* Index of an IOMMU among the nodes with #iommu-cells, in tree order. */
static int dt_smmu_index(const struct device_node *smmu)
{
	struct device_node *np;
	int i = 0;

	for_each_node_with_property(np, "#iommu-cells") {
		if (np == smmu) {
			of_node_put(np);
			return i;
		}
		i++;
	}
	return -1;
}

/* smmu-id, smmu-node and the StreamIDs the node has behind SMMU smmu */
static void dt_put_streams(struct demand_ctx *c, struct device_node *np,
			   struct device_node *smmu, int n_iommus)
{
	struct of_phandle_args args;
	bool first = true;
	int i;

	put(c, ", \"smmu-id\": %d, \"smmu-node\": \"%pOF\", \"stream-ids\": [",
	    dt_smmu_index(smmu), smmu);
	for (i = 0; i < n_iommus; i++) {
		if (of_parse_phandle_with_args(np, "iommus", "#iommu-cells", i, &args))
			continue;
		if (args.np == smmu && args.args_count >= 1) {
			put(c, "%s%u", first ? "" : ", ", args.args[0]);
			first = false;
		}
		of_node_put(args.np);
	}
	put(c, "]");
}

static void dt_put_head(struct demand_ctx *c, struct device_node *np, int region)
{
	put(c, "%s\n  {\"description\": \"%pOFP\", \"node\": \"%pOF\"",
	    c->count ? "," : "", np, np);
	if (region)
		put(c, ", \"region\": %d", region);
	c->count++;
}

/* The IOMMU of iommus entry i (a reference), or NULL */
static struct device_node *dt_iommu(struct device_node *np, int i)
{
	struct of_phandle_args args;

	if (of_parse_phandle_with_args(np, "iommus", "#iommu-cells", i, &args))
		return NULL;
	return args.np;
}

/* reg entry i as a CPU-physical MMIO range; false for I/O space or none */
static bool dt_reg(struct device_node *np, int i, struct resource *res)
{
	return !of_address_to_resource(np, i, res) && (res->flags & IORESOURCE_MEM);
}

/* What one node asks for, counted before anything is written. */
struct dt_counts {
	int nreg;	/* reg entries */
	int reg0;	/* the first one that is MMIO, or -1 */
	int nirq;	/* interrupts with a GIC parent */
	int other;	/* interrupts with another parent */
	int n_iommus;	/* iommus entries */
};

static void dt_count(struct device_node *np, struct dt_counts *n)
{
	struct of_phandle_args args;
	struct resource res;
	int i;

	*n = (struct dt_counts){ .reg0 = -1 };
	while (n->nreg < DT_MAX_ENTRIES && of_get_address(np, n->nreg, NULL, NULL))
		n->nreg++;
	for (i = 0; i < n->nreg && n->reg0 < 0; i++)
		if (dt_reg(np, i, &res))
			n->reg0 = i;
	/* a GIC's own interrupts (maintenance) belong to EL2, never a partition */
	for (i = 0; !dt_is_gic(np) && i < DT_MAX_ENTRIES && !of_irq_parse_one(np, i, &args); i++) {
		if (dt_gic_intid(&args) >= 0)
			n->nirq++;
		else
			n->other++;
		of_node_put(args.np);
	}
	n->n_iommus = clamp(of_count_phandle_with_args(np, "iommus", "#iommu-cells"),
			    0, DT_MAX_ENTRIES);
}

/* ", \"interrupts\": [...]": the node's GIC INTIDs, in order */
static void dt_put_irqs(struct demand_ctx *c, struct device_node *np)
{
	struct of_phandle_args args;
	bool first = true;
	int i, intid;

	put(c, ", \"interrupts\": [");
	for (i = 0; i < DT_MAX_ENTRIES && !of_irq_parse_one(np, i, &args); i++) {
		intid = dt_gic_intid(&args);
		of_node_put(args.np);
		if (intid < 0)
			continue;
		put(c, "%s{\"id\": %d}", first ? "" : ", ", intid);
		first = false;
	}
	put(c, "]");
}

/* the MMIO ranges after the first; returns the next region number */
static int dt_put_more_regs(struct demand_ctx *c, struct device_node *np,
			    const struct dt_counts *n, int region)
{
	struct resource res;
	int i;

	for (i = n->reg0 + 1; n->reg0 >= 0 && i < n->nreg; i++) {
		if (!dt_reg(np, i, &res))
			continue;
		dt_put_head(c, np, region++);
		put_mmio(c, res.start, resource_size(&res));
		put(c, ", \"attributes\": \"0x3\"}");
	}
	return region;
}

/* true when iommus entries 0 to i - 1 already name SMMU s */
static bool dt_smmu_seen(struct device_node *np, int i, struct device_node *s)
{
	struct device_node *t;
	bool seen = false;
	int j;

	for (j = 0; j < i && !seen; j++) {
		t = dt_iommu(np, j);
		seen = t == s;
		of_node_put(t);
	}
	return seen;
}

/* StreamIDs behind any SMMU after the first: one region with no pages each */
static void dt_put_more_smmus(struct demand_ctx *c, struct device_node *np,
			      const struct dt_counts *n, int region)
{
	struct device_node *s;
	int i;

	for (i = 1; i < n->n_iommus; i++) {
		s = dt_iommu(np, i);
		if (!s)
			continue;
		if (!dt_smmu_seen(np, i, s)) {
			dt_put_head(c, np, region++);
			put(c, ", \"pages-count\": 0, \"attributes\": \"0x3\"");
			dt_put_streams(c, np, s, n->n_iommus);
			put(c, "}");
		}
		of_node_put(s);
	}
}

static void dt_node(struct demand_ctx *c, struct device_node *np)
{
	struct device_node *smmu0;
	struct dt_counts n;
	struct resource res;
	int region;

	dt_count(np, &n);
	if (n.reg0 < 0 && !n.nirq && !n.n_iommus)
		return;

	/* region 0: the first MMIO range, the interrupts, the first SMMU's streams */
	dt_put_head(c, np, 0);
	if (n.reg0 >= 0 && dt_reg(np, n.reg0, &res))
		put_mmio(c, res.start, resource_size(&res));
	else
		put(c, ", \"pages-count\": 0");
	put(c, ", \"attributes\": \"0x3\"");
	if (n.nirq)
		dt_put_irqs(c, np);
	if (n.other)
		put(c, ", \"other-interrupts\": %d", n.other);
	smmu0 = n.n_iommus ? dt_iommu(np, 0) : NULL;
	if (smmu0)
		dt_put_streams(c, np, smmu0, n.n_iommus);
	put(c, "}");
	of_node_put(smmu0);

	region = dt_put_more_regs(c, np, &n, 1);
	dt_put_more_smmus(c, np, &n, region);
}

static void dt_demand(struct demand_ctx *c)
{
	struct device_node *np;

	for (np = of_find_all_nodes(NULL); np; np = of_find_all_nodes(np))
		if (dt_node_wanted(np))
			dt_node(c, np);
}
#else
static void dt_demand(struct demand_ctx *c)
{
}
#endif

/*
 * Writes the report into buf (at most len bytes, always NUL-terminated
 * when len > 0) and returns the length of the whole report, as snprintf()
 * does: a return value of len or more means buf was too short.
 * kdal_demand_format(NULL, 0) only measures.
 */
size_t kdal_demand_format(char *buf, size_t len)
{
	struct demand_ctx c = { .buf = buf, .len = buf ? len : 0 };

	if (c.len)
		buf[0] = '\0';
	put(&c, "{\"format\": \"kdal-demand/2\", "
		"\"vocabulary\": \"FF-A partition manifest binding\", "
		"\"device-regions\": [");
	kdal_for_each_device(demand_one, &c);
	dt_demand(&c);
	put(&c, "%s]}\n", c.count ? "\n" : "");
	return c.pos;
}
