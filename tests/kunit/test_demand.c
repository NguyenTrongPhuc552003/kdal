// SPDX-License-Identifier: GPL-2.0-only
/*
 * KUnit tests for the resource demand report (FF-A vocabulary JSON).
 */

#include <kunit/test.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <kdal/api/common.h>
#include <kdal/core/internal.h>
#include <kdal/core/kdal.h>

static const struct kdal_demand gpio_demand = {
	.base = 0x09030000, .size = 0x1000, .attributes = 0x3,
	.nr_irqs = 1, .irqs = { 39 },
};

static const struct kdal_demand dma_demand = {
	.base = 0x0a003e00, .size = 0x200, .attributes = 0x3,
	.nr_irqs = 1, .irqs = { 79 },
	.smmu_id = 0, .nr_streams = 2, .streams = { 8, 9 },
};

static struct kdal_device dev_gpio = {
	.name = "demand-gpio", .class_id = KDAL_DEV_CLASS_GPIO, .demand = &gpio_demand,
};
static struct kdal_device dev_dma = {
	.name = "demand-dma", .class_id = KDAL_DEV_CLASS_UNSPEC, .demand = &dma_demand,
};
static struct kdal_device dev_none = {
	.name = "demand-none", .class_id = KDAL_DEV_CLASS_UNSPEC,
};

/* the whole report, in a buffer sized from its measured length */
static char *format(struct kunit *test)
{
	size_t n = kdal_demand_format(NULL, 0);
	char *buf = kunit_kzalloc(test, n + 1, GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, buf);
	KUNIT_EXPECT_EQ(test, kdal_demand_format(buf, n + 1), n);
	KUNIT_EXPECT_EQ(test, strlen(buf), n);
	return buf;
}

static void test_demand_regions(struct kunit *test)
{
	char *out;

	KUNIT_ASSERT_EQ(test, kdal_register_device(&dev_gpio), 0);
	KUNIT_ASSERT_EQ(test, kdal_register_device(&dev_dma), 0);
	KUNIT_ASSERT_EQ(test, kdal_register_device(&dev_none), 0);
	out = format(test);

	KUNIT_EXPECT_NOT_NULL(test, strstr(out, "\"format\": \"kdal-demand/2\""));
	KUNIT_EXPECT_NOT_NULL(test, strstr(out,
		"{\"description\": \"demand-gpio\", \"base-address\": \"0x9030000\", "
		"\"pages-count\": 1, \"attributes\": \"0x3\", \"interrupts\": [{\"id\": 39}]}"));
	/* 0xa003e00 + 0x200 lies in one 4 KiB page, reported from its start */
	KUNIT_EXPECT_NOT_NULL(test, strstr(out,
		"\"base-address\": \"0xa003000\", \"pages-count\": 1"));
	KUNIT_EXPECT_NOT_NULL(test, strstr(out, "\"smmu-id\": 0, \"stream-ids\": [8, 9]"));
	KUNIT_EXPECT_NULL(test, strstr(out, "demand-none"));

	kdal_unregister_device(&dev_none);
	kdal_unregister_device(&dev_dma);
	kdal_unregister_device(&dev_gpio);
}

/* a short buffer is filled and terminated, and the whole length returned */
static void test_demand_small_buffer(struct kunit *test)
{
	char buf[16];
	size_t n, whole;

	whole = kdal_demand_format(NULL, 0);
	n = kdal_demand_format(buf, sizeof(buf));
	KUNIT_EXPECT_EQ(test, n, whole);
	KUNIT_EXPECT_GE(test, n, sizeof(buf));
	KUNIT_EXPECT_EQ(test, strlen(buf), sizeof(buf) - 1);
	KUNIT_EXPECT_EQ(test, kdal_demand_format(NULL, 10), whole);
}

/* no RAM and no CPU node is ever reported as a device's demand */
static void test_demand_dt_excludes(struct kunit *test)
{
	char *out;

	if (!IS_ENABLED(CONFIG_OF) || !of_have_populated_dt())
		kunit_skip(test, "no device tree");
	out = format(test);
	KUNIT_EXPECT_NULL(test, strstr(out, "\"node\": \"/memory"));
	KUNIT_EXPECT_NULL(test, strstr(out, "\"node\": \"/cpus"));
	KUNIT_EXPECT_NULL(test, strstr(out, "\"node\": \"/reserved-memory"));
}

#ifdef CONFIG_OF
/* the GIC INTID of <type n flags> under gic: -1 for no INTID */
static int intid(struct device_node *gic, u32 type, u32 n)
{
	struct of_phandle_args args = {
		.np = gic, .args_count = 3, .args = { type, n, 4 },
	};

	return kdal_dt_gic_intid(&args);
}

/*
 * Each interrupt type's last number and the one after it (K5-9,
 * docs/a5-kdal-20261229.md): an out-of-range number is no INTID, so the
 * report counts it in other-interrupts instead of naming another line.
 */
static void test_demand_gic_ranges(struct kunit *test)
{
	static const char *const gics[] = { "arm,gic-v3", "arm,gic-400",
					    "arm,cortex-a15-gic" };
	struct device_node *gic = NULL;
	bool v3;
	int i;

	for (i = 0; i < ARRAY_SIZE(gics) && !gic; i++)
		gic = of_find_compatible_node(NULL, NULL, gics[i]);
	if (!gic)
		kunit_skip(test, "no Arm GIC in the device tree");
	v3 = of_device_is_compatible(gic, "arm,gic-v3");

	KUNIT_EXPECT_EQ(test, intid(gic, 0, 0), 32);
	KUNIT_EXPECT_EQ(test, intid(gic, 0, 987), 1019);
	KUNIT_EXPECT_EQ(test, intid(gic, 0, 988), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 0, 990), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 0, U32_MAX), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 1, 15), 31);
	KUNIT_EXPECT_EQ(test, intid(gic, 1, 16), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 1, 20), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 2, 1023), v3 ? 5119 : -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 2, 1024), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 3, 63), v3 ? 1119 : -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 3, 64), -1);
	KUNIT_EXPECT_EQ(test, intid(gic, 4, 0), -1);
	/* a parent that is no GIC */
	KUNIT_EXPECT_EQ(test, intid(NULL, 0, 7), -1);
	of_node_put(gic);
}
#endif

static struct kunit_case kdal_demand_cases[] = {
	KUNIT_CASE(test_demand_regions),
	KUNIT_CASE(test_demand_small_buffer),
	KUNIT_CASE(test_demand_dt_excludes),
#ifdef CONFIG_OF
	KUNIT_CASE(test_demand_gic_ranges),
#endif
	{}
};

static struct kunit_suite kdal_demand_suite = {
	.name = "kdal-demand",
	.test_cases = kdal_demand_cases,
};

kunit_test_suite(kdal_demand_suite);

MODULE_LICENSE("GPL");
