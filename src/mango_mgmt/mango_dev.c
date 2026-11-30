// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/device.h>
#include <linux/delay.h>
#include <linux/pm_runtime.h>
#include <linux/srcu.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include <mango_compat/device_class.h>
#include <mango_compat/pci.h>

#include "mango_dev.h"
#include "mango_dev_internal.h"
#include "dev.h"
#include "smi/smi_name.h"
#include "transport/pcie.h"

#define MANGO_DEV_VENDOR_ID MANGO_HW_PCI_VENDOR_ID
#define MANGO_DEV_MAX_BRIDGES 8
#define MANGO_DEV_MAX_FUNCS 16
#define MANGO_DEV_RECOVER_POLL_MS 2000
#define MANGO_DEV_RECOVER_TRIES 30
#define MANGO_DEV_RESET_READY_MS 5000
#define MANGO_DEV_REASSERT_MAX 3
#define MANGO_DEV_REASSERT_EVERY 3
#define MANGO_DEV_SBR_LINK_DOWN_MS 100
#define MANGO_DEV_LINK_WAIT_TRIES 150
#define MANGO_DEV_LINK_WAIT_MS 20

#define MANGO_DEV_MMIO_HWID 0x40000000u
#define MANGO_DEV_MMIO_NODE "soc"
#define MANGO_DEV_COMPAT_PREFIX "mangoboost,"

static struct class *mango_dev_class;
DEFINE_MUTEX(mango_dev_lock);
static DEFINE_MUTEX(mango_dev_discover_lock);
static LIST_HEAD(mango_dev_list);
static LIST_HEAD(mango_dev_cand_list);
static bool mango_dev_stopping;
static const struct mango_dev_reset_ops *mango_dev_reset_ops;
static const struct mango_dev_card_ops *mango_dev_cards;
DEFINE_STATIC_SRCU(mango_dev_ops_srcu);

struct mango_dev_cand {
	struct list_head node;
	enum mango_dev_xport xport;
	char id[MANGO_DEV_ID_LEN];
	u16 vendor;
	u16 device;
	const char *role;
	u16 domain;
	struct pci_dev *bridge;
	u8 sec_bus;
	struct device *dev;
};

static void mango_dev_fmt_bdf(struct pci_dev *pdev, char *buf, size_t len)
{
	snprintf(buf, len, "%04x:%02x:%02x.%x", pci_domain_nr(pdev->bus),
		 pdev->bus->number, PCI_SLOT(pdev->devfn),
		 PCI_FUNC(pdev->devfn));
}

static void mango_dev_node_name(const struct mango_dev *hw, char *buf,
				size_t len)
{
	if (hw->xport == MANGO_DEV_XPORT_MMIO)
		strscpy(buf, MANGO_DEV_MMIO_NODE, len);
	else
		snprintf(buf, len, "%04x:%02x", hw->domain,
			 mango_dev_primary_bus(hw));
}

static struct pci_dev *mango_dev_bdf_to_pdev(const char *bdf)
{
	unsigned int dom, bus, slot, func;

	if (sscanf(bdf, "%x:%x:%x.%x", &dom, &bus, &slot, &func) != 4)
		return NULL;
	return pci_get_domain_bus_and_slot(dom, bus, PCI_DEVFN(slot, func));
}

static struct mango_dev *mango_dev_find_locked(u16 domain, u32 hw_id)
{
	struct mango_dev *hw;

	list_for_each_entry (hw, &mango_dev_list, node)
		if (hw->hw_id == hw_id && hw->domain == domain)
			return hw;
	return NULL;
}

static struct mango_dev_cand *mango_dev_cand_find_locked(const char *bdf)
{
	struct mango_dev_cand *c;

	list_for_each_entry (c, &mango_dev_cand_list, node)
		if (!strcmp(c->id, bdf))
			return c;
	return NULL;
}

static void mango_dev_set_present(struct mango_dev *hw,
				  struct mango_dev_func *f, bool present)
{
	WRITE_ONCE(f->present, present);
	mango_dev_health_sync(hw);
}

static bool mango_dev_func_mark_present_locked(const char *bdf)
{
	struct mango_dev *hw;
	struct mango_dev_func *f;

	list_for_each_entry (hw, &mango_dev_list, node)
		list_for_each_entry (f, &hw->funcs, node)
			if (!strcmp(f->id, bdf)) {
				mango_dev_set_present(hw, f, true);
				return true;
			}
	return false;
}

static const char *mango_dev_role(struct pci_dev *pdev)
{
	const struct mango_mgmt_desc *desc = mango_mgmt_pcie_match(pdev);

	return desc ? desc->role : "sib";
}

static void mango_dev_func_add_locked(struct mango_dev *hw, const char *bdf,
				      const char *role, struct pci_dev *bridge,
				      u8 sec_bus)
{
	struct mango_dev_func *f;

	list_for_each_entry (f, &hw->funcs, node)
		if (!strcmp(f->id, bdf)) {
			strscpy(f->role, role, sizeof(f->role));
			if (f->bridge != bridge) {
				pci_dev_put(f->bridge);
				f->bridge = pci_dev_get(bridge);
			}
			f->sec_bus = sec_bus;
			mango_dev_set_present(hw, f, true);
			return;
		}
	f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f)
		return;
	strscpy(f->id, bdf, sizeof(f->id));
	strscpy(f->role, role, sizeof(f->role));
	f->bridge = pci_dev_get(bridge);
	f->sec_bus = sec_bus;
	list_add_tail(&f->node, &hw->funcs);
	mango_dev_set_present(hw, f, true);
}

static struct mango_dev *mango_dev_bus_owner_locked(u16 domain, u8 bus)
{
	struct mango_dev *hw;
	struct mango_dev_func *f;

	if (!bus)
		return NULL;
	list_for_each_entry (hw, &mango_dev_list, node) {
		if (hw->xport != MANGO_DEV_XPORT_PCI || hw->domain != domain)
			continue;
		list_for_each_entry (f, &hw->funcs, node)
			if (f->sec_bus == bus)
				return hw;
	}
	return NULL;
}

struct mango_dev *mango_dev_find_slot(u16 domain, u8 bus)
{
	struct mango_dev *hw;

	mutex_lock(&mango_dev_lock);
	hw = mango_dev_bus_owner_locked(domain, bus);
	mutex_unlock(&mango_dev_lock);
	return hw;
}

static ssize_t hw_id_show(struct device *dev, struct device_attribute *a,
			  char *buf)
{
	struct mango_dev *hw = dev_get_drvdata(dev);

	return sysfs_emit(buf, "0x%08x\n", hw->hw_id);
}
static DEVICE_ATTR_RO(hw_id);

static ssize_t state_show(struct device *dev, struct device_attribute *a,
			  char *buf)
{
	struct mango_dev *hw = dev_get_drvdata(dev);
	struct mango_dev_func *f;
	bool any_present = false;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &hw->funcs, node)
		any_present |= READ_ONCE(f->present);
	mutex_unlock(&mango_dev_lock);

	return sysfs_emit(buf, "%s\n", any_present ? "ok" : "removed");
}
static DEVICE_ATTR_RO(state);

static ssize_t members_show(struct device *dev, struct device_attribute *a,
			    char *buf)
{
	struct mango_dev *hw = dev_get_drvdata(dev);
	struct mango_dev_func *f;
	int len = 0;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &hw->funcs, node) {
		const char *state =
			READ_ONCE(f->present) ? "present" : "absent";

		if (hw->xport == MANGO_DEV_XPORT_MMIO)
			len += sysfs_emit_at(buf, len, "%-5s %s %s\n", f->role,
					     f->id, state);
		else
			len += sysfs_emit_at(
				buf, len, "%-5s %s bridge=%s sec_bus=%02x %s\n",
				f->role, f->id,
				f->bridge ? pci_name(f->bridge) : "-",
				f->sec_bus, state);
	}
	mutex_unlock(&mango_dev_lock);

	return len;
}
static DEVICE_ATTR_RO(members);

struct mango_dev_anchor_reset {
	bool touched;
	bool asserted;
	bool fenced;
	bool release_err;
	bool link_was_up;
	bool sbr_written;
	bool ld_written;
	bool ld_held;
	u16 ctrl;
};

static bool mango_dev_cfg_read(struct pci_dev *dev, int pos, u16 *val)
{
	return !pci_read_config_word(dev, pos, val) && *val != 0xffff;
}

static bool mango_dev_lnk_read(struct pci_dev *bridge, int pos, u16 *val)
{
	return !pcie_capability_read_word(bridge, pos, val) && *val != 0xffff;
}

static bool mango_dev_link_reported_up(struct pci_dev *bridge)
{
	u32 cap;
	u16 sta;

	if (pcie_capability_read_dword(bridge, PCI_EXP_LNKCAP, &cap) ||
	    cap == ~0U || !(cap & PCI_EXP_LNKCAP_DLLLARC))
		return false;
	return mango_dev_lnk_read(bridge, PCI_EXP_LNKSTA, &sta) &&
	       (sta & PCI_EXP_LNKSTA_DLLLA);
}

static void mango_dev_note_link_down(struct pci_dev *bridge,
				     struct mango_dev_anchor_reset *r)
{
	u16 sta;

	if (r->fenced || !r->asserted || !r->link_was_up)
		return;
	if (mango_dev_lnk_read(bridge, PCI_EXP_LNKSTA, &sta) &&
	    !(sta & PCI_EXP_LNKSTA_DLLLA))
		r->fenced = true;
}

static void mango_dev_sbr_set(struct pci_dev *bridge,
			      struct mango_dev_anchor_reset *r)
{
	u16 now;

	if (!mango_dev_cfg_read(bridge, PCI_BRIDGE_CONTROL, &r->ctrl)) {
		pci_warn(
			bridge,
			"mango_dev: bus %02x not reset: Bridge Control could not be read\n",
			bridge->subordinate->number);
		return;
	}
	r->touched = true;
	r->sbr_written = true;
	if (pci_write_config_word(bridge, PCI_BRIDGE_CONTROL,
				  r->ctrl | PCI_BRIDGE_CTL_BUS_RESET)) {
		pci_warn(
			bridge,
			"mango_dev: bus %02x reset not confirmed: Secondary Bus Reset write failed\n",
			bridge->subordinate->number);
		return;
	}
	if (mango_dev_cfg_read(bridge, PCI_BRIDGE_CONTROL, &now) &&
	    (now & PCI_BRIDGE_CTL_BUS_RESET))
		r->asserted = true;
	else
		pci_warn(
			bridge,
			"mango_dev: bus %02x reset not confirmed: Secondary Bus Reset did not read back set\n",
			bridge->subordinate->number);
}

static void mango_dev_sbr_clear(struct pci_dev *bridge,
				struct mango_dev_anchor_reset *r)
{
	u16 now;

	if (!r->sbr_written)
		return;
	if (!pci_write_config_word(bridge, PCI_BRIDGE_CONTROL,
				   r->ctrl & ~PCI_BRIDGE_CTL_BUS_RESET) &&
	    mango_dev_cfg_read(bridge, PCI_BRIDGE_CONTROL, &now) &&
	    !(now & PCI_BRIDGE_CTL_BUS_RESET))
		return;
	r->release_err = true;
	pci_warn(bridge,
		 "mango_dev: bus %02x: Secondary Bus Reset not seen released\n",
		 bridge->subordinate->number);
}

static void mango_dev_bus_reset(struct pci_dev **bridges, int nb,
				struct mango_dev_anchor_reset *res)
{
	unsigned long t0, deadline;
	bool pending;
	int i;

	for (i = 0; i < nb; i++)
		if (bridges[i]->subordinate)
			res[i].link_was_up =
				mango_dev_link_reported_up(bridges[i]);
	for (i = 0; i < nb; i++)
		if (bridges[i]->subordinate)
			mango_dev_sbr_set(bridges[i], &res[i]);
	for (i = 0; i < nb && !res[i].touched; i++)
		;
	if (i == nb)
		return;

	msleep(2);
	t0 = jiffies;
	deadline = t0 + msecs_to_jiffies(MANGO_DEV_SBR_LINK_DOWN_MS);
	for (;;) {
		pending = false;
		for (i = 0; i < nb; i++) {
			if (!res[i].asserted || !res[i].link_was_up ||
			    res[i].fenced)
				continue;
			mango_dev_note_link_down(bridges[i], &res[i]);
			if (res[i].fenced)
				pci_dbg(bridges[i],
					"mango_dev: link down %ums after the bus reset hold\n",
					jiffies_to_msecs(jiffies - t0));
			else
				pending = true;
		}
		if (!pending || time_after(jiffies, deadline))
			break;
		usleep_range(1000, 2000);
	}

	for (i = 0; i < nb; i++)
		if (bridges[i]->subordinate)
			mango_dev_sbr_clear(bridges[i], &res[i]);
}

struct mango_dev_port_quirk {
	const char *name;
	unsigned int link_disable_ms;
};

static const struct mango_dev_port_quirk mango_dev_brcm_vport = {
	.name = "Broadcom virtual port",
	.link_disable_ms = 2000,
};

static const struct pci_device_id mango_dev_port_quirks[] = {
	{ PCI_DEVICE_SUB(PCI_VENDOR_ID_LSI_LOGIC, PCI_ANY_ID,
			 PCI_VENDOR_ID_LSI_LOGIC, 0x100b),
	  .driver_data = (kernel_ulong_t)&mango_dev_brcm_vport },
	{}
};

static const struct mango_dev_port_quirk *
mango_dev_unit_quirk(struct pci_dev **bridges, int nb)
{
	const struct mango_dev_port_quirk *q = NULL;
	const struct pci_device_id *id;
	int i;

	for (i = 0; i < nb; i++) {
		if (pci_pcie_type(bridges[i]) != PCI_EXP_TYPE_DOWNSTREAM)
			return NULL;
		id = pci_match_id(mango_dev_port_quirks, bridges[i]);
		if (!id || (q && q != (const void *)id->driver_data))
			return NULL;
		q = (const void *)id->driver_data;
	}
	return q;
}

static int mango_dev_link_disable(struct pci_dev *bridge, bool set)
{
	unsigned long flags;
	int ret = -ENODATA;
	u16 lnkctl;

	mango_compat_pcie_cap_lock(bridge, flags);
	if (mango_dev_lnk_read(bridge, PCI_EXP_LNKCTL, &lnkctl)) {
		lnkctl = set ? lnkctl | PCI_EXP_LNKCTL_LD
			     : lnkctl & ~PCI_EXP_LNKCTL_LD;
		ret = pcie_capability_write_word(bridge, PCI_EXP_LNKCTL, lnkctl)
			      ? -EIO
			      : 0;
	}
	mango_compat_pcie_cap_unlock(bridge, flags);
	return ret;
}

static void mango_dev_held_link_reset(struct pci_dev **bridges, int nb,
				      const struct mango_dev_port_quirk *q,
				      struct mango_dev_anchor_reset *res)
{
	u16 lnkctl;
	int ret;
	int i;

	for (i = 0; i < nb; i++)
		if (bridges[i]->subordinate)
			res[i].link_was_up =
				mango_dev_link_reported_up(bridges[i]);
	for (i = 0; i < nb; i++)
		if (bridges[i]->subordinate)
			mango_dev_sbr_set(bridges[i], &res[i]);
	msleep(2);
	for (i = 0; i < nb; i++)
		mango_dev_note_link_down(bridges[i], &res[i]);
	for (i = 0; i < nb; i++) {
		if (!bridges[i]->subordinate)
			continue;
		ret = mango_dev_link_disable(bridges[i], true);
		if (ret == -ENODATA) {
			pci_warn(
				bridges[i],
				"mango_dev: Link Disable not set: Link Control could not be read\n");
			continue;
		}
		res[i].touched = true;
		res[i].ld_written = true;
		if (mango_dev_lnk_read(bridges[i], PCI_EXP_LNKCTL, &lnkctl) &&
		    (lnkctl & PCI_EXP_LNKCTL_LD))
			res[i].ld_held = true;
		else
			pci_warn(bridges[i],
				 "mango_dev: Link Disable not seen set\n");
	}
	for (i = 0; i < nb; i++)
		mango_dev_sbr_clear(bridges[i], &res[i]);

	msleep(q->link_disable_ms);
	for (i = 0; i < nb; i++)
		if (res[i].ld_held)
			mango_dev_note_link_down(bridges[i], &res[i]);
	for (i = 0; i < nb; i++) {
		if (!bridges[i]->subordinate)
			continue;
		if (!res[i].ld_written)
			continue;
		if (!mango_dev_link_disable(bridges[i], false) &&
		    mango_dev_lnk_read(bridges[i], PCI_EXP_LNKCTL, &lnkctl) &&
		    !(lnkctl & PCI_EXP_LNKCTL_LD))
			continue;
		res[i].release_err = true;
		pci_warn(bridges[i],
			 "mango_dev: Link Disable not seen released\n");
	}
	for (i = 0; i < nb && !res[i].asserted; i++)
		;
	if (i < nb)
		pci_info(bridges[0],
			 "mango_dev: %s, bus reset with %ums link disable\n",
			 q->name, q->link_disable_ms);
}

static void mango_dev_drop_foreign(struct pci_dev *bridge)
{
	struct pci_dev *child, *tmp;

	list_for_each_entry_safe (child, tmp, &bridge->subordinate->devices,
				  bus_list) {
		if (child->vendor == MANGO_DEV_VENDOR_ID)
			continue;
		pci_info(child, "mango_dev: removing foreign %04x:%04x\n",
			 child->vendor, child->device);
		pci_stop_and_remove_bus_device(child);
	}
}

static void mango_dev_wait_link(struct pci_dev *bridge)
{
	int i;
	u16 lnksta = 0;

	for (i = 0; i < MANGO_DEV_LINK_WAIT_TRIES; i++) {
		pcie_capability_read_word(bridge, PCI_EXP_LNKSTA, &lnksta);
		if (lnksta & PCI_EXP_LNKSTA_DLLLA)
			return;
		msleep(MANGO_DEV_LINK_WAIT_MS);
	}
	pci_info(
		bridge,
		"mango_dev: link not active %dms after reset; rescan poll continues\n",
		MANGO_DEV_LINK_WAIT_TRIES * MANGO_DEV_LINK_WAIT_MS);
}

static void mango_dev_evict(struct mango_dev *hw,
			    char bdfs[][MANGO_DEV_BDF_LEN], int nf)
{
	int i;

	for (i = 0; i < nf; i++) {
		struct pci_dev *pdev = mango_dev_bdf_to_pdev(bdfs[i]);

		if (!pdev)
			continue;
		if (pdev->vendor == MANGO_DEV_VENDOR_ID)
			pci_stop_and_remove_bus_device(pdev);
		pci_dev_put(pdev);
	}
	mango_dev_fault_evicted(hw);
}

static bool mango_dev_all_present(struct mango_dev *hw)
{
	struct mango_dev_func *f;
	bool all = true;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &hw->funcs, node)
		all &= READ_ONCE(f->present);
	mutex_unlock(&mango_dev_lock);
	return all;
}

static bool mango_dev_bar_cleared(struct pci_dev *pdev)
{
	int i;

	for (i = 0; i < PCI_ROM_RESOURCE; i++) {
		struct resource *r = &pdev->resource[i];
		pci_bus_addr_t addr = pci_bus_address(pdev, i);
		u32 lo = 0, hi = 0;

		if (!(r->flags & IORESOURCE_MEM) ||
		    (r->flags & IORESOURCE_UNSET) || !resource_size(r))
			continue;
		pci_read_config_dword(pdev, PCI_BASE_ADDRESS_0 + 4 * i, &lo);
		if (lo == ~0U)
			return true;
		if (r->flags & IORESOURCE_MEM_64)
			pci_read_config_dword(
				pdev, PCI_BASE_ADDRESS_0 + 4 * i + 4, &hi);
		return (lo & PCI_BASE_ADDRESS_MEM_MASK) !=
			       lower_32_bits(addr) ||
		       hi != upper_32_bits(addr);
	}
	return false;
}

static bool mango_dev_owned_elsewhere_locked(const struct mango_dev *hw,
					     const char *bdf)
{
	struct mango_dev *o;
	struct mango_dev_func *f;

	list_for_each_entry (o, &mango_dev_list, node) {
		if (o == hw)
			continue;
		list_for_each_entry (f, &o->funcs, node)
			if (!strcmp(f->id, bdf))
				return true;
	}
	return false;
}

static void mango_dev_add_bdf(char bdfs[][MANGO_DEV_BDF_LEN], int *nf,
			      const char *id)
{
	int i;

	for (i = 0; i < *nf; i++)
		if (!strcmp(bdfs[i], id))
			return;
	if (*nf < MANGO_DEV_MAX_FUNCS)
		strscpy(bdfs[(*nf)++], id, MANGO_DEV_BDF_LEN);
}

static void mango_dev_add_members(struct mango_dev *hw,
				  char bdfs[][MANGO_DEV_BDF_LEN], int *nf)
{
	struct mango_dev_func *f;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &hw->funcs, node)
		mango_dev_add_bdf(bdfs, nf, f->id);
	mutex_unlock(&mango_dev_lock);
}

static bool mango_dev_bdfs_on_bus(char bdfs[][MANGO_DEV_BDF_LEN], int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct pci_dev *pdev = mango_dev_bdf_to_pdev(bdfs[i]);
		bool ours = pdev && pdev->vendor == MANGO_DEV_VENDOR_ID;

		pci_dev_put(pdev);
		if (!ours)
			return false;
	}
	return true;
}

static bool mango_dev_unbound_or_ours(struct pci_dev *pdev)
{
	static const char *const names[] = { "mango_core", MANGO_MGMT_NAME,
					     SMI_NAME };
	struct device_driver *drv;
	bool ours = false;
	int i;

	if (!device_trylock(&pdev->dev))
		return false;
	drv = pdev->dev.driver;
	for (i = 0; drv && i < ARRAY_SIZE(names); i++)
		ours |= !strcmp(drv->name, names[i]);
	device_unlock(&pdev->dev);
	return !drv || ours;
}

static int mango_dev_sweep_stale(struct mango_dev *hw, bool rescan,
				 char bdfs[][MANGO_DEV_BDF_LEN], int *nf,
				 struct pci_dev **extra)
{
	struct pci_dev *stale[MANGO_DEV_MAX_FUNCS], *pdev = NULL;
	char bdf[MANGO_DEV_BDF_LEN];
	int ns = 0, nx = 0, i, j;

	while ((pdev = pci_get_device(MANGO_DEV_VENDOR_ID, PCI_ANY_ID, pdev))) {
		bool foreign, cleared;

		if (pdev->is_virtfn || pci_domain_nr(pdev->bus) != hw->domain ||
		    pm_runtime_suspended(&pdev->dev) ||
		    ns == MANGO_DEV_MAX_FUNCS)
			continue;
		mango_dev_fmt_bdf(pdev, bdf, sizeof(bdf));
		mutex_lock(&mango_dev_lock);
		foreign = mango_dev_owned_elsewhere_locked(hw, bdf);
		mutex_unlock(&mango_dev_lock);
		if (foreign || !mango_dev_unbound_or_ours(pdev) ||
		    !pci_cfg_access_trylock(pdev))
			continue;
		cleared = mango_dev_bar_cleared(pdev);
		pci_cfg_access_unlock(pdev);
		if (cleared)
			stale[ns++] = pci_dev_get(pdev);
	}

	for (i = 0; i < ns; i++) {
		struct pci_dev *bridge = pci_upstream_bridge(stale[i]);
		const char *how;
		bool tracked;

		for (j = 0; bridge && j < nx; j++)
			if (extra[j] == bridge)
				break;
		if (bridge && j == nx && nx < MANGO_DEV_MAX_BRIDGES)
			extra[nx++] = pci_dev_get(bridge);
		tracked = bridge && j < nx;
		how = !tracked ? "the reset does not rescan it, rescan"
		      : rescan ? "the reset rescans"
			       : "rescan";
		pci_warn(
			stale[i],
			"mango_dev: not in the unit reset's roster but its BARs were cleared, removing; %s %s\n",
			how, bridge ? pci_name(bridge) : "the PCI bus");
		mango_dev_fmt_bdf(stale[i], bdf, sizeof(bdf));
		if (tracked)
			mango_dev_add_bdf(bdfs, nf, bdf);
		pci_stop_and_remove_bus_device(stale[i]);
		pci_dev_put(stale[i]);
	}
	return nx;
}

int mango_dev_reset_remove(struct mango_dev *hw, bool rescan)
{
	struct pci_dev *bridges[MANGO_DEV_MAX_BRIDGES];
	struct pci_dev *extra[MANGO_DEV_MAX_BRIDGES];
	char bdfs[MANGO_DEV_MAX_FUNCS][MANGO_DEV_BDF_LEN];
	struct mango_dev_func *f;
	unsigned long t0 = jiffies;
	struct mango_dev_anchor_reset res[MANGO_DEV_MAX_BRIDGES] = {};
	int nb = 0, nf = 0, nf0 = 0, nsw = 0, nx = 0, i, t, ret;
	int reassert[MANGO_DEV_MAX_BRIDGES] = { 0 };
	const struct mango_dev_port_quirk *quirk;
	const struct mango_dev_reset_ops *ops;
	bool touched = false, asserted = false, eligible = false;
	bool unconfirmed = false, release_failed = false;
	bool reclaim, hot = false, cancelled = false, timedout = false;
	u64 park_seq_limit = 0;
	int srcu_idx, pass;

	mutex_lock(&mango_dev_lock);
	for (pass = 0; pass < 2; pass++) {
		list_for_each_entry (f, &hw->funcs, node) {
			const bool data = !strcmp(f->role, "data");

			if ((pass == 0) != data)
				continue;
			if (f->bridge) {
				for (i = 0; i < nb; i++)
					if (bridges[i] == f->bridge)
						break;
				if (i == nb && nb < MANGO_DEV_MAX_BRIDGES)
					bridges[nb++] = pci_dev_get(f->bridge);
			}
			if (nf < MANGO_DEV_MAX_FUNCS)
				strscpy(bdfs[nf++], f->id, MANGO_DEV_BDF_LEN);
		}
	}
	mutex_unlock(&mango_dev_lock);

	if (!nb)
		return -ENODEV;

	pci_lock_rescan_remove();
	mango_dev_evict(hw, bdfs, nf);

	srcu_idx = srcu_read_lock(&mango_dev_ops_srcu);
	ops = READ_ONCE(mango_dev_reset_ops);
	reclaim = ops && ops->park_seq_now && ops->reclaim_fenced;
	if (reclaim)
		park_seq_limit = ops->park_seq_now();

	quirk = mango_dev_unit_quirk(bridges, nb);
	if (quirk)
		mango_dev_held_link_reset(bridges, nb, quirk, res);
	else
		mango_dev_bus_reset(bridges, nb, res);
	for (i = 0; i < nb; i++) {
		if (!bridges[i]->subordinate) {
			pci_warn(bridges[i],
				 "mango_dev: no secondary bus, not reset\n");
			continue;
		}
		eligible = true;
		touched |= res[i].touched;
		asserted |= res[i].asserted;
		unconfirmed |= !res[i].asserted;
		release_failed |= res[i].release_err;
	}

	for (i = 0; i < nb; i++) {
		if (!res[i].asserted)
			continue;
		if (res[i].fenced) {
			if (reclaim)
				ops->reclaim_fenced(
					pci_domain_nr(bridges[i]->bus),
					bridges[i]->subordinate->number,
					park_seq_limit);
		} else if (res[i].link_was_up) {
			pci_warn(
				bridges[i],
				"mango_dev: bus %02x reset asserted but link down not confirmed; quarantined DMA buffers kept\n",
				bridges[i]->subordinate->number);
		} else {
			pci_info(
				bridges[i],
				"mango_dev: bus %02x link not reported up before the reset; quarantined DMA buffers kept\n",
				bridges[i]->subordinate->number);
		}
	}
	srcu_read_unlock(&mango_dev_ops_srcu, srcu_idx);

	if (rescan && !asserted && eligible)
		dev_warn(
			hw->dev,
			"reset(remove,rescan): rescan skipped because no bus reset was confirmed; members stay removed until a reset or a rescan of the anchor bridges\n");
	rescan = rescan && asserted;

	if (rescan && READ_ONCE(hw->thermal_state) != MANGO_DEV_THERMAL_NONE) {
		dev_warn(
			hw->dev,
			"reset(remove,rescan): rescan skipped because an over-temperature removal was requested\n");
		rescan = false;
		cancelled = true;
	}

	if (touched) {
		msleep(MANGO_DEV_RESET_READY_MS);
		nf0 = nf;
		nx = mango_dev_sweep_stale(hw, rescan, bdfs, &nf, extra);
		nsw = nf;
	}
	pci_unlock_rescan_remove();

	if (rescan) {
		for (t = 0; t < MANGO_DEV_RECOVER_TRIES; t++) {
			if (t)
				msleep(MANGO_DEV_RECOVER_POLL_MS);
			if (READ_ONCE(hw->thermal_state) !=
			    MANGO_DEV_THERMAL_NONE) {
				hot = true;
				break;
			}

			if (!quirk && t && t % MANGO_DEV_REASSERT_EVERY == 0)
				for (i = 0; i < nb; i++) {
					struct mango_dev_anchor_reset rr = {};
					u16 ls = 0;

					if (reassert[i] >=
					    MANGO_DEV_REASSERT_MAX)
						continue;
					pci_lock_rescan_remove();
					pcie_capability_read_word(
						bridges[i], PCI_EXP_LNKSTA,
						&ls);
					if (ls & PCI_EXP_LNKSTA_DLLLA) {
						pci_unlock_rescan_remove();
						continue;
					}
					reassert[i]++;
					pci_warn(
						bridges[i],
						"mango_dev: link down, re-asserting bus reset (%d/%d)\n",
						reassert[i],
						MANGO_DEV_REASSERT_MAX);
					mango_dev_add_members(hw, bdfs, &nf);
					mango_dev_evict(hw, bdfs, nf);
					mango_dev_bus_reset(&bridges[i], 1,
							    &rr);
					pci_unlock_rescan_remove();
					if (bridges[i]->subordinate &&
					    (!rr.asserted || rr.release_err)) {
						unconfirmed |= !rr.asserted;
						release_failed |=
							rr.release_err;
						reassert[i] =
							MANGO_DEV_REASSERT_MAX;
					}
					if (rr.touched)
						mango_dev_wait_link(bridges[i]);
				}

			pci_lock_rescan_remove();
			for (i = 0; i < nb; i++) {
				if (quirk && bridges[i]->subordinate)
					mango_dev_drop_foreign(bridges[i]);
				if (bridges[i]->bus)
					pci_rescan_bus(bridges[i]->bus);
			}
			for (i = 0; i < nx; i++)
				if (extra[i]->bus)
					pci_rescan_bus(extra[i]->bus);
			pci_unlock_rescan_remove();
			if (mango_dev_all_present(hw) &&
			    mango_dev_bdfs_on_bus(bdfs + nf0, nf - nf0))
				break;
		}
		if (hot)
			cancelled = true;
		else
			timedout = t == MANGO_DEV_RECOVER_TRIES;
		if (hot) {
			dev_warn(
				hw->dev,
				"reset(remove,rescan): rescan stopped after %ums because an over-temperature removal was requested\n",
				jiffies_to_msecs(jiffies - t0));
		} else if (timedout) {
			int absent = 0, total = 0, sw_absent = 0;

			mutex_lock(&mango_dev_lock);
			list_for_each_entry (f, &hw->funcs, node) {
				total++;
				if (READ_ONCE(f->present))
					continue;
				absent++;
				dev_warn(
					hw->dev,
					"reset(remove,rescan): member %s(%s) did not come back\n",
					f->id, f->role);
			}
			mutex_unlock(&mango_dev_lock);
			for (i = nf0; i < nsw; i++) {
				if (mango_dev_bdfs_on_bus(&bdfs[i], 1))
					continue;
				sw_absent++;
				dev_warn(
					hw->dev,
					"reset(remove,rescan): swept function %s did not come back\n",
					bdfs[i]);
			}
			dev_warn(
				hw->dev,
				"reset(remove,rescan): timed out after %ums, %d of %d members and %d of %d swept functions absent\n",
				jiffies_to_msecs(jiffies - t0), absent, total,
				sw_absent, nsw - nf0);
		} else {
			dev_info(
				hw->dev,
				"reset(remove,rescan): re-enumerated after %ums\n",
				jiffies_to_msecs(jiffies - t0));
		}
	}

	if (eligible && unconfirmed)
		dev_warn(
			hw->dev,
			"reset(remove): bus reset not confirmed on every anchor, so the card may not have been reset; DMA buffers quarantined on those slots stay held and the aux modules that own them cannot be unloaded. Write the reset attribute again or reboot\n");
	if (eligible && release_failed)
		dev_warn(
			hw->dev,
			"reset(remove): bus reset release not confirmed on every anchor, so a bus may still be held in reset. Write the reset attribute again or reboot\n");
	if (!eligible)
		ret = -ENODEV;
	else if (unconfirmed || release_failed)
		ret = -EIO;
	else if (cancelled)
		ret = -ECANCELED;
	else if (timedout)
		ret = -ETIMEDOUT;
	else
		ret = 0;

	for (i = 0; i < nb; i++)
		pci_dev_put(bridges[i]);
	for (i = 0; i < nx; i++)
		pci_dev_put(extra[i]);
	return ret;
}

static ssize_t reset_store(struct device *dev, struct device_attribute *a,
			   const char *buf, size_t count)
{
	struct mango_dev *hw = dev_get_drvdata(dev);
	char leaf[16], rescan[16];
	bool do_rescan, stopping;
	int ret;

	if (sscanf(buf, "%15s %15s", leaf, rescan) != 2)
		return -EINVAL;
	if (strcmp(leaf, "remove"))
		return -EINVAL;
	if (!strcmp(rescan, "rescan"))
		do_rescan = true;
	else if (!strcmp(rescan, "norescan"))
		do_rescan = false;
	else
		return -EINVAL;

	if (READ_ONCE(mango_dev_stopping))
		goto refuse_unloading;

	mutex_lock(&hw->reset_lock);
	mutex_lock(&mango_dev_lock);
	stopping = mango_dev_stopping;
	mutex_unlock(&mango_dev_lock);
	if (stopping) {
		mutex_unlock(&hw->reset_lock);
		goto refuse_unloading;
	}
	if (mango_dev_reset_claim(hw)) {
		mutex_unlock(&hw->reset_lock);
		dev_warn_ratelimited(
			hw->dev,
			"reset refused: a reset fence holds the unit\n");
		return -EBUSY;
	}
	mango_dev_budget_clear(hw);
	spin_lock(&hw->thermal_lock);
	WRITE_ONCE(hw->thermal_state, MANGO_DEV_THERMAL_NONE);
	spin_unlock(&hw->thermal_lock);
	ret = mango_dev_reset_remove(hw, do_rescan);
	mango_dev_reset_unclaim(hw);
	mutex_lock(&mango_dev_lock);
	mango_dev_health_sync(hw);
	mutex_unlock(&mango_dev_lock);
	mutex_unlock(&hw->reset_lock);
	return ret ? ret : count;

refuse_unloading:
	dev_warn_ratelimited(hw->dev,
			     "reset refused: mango_mgmt is unloading\n");
	return -ESHUTDOWN;
}
static DEVICE_ATTR_WO(reset);

static void mango_dev_thermal_work_fn(struct work_struct *w)
{
	struct mango_dev *hw = container_of(to_delayed_work(w),
					    struct mango_dev, thermal_work);
	char reason[MANGO_DEV_THERMAL_REASON_LEN];
	char name[MANGO_DEV_BDF_LEN];
	bool requested;
	int ret;

	mutex_lock(&hw->reset_lock);
	spin_lock(&hw->thermal_lock);
	requested = hw->thermal_state == MANGO_DEV_THERMAL_REQUESTED;
	strscpy(reason, hw->thermal_reason, sizeof(reason));
	spin_unlock(&hw->thermal_lock);
	if (!requested) {
		hw->thermal_deferred = false;
		mutex_unlock(&hw->reset_lock);
		return;
	}
	if (mango_dev_reset_claim(hw)) {
		mutex_unlock(&hw->reset_lock);
		if (!hw->thermal_deferred)
			dev_warn(
				hw->dev,
				"a reset fence holds the unit -- over-temperature removal waits for it\n");
		hw->thermal_deferred = true;
		queue_delayed_work(
			system_unbound_wq, &hw->thermal_work,
			msecs_to_jiffies(MANGO_DEV_RECOVER_RETRY_MS));
		return;
	}
	hw->thermal_deferred = false;
	mango_dev_node_name(hw, name, sizeof(name));
	dev_crit(
		hw->dev,
		"node %s: %s: removing every function of the card; PCI rescan required after the card cools down\n",
		name, reason);
	ret = mango_dev_reset_remove(hw, false);
	spin_lock(&hw->thermal_lock);
	WRITE_ONCE(hw->thermal_state, MANGO_DEV_THERMAL_REMOVED);
	spin_unlock(&hw->thermal_lock);
	mango_dev_fault_settle_evicted(hw);
	if (ret)
		dev_err(hw->dev,
			"node %s: over-temperature removal failed (%d); the card may still be present -- remove it or write the unit's reset attribute\n",
			name, ret);
	mango_dev_reset_unclaim(hw);
	mutex_lock(&mango_dev_lock);
	mango_dev_health_sync(hw);
	mutex_unlock(&mango_dev_lock);
	mutex_unlock(&hw->reset_lock);
}

int mango_dev_request_thermal_remove(u16 domain, u8 bus, const char *reason)
{
	struct mango_dev *hw = mango_dev_find_slot(domain, bus);
	bool requested, removed, first = false;

	if (!hw)
		return -ENODEV;

	if (!reason)
		reason = "over-temperature";
	spin_lock(&hw->thermal_lock);
	if (hw->thermal_state == MANGO_DEV_THERMAL_NONE) {
		strscpy(hw->thermal_reason, reason, sizeof(hw->thermal_reason));
		WRITE_ONCE(hw->thermal_state, MANGO_DEV_THERMAL_REQUESTED);
		first = true;
	}
	requested = hw->thermal_state == MANGO_DEV_THERMAL_REQUESTED;
	removed = hw->thermal_state == MANGO_DEV_THERMAL_REMOVED;
	spin_unlock(&hw->thermal_lock);

	if (first)
		mango_dev_health_note(hw, reason, "thermal");
	if (removed)
		return -EALREADY;
	if (requested)
		queue_delayed_work(system_unbound_wq, &hw->thermal_work, 0);
	return 0;
}
EXPORT_SYMBOL_GPL(mango_dev_request_thermal_remove);

struct mango_dev *mango_dev_reset_fence(struct device *dev)
{
	struct pci_dev *pdev;
	struct mango_dev *hw;

	if (!dev || !dev_is_pci(dev))
		return NULL;

	pdev = to_pci_dev(dev);
	hw = mango_dev_find_slot(pci_domain_nr(pdev->bus), pdev->bus->number);
	if (!hw)
		return NULL;

	mutex_lock(&hw->fence_lock);
	if (hw->reset_in_flight) {
		mutex_unlock(&hw->fence_lock);
		return ERR_PTR(-EBUSY);
	}
	hw->reset_fences++;
	mutex_unlock(&hw->fence_lock);
	return hw;
}

void mango_dev_reset_unfence(struct mango_dev *hw)
{
	if (!hw)
		return;

	mutex_lock(&hw->fence_lock);
	if (!WARN_ON(!hw->reset_fences))
		hw->reset_fences--;
	mutex_unlock(&hw->fence_lock);
}

static bool mango_dev_reset_fenced(struct mango_dev *hw)
{
	char bdfs[MANGO_DEV_MAX_FUNCS][MANGO_DEV_BDF_LEN];
	struct mango_dev_func *f;
	int nf = 0, i;

	lockdep_assert_held(&hw->fence_lock);
	if (hw->reset_fences)
		return true;
	if (!mango_dev_cards)
		return false;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &hw->funcs, node)
		if (READ_ONCE(f->present) && nf < MANGO_DEV_MAX_FUNCS)
			strscpy(bdfs[nf++], f->id, MANGO_DEV_BDF_LEN);
	mutex_unlock(&mango_dev_lock);

	for (i = 0; i < nf; i++) {
		struct pci_dev *pdev = mango_dev_bdf_to_pdev(bdfs[i]);
		bool busy = pdev && mango_dev_cards->card_busy(&pdev->dev);

		pci_dev_put(pdev);
		if (busy)
			return true;
	}

	return false;
}

int mango_dev_reset_claim(struct mango_dev *hw)
{
	int ret = 0;

	lockdep_assert_held(&hw->reset_lock);
	mutex_lock(&hw->fence_lock);
	if (mango_dev_reset_fenced(hw))
		ret = -EBUSY;
	else
		WRITE_ONCE(hw->reset_in_flight, true);
	mutex_unlock(&hw->fence_lock);
	return ret;
}

void mango_dev_reset_unclaim(struct mango_dev *hw)
{
	mutex_lock(&hw->fence_lock);
	WRITE_ONCE(hw->reset_in_flight, false);
	mutex_unlock(&hw->fence_lock);
}

static struct attribute *mango_dev_dev_attrs[] = {
	&dev_attr_hw_id.attr,
	&dev_attr_state.attr,
	&dev_attr_members.attr,
	&dev_attr_reset.attr,
	NULL,
};

static umode_t mango_dev_dev_attr_visible(struct kobject *kobj,
					  struct attribute *a, int n)
{
	struct mango_dev *hw = dev_get_drvdata(kobj_to_dev(kobj));

	if (a == &dev_attr_reset.attr && hw && hw->xport != MANGO_DEV_XPORT_PCI)
		return 0;
	return a->mode;
}

static const struct attribute_group mango_dev_dev_group = {
	.attrs = mango_dev_dev_attrs,
	.is_visible = mango_dev_dev_attr_visible,
};
static const struct attribute_group *mango_dev_dev_groups[] = {
	&mango_dev_dev_group,
	NULL,
};

static ssize_t bdf_show(struct device *dev, struct device_attribute *a,
			char *buf)
{
	struct mango_dev_cand *c = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", c->id);
}
static DEVICE_ATTR_RO(bdf);

static ssize_t ids_show(struct device *dev, struct device_attribute *a,
			char *buf)
{
	struct mango_dev_cand *c = dev_get_drvdata(dev);

	if (c->xport == MANGO_DEV_XPORT_MMIO)
		return sysfs_emit(buf, "platform\n");
	return sysfs_emit(buf, "%04x:%04x\n", c->vendor, c->device);
}
static DEVICE_ATTR_RO(ids);

static ssize_t cand_state_show(struct device *dev, struct device_attribute *a,
			       char *buf)
{
	return sysfs_emit(buf, "candidate\n");
}
static struct device_attribute dev_attr_cand_state =
	__ATTR(state, 0444, cand_state_show, NULL);

static struct attribute *mango_dev_cand_attrs[] = {
	&dev_attr_bdf.attr,
	&dev_attr_ids.attr,
	&dev_attr_cand_state.attr,
	NULL,
};
ATTRIBUTE_GROUPS(mango_dev_cand);

static void mango_dev_cand_free(struct mango_dev_cand *c);

static void __mango_dev_cand_add(struct pci_dev *pdev)
{
	struct pci_dev *bridge = pci_upstream_bridge(pdev);
	struct mango_dev_cand *c;
	struct mango_dev *owner;
	char bdf[MANGO_DEV_BDF_LEN];
	u16 domain = pci_domain_nr(pdev->bus);
	u8 bus =
		bridge && bridge->subordinate ? bridge->subordinate->number : 0;

	mango_dev_fmt_bdf(pdev, bdf, sizeof(bdf));

	mutex_lock(&mango_dev_lock);
	if (mango_dev_func_mark_present_locked(bdf) ||
	    mango_dev_cand_find_locked(bdf)) {
		mutex_unlock(&mango_dev_lock);
		return;
	}
	owner = mango_dev_bus_owner_locked(domain, bus);
	if (owner) {
		mango_dev_func_add_locked(owner, bdf, mango_dev_role(pdev),
					  bridge, bus);
		mutex_unlock(&mango_dev_lock);
		return;
	}
	mutex_unlock(&mango_dev_lock);

	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return;
	strscpy(c->id, bdf, sizeof(c->id));
	c->vendor = pdev->vendor;
	c->device = pdev->device;
	c->role = mango_dev_role(pdev);
	c->bridge = pci_dev_get(bridge);
	c->sec_bus = bus;
	c->domain = domain;
	c->dev =
		device_create_with_groups(mango_dev_class, NULL, MKDEV(0, 0), c,
					  mango_dev_cand_groups, "%s", c->id);
	if (IS_ERR(c->dev))
		c->dev = NULL;

	mutex_lock(&mango_dev_lock);
	if (mango_dev_func_mark_present_locked(bdf) ||
	    mango_dev_cand_find_locked(bdf)) {
		mutex_unlock(&mango_dev_lock);
		mango_dev_cand_free(c);
		return;
	}
	owner = mango_dev_bus_owner_locked(domain, bus);
	if (owner) {
		mango_dev_func_add_locked(owner, bdf, mango_dev_role(pdev),
					  bridge, bus);
		mutex_unlock(&mango_dev_lock);
		mango_dev_cand_free(c);
		return;
	}
	list_add_tail(&c->node, &mango_dev_cand_list);
	mutex_unlock(&mango_dev_lock);
}

static void mango_dev_cand_add(struct pci_dev *pdev)
{
	mutex_lock(&mango_dev_discover_lock);
	__mango_dev_cand_add(pdev);
	mutex_unlock(&mango_dev_discover_lock);
}

static struct mango_dev_cand *mango_dev_cand_unlink_locked(const char *bdf)
{
	struct mango_dev_cand *c = mango_dev_cand_find_locked(bdf);

	if (c)
		list_del(&c->node);
	return c;
}

static void mango_dev_cand_free(struct mango_dev_cand *c)
{
	if (!c)
		return;
	if (c->dev)
		device_unregister(c->dev);
	pci_dev_put(c->bridge);
	kfree(c);
}

static void mango_dev_cand_remove_id(const char *id)
{
	struct mango_dev_cand *c;
	struct mango_dev *hw;
	struct mango_dev_func *f;

	mutex_lock(&mango_dev_lock);
	c = mango_dev_cand_unlink_locked(id);
	list_for_each_entry (hw, &mango_dev_list, node)
		list_for_each_entry (f, &hw->funcs, node)
			if (!strcmp(f->id, id))
				mango_dev_set_present(hw, f, false);
	mutex_unlock(&mango_dev_lock);
	mango_dev_cand_free(c);
}

static void mango_dev_cand_remove(struct pci_dev *pdev)
{
	char bdf[MANGO_DEV_BDF_LEN];

	mango_dev_fmt_bdf(pdev, bdf, sizeof(bdf));
	mango_dev_cand_remove_id(bdf);
}

int mango_dev_register(struct pci_dev *pdev, u32 hw_id, const char *role)
{
	struct mango_dev *hw, *new_hw = NULL;
	struct mango_dev_cand *promoted, *c, *tc;
	struct pci_dev *bridge;
	char bdf[MANGO_DEV_BDF_LEN];
	LIST_HEAD(absorbed);
	bool created = false;
	u16 domain;
	u8 bus;

	if (!pdev)
		return -EINVAL;
	mango_dev_fmt_bdf(pdev, bdf, sizeof(bdf));
	bridge = pci_upstream_bridge(pdev);
	domain = pci_domain_nr(pdev->bus);
	bus = bridge && bridge->subordinate ? bridge->subordinate->number : 0;

	if (!hw_id)
		hw_id = pci_dev_id(pdev) | 0x80000000u;

	mutex_lock(&mango_dev_lock);
	promoted = mango_dev_cand_unlink_locked(bdf);

	hw = mango_dev_find_locked(domain, hw_id);
	if (!hw) {
		new_hw = kzalloc(sizeof(*new_hw), GFP_KERNEL);
		if (!new_hw) {
			mutex_unlock(&mango_dev_lock);
			mango_dev_cand_free(promoted);
			return -ENOMEM;
		}
		new_hw->hw_id = hw_id;
		new_hw->domain = domain;
		new_hw->xport = MANGO_DEV_XPORT_PCI;
		mutex_init(&new_hw->reset_lock);
		mutex_init(&new_hw->fence_lock);
		spin_lock_init(&new_hw->thermal_lock);
		INIT_DELAYED_WORK(&new_hw->thermal_work,
				  mango_dev_thermal_work_fn);
		INIT_LIST_HEAD(&new_hw->funcs);
		list_add_tail(&new_hw->node, &mango_dev_list);
		hw = new_hw;
		created = true;
	}

	spin_lock(&hw->thermal_lock);
	if (hw->thermal_state == MANGO_DEV_THERMAL_REMOVED)
		WRITE_ONCE(hw->thermal_state, MANGO_DEV_THERMAL_NONE);
	spin_unlock(&hw->thermal_lock);

	mango_dev_func_add_locked(hw, bdf, role ? role : "data", bridge, bus);

	list_for_each_entry_safe (c, tc, &mango_dev_cand_list, node) {
		if (c->sec_bus != bus || c->domain != domain ||
		    c->xport != MANGO_DEV_XPORT_PCI)
			continue;
		list_del(&c->node);
		mango_dev_func_add_locked(hw, c->id, c->role, c->bridge,
					  c->sec_bus);
		list_add_tail(&c->node, &absorbed);
	}
	mutex_unlock(&mango_dev_lock);

	if (created) {
		char name[MANGO_DEV_BDF_LEN];

		mango_dev_node_name(hw, name, sizeof(name));
		hw->dev = device_create_with_groups(mango_dev_class, NULL,
						    MKDEV(0, 0), hw,
						    mango_dev_dev_groups, "%s",
						    name);
		if (IS_ERR(hw->dev)) {
			pr_err("mango_dev: node %s: sysfs create failed (%ld); reset/members unavailable\n",
			       name, PTR_ERR(hw->dev));
			hw->dev = NULL;
		}
		mango_dev_health_create(hw);
	}
	mango_dev_cand_free(promoted);
	list_for_each_entry_safe (c, tc, &absorbed, node) {
		list_del(&c->node);
		mango_dev_cand_free(c);
	}
	mutex_lock(&mango_dev_lock);
	mango_dev_health_sync(hw);
	mutex_unlock(&mango_dev_lock);
	return 0;
}
EXPORT_SYMBOL_GPL(mango_dev_register);

static bool mango_dev_dev_is_mango_plt(struct device *dev)
{
	struct device_node *np = dev->of_node;
	const char *compat;
	int i = 0;

	if (!np)
		return false;
	while (of_property_read_string_index(np, "compatible", i++, &compat) ==
	       0)
		if (!strncmp(compat, MANGO_DEV_COMPAT_PREFIX,
			     strlen(MANGO_DEV_COMPAT_PREFIX)))
			return true;
	return false;
}

static void mango_dev_mmio_role(struct device *dev, char *buf, size_t len)
{
	const char *compat, *suffix;
	int i = 0;

	strscpy(buf, "data", len);
	if (!dev->of_node)
		return;
	while (of_property_read_string_index(dev->of_node, "compatible", i++,
					     &compat) == 0) {
		suffix = strchr(compat, ',');
		if (suffix && *(suffix + 1)) {
			strscpy(buf, suffix + 1, len);
			return;
		}
	}
}

int mango_dev_register_mmio(struct device *dev, const char *role)
{
	struct mango_dev *hw, *new_hw = NULL;
	struct mango_dev_cand *promoted;
	const char *id;
	char role_buf[8];
	bool created = false;

	if (!dev)
		return -EINVAL;
	id = dev_name(dev);
	if (!role) {
		mango_dev_mmio_role(dev, role_buf, sizeof(role_buf));
		role = role_buf;
	}

	mutex_lock(&mango_dev_lock);
	promoted = mango_dev_cand_unlink_locked(id);

	hw = mango_dev_find_locked(0, MANGO_DEV_MMIO_HWID);
	if (!hw) {
		new_hw = kzalloc(sizeof(*new_hw), GFP_KERNEL);
		if (!new_hw) {
			mutex_unlock(&mango_dev_lock);
			mango_dev_cand_free(promoted);
			return -ENOMEM;
		}
		new_hw->hw_id = MANGO_DEV_MMIO_HWID;
		new_hw->xport = MANGO_DEV_XPORT_MMIO;
		mutex_init(&new_hw->reset_lock);
		mutex_init(&new_hw->fence_lock);
		spin_lock_init(&new_hw->thermal_lock);
		INIT_DELAYED_WORK(&new_hw->thermal_work,
				  mango_dev_thermal_work_fn);
		INIT_LIST_HEAD(&new_hw->funcs);
		list_add_tail(&new_hw->node, &mango_dev_list);
		hw = new_hw;
		created = true;
	}
	mango_dev_func_add_locked(hw, id, role, NULL, 0);
	mutex_unlock(&mango_dev_lock);

	if (created) {
		hw->dev = device_create_with_groups(mango_dev_class, NULL,
						    MKDEV(0, 0), hw,
						    mango_dev_dev_groups, "%s",
						    MANGO_DEV_MMIO_NODE);
		if (IS_ERR(hw->dev)) {
			pr_err("mango_dev: node %s: sysfs create failed (%ld); reset/members unavailable\n",
			       MANGO_DEV_MMIO_NODE, PTR_ERR(hw->dev));
			hw->dev = NULL;
		}
	}
	mango_dev_cand_free(promoted);
	return 0;
}
EXPORT_SYMBOL_GPL(mango_dev_register_mmio);

void mango_dev_unregister_mmio(struct device *dev)
{
	struct mango_dev *hw;
	struct mango_dev_func *f;

	if (!dev)
		return;
	mutex_lock(&mango_dev_lock);
	list_for_each_entry (hw, &mango_dev_list, node)
		list_for_each_entry (f, &hw->funcs, node)
			if (!strcmp(f->id, dev_name(dev)))
				mango_dev_set_present(hw, f, false);
	mutex_unlock(&mango_dev_lock);
}
EXPORT_SYMBOL_GPL(mango_dev_unregister_mmio);

static void __mango_dev_cand_add_mmio(struct device *dev)
{
	const char *id = dev_name(dev);
	struct mango_dev_cand *c;

	mutex_lock(&mango_dev_lock);
	if (mango_dev_func_mark_present_locked(id) ||
	    mango_dev_cand_find_locked(id)) {
		mutex_unlock(&mango_dev_lock);
		return;
	}
	mutex_unlock(&mango_dev_lock);

	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return;
	c->xport = MANGO_DEV_XPORT_MMIO;
	strscpy(c->id, id, sizeof(c->id));
	c->dev =
		device_create_with_groups(mango_dev_class, NULL, MKDEV(0, 0), c,
					  mango_dev_cand_groups, "%s", c->id);
	if (IS_ERR(c->dev))
		c->dev = NULL;

	mutex_lock(&mango_dev_lock);
	if (mango_dev_func_mark_present_locked(id) ||
	    mango_dev_cand_find_locked(id)) {
		mutex_unlock(&mango_dev_lock);
		mango_dev_cand_free(c);
		return;
	}
	list_add_tail(&c->node, &mango_dev_cand_list);
	mutex_unlock(&mango_dev_lock);
}

static void mango_dev_cand_add_mmio(struct device *dev)
{
	mutex_lock(&mango_dev_discover_lock);
	__mango_dev_cand_add_mmio(dev);
	mutex_unlock(&mango_dev_discover_lock);
}

void mango_dev_unregister(struct pci_dev *pdev)
{
	struct mango_dev *hw;
	struct mango_dev_func *f;
	char bdf[MANGO_DEV_BDF_LEN];

	if (!pdev)
		return;
	mango_dev_fmt_bdf(pdev, bdf, sizeof(bdf));

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (hw, &mango_dev_list, node)
		list_for_each_entry (f, &hw->funcs, node)
			if (!strcmp(f->id, bdf))
				mango_dev_set_present(hw, f, false);
	mutex_unlock(&mango_dev_lock);
}
EXPORT_SYMBOL_GPL(mango_dev_unregister);

void mango_dev_set_reset_ops(const struct mango_dev_reset_ops *ops)
{
	WRITE_ONCE(mango_dev_reset_ops, ops);
	if (!ops)
		synchronize_srcu(&mango_dev_ops_srcu);
}
EXPORT_SYMBOL_GPL(mango_dev_set_reset_ops);

static int mango_dev_pci_notify(struct notifier_block *nb, unsigned long action,
				void *data)
{
	struct device *dev = data;
	struct pci_dev *pdev;

	if (!dev_is_pci(dev))
		return NOTIFY_DONE;
	pdev = to_pci_dev(dev);
	if (pdev->vendor != MANGO_DEV_VENDOR_ID)
		return NOTIFY_DONE;
	if (pdev->is_virtfn)
		return NOTIFY_DONE;

	switch (action) {
	case BUS_NOTIFY_ADD_DEVICE:
		mango_dev_cand_add(pdev);
		break;
	case BUS_NOTIFY_DEL_DEVICE:
		mango_dev_cand_remove(pdev);
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block mango_dev_pci_nb = {
	.notifier_call = mango_dev_pci_notify,
};

static int mango_dev_plt_notify(struct notifier_block *nb, unsigned long action,
				void *data)
{
	struct device *dev = data;

	if (!mango_dev_dev_is_mango_plt(dev))
		return NOTIFY_DONE;

	switch (action) {
	case BUS_NOTIFY_ADD_DEVICE:
		mango_dev_cand_add_mmio(dev);
		break;
	case BUS_NOTIFY_DEL_DEVICE:
		mango_dev_cand_remove_id(dev_name(dev));
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block mango_dev_plt_nb = {
	.notifier_call = mango_dev_plt_notify,
};

static int mango_dev_seed_plt(struct device *dev, void *unused)
{
	if (mango_dev_dev_is_mango_plt(dev))
		mango_dev_cand_add_mmio(dev);
	return 0;
}

static void mango_dev_seed(void)
{
	struct pci_dev *pdev = NULL;

	while ((pdev = pci_get_device(MANGO_DEV_VENDOR_ID, PCI_ANY_ID, pdev)))
		mango_dev_cand_add(pdev);
	bus_for_each_dev(&platform_bus_type, NULL, NULL, mango_dev_seed_plt);
}

int mango_dev_init(const struct mango_dev_card_ops *cards)
{
	int err;

	mango_dev_cards = cards;
	mango_dev_class = mango_compat_class_create("mango_dev");
	if (IS_ERR(mango_dev_class))
		return PTR_ERR(mango_dev_class);

	err = mango_dev_health_init();
	if (err)
		goto err_class;
	err = bus_register_notifier(&pci_bus_type, &mango_dev_pci_nb);
	if (err)
		goto err_health;
	err = bus_register_notifier(&platform_bus_type, &mango_dev_plt_nb);
	if (err)
		goto err_pci_nb;

	mango_dev_seed();
	pr_info("mango_dev: presence layer loaded\n");
	return 0;

err_pci_nb:
	bus_unregister_notifier(&pci_bus_type, &mango_dev_pci_nb);
err_health:
	mango_dev_health_exit();
err_class:
	class_destroy(mango_dev_class);
	return err;
}

void mango_dev_stop_works(void)
{
	struct mango_dev *hw;

	mutex_lock(&mango_dev_lock);
	WRITE_ONCE(mango_dev_stopping, true);
	list_for_each_entry (hw, &mango_dev_list, node)
		mango_dev_health_stop(hw);
	list_for_each_entry (hw, &mango_dev_list, node) {
		mutex_unlock(&mango_dev_lock);
		cancel_delayed_work_sync(&hw->thermal_work);
		mango_dev_health_cancel(hw);
		mutex_lock(&hw->reset_lock);
		mutex_unlock(&hw->reset_lock);
		mutex_lock(&mango_dev_lock);
	}
	mutex_unlock(&mango_dev_lock);
}

void mango_dev_exit(void)
{
	struct mango_dev *hw;
	struct mango_dev_func *f, *tf;
	struct mango_dev_cand *c;

	bus_unregister_notifier(&platform_bus_type, &mango_dev_plt_nb);
	bus_unregister_notifier(&pci_bus_type, &mango_dev_pci_nb);

	for (;;) {
		mutex_lock(&mango_dev_lock);
		c = list_first_entry_or_null(&mango_dev_cand_list,
					     struct mango_dev_cand, node);
		if (c)
			list_del(&c->node);
		mutex_unlock(&mango_dev_lock);
		if (!c)
			break;
		mango_dev_cand_free(c);
	}

	for (;;) {
		mutex_lock(&mango_dev_lock);
		hw = list_first_entry_or_null(&mango_dev_list, struct mango_dev,
					      node);
		if (hw)
			list_del(&hw->node);
		mutex_unlock(&mango_dev_lock);
		if (!hw)
			break;
		cancel_delayed_work_sync(&hw->thermal_work);
		mango_dev_health_destroy(hw);
		if (hw->dev)
			device_unregister(hw->dev);
		list_for_each_entry_safe (f, tf, &hw->funcs, node) {
			pci_dev_put(f->bridge);
			kfree(f);
		}
		kfree(hw);
	}

	mango_dev_health_exit();
	class_destroy(mango_dev_class);
	pr_info("mango_dev: presence layer unloaded\n");
}
