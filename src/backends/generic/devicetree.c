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
#include <linux/jhash.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>

#ifdef CONFIG_OF
#include <linux/of_address.h>
#endif

#include <kdal/core/kdal.h>
#include <kdal/core/internal.h>
#include <kdal/ioctl.h>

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
	char name[KDAL_NAME_MAX];	/* as the ioctls carry it */
	struct list_head node;
};

static LIST_HEAD(dt_device_list);
static DEFINE_MUTEX(dt_lock);

#ifdef CONFIG_OF
/*
 * The device's name: its node's path without the leading '/', so a node
 * on the root keeps its own name ("kdal-gpio@9030000") and two nodes named
 * alike on two buses differ ("bus-a/dup@0", "bus-b/dup@0"); the node name
 * alone made the second one's registration fail while the demand report
 * listed it (K5-10, docs/a5-kdal-20261229.md). A path too long for a name
 * keeps its last characters and a hash of the whole path after '~'.
 */
static int dt_device_name(struct device_node *np, char *name, size_t size)
{
	char *path = kasprintf(GFP_KERNEL, "%pOF", np);
	const char *p;
	size_t len, keep;

	if (!path)
		return -ENOMEM;
	p = path[0] == '/' && path[1] ? path + 1 : path;
	len = strlen(p);
	keep = size - 1 - 9; /* room for "~" and 8 hex digits */
	if (len < size)
		strscpy(name, p, size);
	else
		snprintf(name, size, "%s~%08x", p + len - keep,
			 jhash(p, len, 0));
	kfree(path);
	return 0;
}

/*
 * One "kdal,device" node: 0 when it is registered or left out with a
 * warning (not MMIO, no mapping), a negative errno to fail the load: no
 * memory, or a name another device already has (K5-10).
 */
static int dt_add_node(struct device_node *np)
{
	struct kdal_dt_entry *entry;
	struct resource res;
	int ret;

	/*
	 * status = "disabled" on the node or any bus above it: not this
	 * partition's device (KD-05); the demand report uses the same test,
	 * so a node it leaves out is never mapped (K5-5)
	 */
	if (!kdal_dt_node_enabled(np))
		return 0;

	/*
	 * reg 0 must be MMIO: an I/O-space or untranslatable range is no
	 * address ioremap() can take (K5-5)
	 */
	if (!kdal_dt_mmio(np, 0, &res)) {
		pr_warn("kdal: DT node %pOF - reg 0 is not an MMIO range\n", np);
		return 0;
	}

	entry = kzalloc(sizeof(*entry), GFP_KERNEL);
	if (!entry)
		return -ENOMEM;
	ret = dt_device_name(np, entry->name, sizeof(entry->name));
	if (ret) {
		kfree(entry);
		return ret;
	}

	entry->priv.base = ioremap(res.start, resource_size(&res));
	if (!entry->priv.base) {
		pr_warn("kdal: DT node %pOF - ioremap failed\n", np);
		kfree(entry);
		return 0;
	}
	entry->priv.size = resource_size(&res);

	entry->dev.name = entry->name;
	entry->dev.class_id = KDAL_DEV_CLASS_UNSPEC;
	entry->dev.power_state = KDAL_POWER_OFF;
	entry->dev.priv = &entry->priv;
	entry->dev.backend = kdal_find_backend("generic-platdev");
	/* its demand is reported with every other node's (src/core/demand.c) */

	ret = kdal_register_device(&entry->dev);
	if (ret) {
		pr_err("kdal: DT node %pOF - register as '%s' failed (%d)\n",
		       np, entry->name, ret);
		iounmap(entry->priv.base);
		kfree(entry);
		return ret;
	}

	mutex_lock(&dt_lock);
	list_add_tail(&entry->node, &dt_device_list);
	mutex_unlock(&dt_lock);

	pr_info("kdal: DT device %s @ %pR\n", entry->name, &res);
	return 0;
}
#endif

/*
 * kdal_devicetree_scan() - scan the DT for KDAL-compatible nodes.
 *
 * Returns 0 on success (including the case where no nodes are found)
 * or a negative errno, with every node registered so far undone (KD-10).
 */
int kdal_devicetree_scan(void)
{
#ifdef CONFIG_OF
	struct device_node *np;
	int ret;

	for_each_compatible_node(np, NULL, "kdal,device") {
		ret = dt_add_node(np);
		if (ret) {
			of_node_put(np);
			kdal_devicetree_cleanup();
			return ret;
		}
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
