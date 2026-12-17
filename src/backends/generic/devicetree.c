// SPDX-License-Identifier: GPL-2.0-only
/*
 * Device Tree parsing helpers for the generic platform backend.
 *
 * On real hardware kdal_devicetree_scan() walks the flattened device
 * tree looking for nodes whose compatible string matches "kdal,*".
 * For each matching node it extracts the register base and region
 * size, ioremaps the MMIO range, creates a kdal_device with a
 * platdev_priv, and registers it with the KDAL core.
 *
 * On QEMU (CONFIG_OF undefined or no matching DT nodes) both
 * functions are no-ops; the QEMU backend creates its devices
 * directly during enumerate().
 */

#include <linux/errno.h>
#include <linux/io.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>

#ifdef CONFIG_OF
#include <linux/of_address.h>
#include <linux/of_irq.h>
#endif

#include <kdal/core/kdal.h>
#include <kdal/core/internal.h>

/*
 * Per-device private data mirrors the struct in platdev.c so
 * the platform backend read/write paths can use it directly.
 */
struct platdev_priv {
	void __iomem *base;
	resource_size_t size;
};

/*
 * Tracks each device created during DT scan so that cleanup can
 * unregister, iounmap, and free them.
 */
struct kdal_dt_entry {
	struct kdal_device dev;
	struct platdev_priv priv;
	struct kdal_demand demand;
	char name[32];
	struct list_head node;
};

static LIST_HEAD(dt_device_list);
static DEFINE_MUTEX(dt_lock);

#ifdef CONFIG_OF
/*
 * Record what the node asks of the platform, in hardware terms: the MMIO
 * range from "reg", GIC INTIDs from "interrupts" (GIC binding: cell 0 is
 * 0 for an SPI, 1 for a PPI; cell 1 is the number), SMMU StreamIDs from
 * "iommus". This is the demand a hypervisor grant must cover.
 */
/*
 * The GIC INTID of one parsed interrupt, or -1 when its parent is not an
 * Arm GIC or its type is unknown (KD-04). GIC bindings: type 0 SPI
 * (INTID 32 + n), 1 PPI (16 + n), 2 extended SPI (4096 + n), 3 extended
 * PPI (1056 + n).
 */
static int kdal_dt_gic_intid(const struct of_phandle_args *args)
{
	static const unsigned int base[] = { 32, 16, 4096, 1056 };

	if (!args->np || args->args_count < 2 ||
	    !(of_device_is_compatible(args->np, "arm,gic-v3") ||
	      of_device_is_compatible(args->np, "arm,gic-400") ||
	      of_device_is_compatible(args->np, "arm,cortex-a15-gic")))
		return -1;
	if (args->args[0] >= ARRAY_SIZE(base))
		return -1;
	return base[args->args[0]] + args->args[1];
}

static void kdal_dt_demand(struct device_node *np, const struct resource *res,
			   struct kdal_demand *d)
{
	struct of_phandle_args args;
	int i;

	d->base = res->start;
	d->size = resource_size(res);
	d->attributes = 0x3;	/* FF-A read | write */

	for (i = 0; d->nr_irqs < KDAL_DEMAND_MAX_IRQS; i++) {
		int intid;

		if (of_irq_parse_one(np, i, &args))
			break;
		intid = kdal_dt_gic_intid(&args);
		of_node_put(args.np);
		if (intid < 0) {
			pr_warn("kdal: DT node %pOFn - interrupt %d is not a GIC SPI or PPI, left out of the demand\n",
				np, i);
			continue;
		}
		d->irqs[d->nr_irqs++] = intid;
	}
	for (i = 0; i < KDAL_DEMAND_MAX_STREAMS; i++) {
		if (of_parse_phandle_with_args(np, "iommus", "#iommu-cells", i, &args))
			break;
		if (args.args_count >= 1)
			d->streams[d->nr_streams++] = args.args[0];
		of_node_put(args.np);
	}
}
#endif

/*
 * kdal_devicetree_scan() - scan the DT for KDAL-compatible nodes.
 *
 * Returns 0 on success (including the case where no nodes are found)
 * or a negative errno if the DT walk fails.
 */
int kdal_devicetree_scan(void)
{
#ifdef CONFIG_OF
	struct device_node *np;

	for_each_compatible_node(np, NULL, "kdal,device") {
		struct kdal_dt_entry *entry;
		struct resource res;
		const char *node_name;
		int ret;

		/* status = "disabled": not this partition's device (KD-05) */
		if (!of_device_is_available(np))
			continue;

		ret = of_address_to_resource(np, 0, &res);
		if (ret) {
			pr_warn("kdal: DT node %pOFn - cannot read reg property (%d)\n",
				np, ret);
			continue;
		}

		entry = kzalloc(sizeof(*entry), GFP_KERNEL);
		if (!entry) {
			of_node_put(np);
			/* undo the nodes already registered (KD-10) */
			kdal_devicetree_cleanup();
			return -ENOMEM;
		}

		entry->priv.base = ioremap(res.start, resource_size(&res));
		if (!entry->priv.base) {
			pr_warn("kdal: DT node %pOFn - ioremap failed\n", np);
			kfree(entry);
			continue;
		}
		entry->priv.size = resource_size(&res);

		node_name = of_node_full_name(np);
		strscpy(entry->name, node_name, sizeof(entry->name));

		entry->dev.name = entry->name;
		entry->dev.class_id = KDAL_DEV_CLASS_UNSPEC;
		entry->dev.power_state = KDAL_POWER_OFF;
		entry->dev.priv = &entry->priv;
		entry->dev.backend = kdal_find_backend("generic-platdev");
		kdal_dt_demand(np, &res, &entry->demand);
		entry->dev.demand = &entry->demand;

		ret = kdal_register_device(&entry->dev);
		if (ret) {
			pr_warn("kdal: DT node %s - register failed (%d)\n",
				entry->name, ret);
			iounmap(entry->priv.base);
			kfree(entry);
			continue;
		}

		mutex_lock(&dt_lock);
		list_add_tail(&entry->node, &dt_device_list);
		mutex_unlock(&dt_lock);

		pr_info("kdal: DT device %s @ %pR\n", entry->name, &res);
	}
#endif
	return 0;
}

void kdal_devicetree_cleanup(void)
{
#ifdef CONFIG_OF
	struct kdal_dt_entry *entry, *tmp;

	mutex_lock(&dt_lock);
	list_for_each_entry_safe(entry, tmp, &dt_device_list, node) {
		kdal_unregister_device(&entry->dev);
		iounmap(entry->priv.base);
		list_del(&entry->node);
		kfree(entry);
	}
	mutex_unlock(&dt_lock);
#endif
}
