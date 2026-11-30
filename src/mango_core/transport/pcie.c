// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/pci.h>
#include <linux/jiffies.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include "pcie.h"
#include "dev.h"
#include "mango_res.h"
#include "dma.h"
#include "shell/profile.h"
#include "pcie_params.h"
#include "pci_ids.h"
#include "regmap/common.h"
#include "mango_dev.h"
#include "mango_mgmt_api.h"

extern char *mango_core_mgmt;
#include "aux.h"

#define MSIX_NAME_MAXLEN (16)

#define PRIMARY_BDF_VALID_FLAG (0x80000000u)
#define PRIMARY_BDF_VALUE_MASK (0xffffu)
#define PRIMARY_BDF_FORMAT_MASK                                                \
	(PRIMARY_BDF_VALID_FLAG | PRIMARY_BDF_VALUE_MASK)
#define PRIMARY_BDF_FMT "%04x:%02x:%02x.%x"
#define PRIMARY_BDF_ARGS(domain, bdf)                                          \
	(domain), PCI_BUS_NUM(bdf), PCI_SLOT(bdf), PCI_FUNC(bdf)

#define TO_PCIE_DATA(core)                                                     \
	((struct mango_core_pcie_data *)core->transport->data)

struct mango_core_pcie_slot {
	int domain;
	unsigned int bus;
	unsigned int slot;
};

struct mango_core_pcie_data {
	struct mango_core_dev *core;
	struct pci_dev *pdev;

	struct msix_entry *msix;
	char msix_name[MAX_IRQ_VECS][MSIX_NAME_MAXLEN];
	int num_vfs;

	void __iomem *bar[MAX_PCIE_BAR];
	u64 bar_addr[MAX_PCIE_BAR];
	size_t bar_size[MAX_PCIE_BAR];

	u32 monitor_bar_idx;
	u64 monitor_bar_off;

	char bdf[16];
	atomic_long_t mgmt_addr;

	atomic_t thermal_remove_requested;

	struct mango_core_pcie_slot param_slot;
	bool has_param_slot;

	atomic_t primary_bdf;
	char primary_bdf_str[16];

	struct mango_core_transport *transport;
};

static int mango_core_pcie_request_reset(struct mango_core_dev *core);
static int mango_core_pcie_request_thermal_remove(struct mango_core_dev *core,
						  const char *reason);

static const struct pci_device_id mango_core_pci_table[] = {
	{ PCI_DEVICE_DATA(MANGOBOOST, BASENIC_V2, MANGO_CORE_TYPE_PF) },
	{
		0,
	}
};

static inline bool pcie_is_eth_class(struct pci_dev *pdev)
{
	return pdev->class & (PCI_CLASS_NETWORK_ETHERNET << 8);
}

static const struct shell_lineage *
mango_core_pcie_get_shell_lineage(struct mango_core_dev *core)
{
	return mango_core_pcie_params_class_lineage(
		mango_core_pcie_find_params_class(
			TO_PCIE_DATA(core)->pdev->device));
}

static void mango_core_pcie_instantiate_params(struct mango_core_dev *core,
					       struct mango_shell_profile *prof)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	struct mango_core_pcie_params params;

	mango_core_pcie_params_resolve(
		mango_core_pcie_find_params_class(pdev->device), &params);
	mango_core_pcie_params_instantiate(&params, core->type,
					   pcie_is_eth_class(pdev), prof);
}

void mango_core_bar_dump(struct mango_core_dev *core, u32 idx, u64 off, u32 len)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	void __iomem *regs;
	size_t size;

	if (unlikely(READ_ONCE(core->dead)))
		return;

	if (unlikely(idx >= MAX_PCIE_BAR)) {
		dev_warn(core->dev, "invalid bar index: %u", idx);
		return;
	}

	regs = data->bar[idx];
	size = data->bar_size[idx];

	if (unlikely(!regs || (off + len > size))) {
		if (core->verbose)
			dev_warn(core->dev, "invalid mmio access: bar%u 0x%llx",
				 idx, off);
		return;
	}

	dev_info(core->dev, "======= BAR %d Dump Begin =======", idx);
	print_hex_dump(KERN_INFO, "", DUMP_PREFIX_OFFSET, 16, 1,
		       (char *)regs + off, len, 0);
	dev_info(core->dev, "======== BAR %d Dump End ========", idx);
}
EXPORT_SYMBOL(mango_core_bar_dump);

u64 mango_core_bar_addr(struct mango_core_dev *core, u32 idx)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	if (unlikely(idx >= MAX_PCIE_BAR)) {
		dev_warn(core->dev, "invalid bar index: %u", idx);
		return 0;
	}

	return data->bar_addr[idx];
}
EXPORT_SYMBOL(mango_core_bar_addr);

size_t mango_core_bar_size(struct mango_core_dev *core, u32 idx)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	if (unlikely(idx >= MAX_PCIE_BAR)) {
		dev_warn(core->dev, "invalid bar index: %u", idx);
		return 0;
	}

	return data->bar_size[idx];
}
EXPORT_SYMBOL(mango_core_bar_size);

void *mango_core_bar_data(struct mango_core_dev *core, u32 idx)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	if (unlikely(idx >= MAX_PCIE_BAR)) {
		dev_warn(core->dev, "invalid bar index: %u", idx);
		return 0;
	}

	return data->bar[idx];
}
EXPORT_SYMBOL(mango_core_bar_data);

static void mango_core_pcie_sentinel(struct mango_core_dev *core,
				     struct pci_dev *pdev)
{
	if (READ_ONCE(core->dead))
		return;

	if (!pci_device_is_present(pdev))
		mango_core_latch_failure_pcie(
			core, 0, "surprise removal / link down (sentinel)");
}

#define DEFINE_BAR_ACCESSOR(width, type, rd, wr, undef)                        \
	void mango_core_bar_write##width(struct mango_core_dev *core, u32 idx, \
					 u64 off, type val)                    \
	{                                                                      \
		struct mango_core_pcie_data *data = TO_PCIE_DATA(core);        \
		void __iomem *regs;                                            \
		size_t size;                                                   \
                                                                               \
		if (unlikely(READ_ONCE(core->dead)))                           \
			return;                                                \
                                                                               \
		if (unlikely(core->verbose))                                   \
			dev_info(core->dev,                                    \
				 "%s: idx(%u) off(0x%llx) val(0x%llx)",        \
				 __func__, idx, off, (u64)val);                \
                                                                               \
		if (unlikely(idx >= MAX_PCIE_BAR)) {                           \
			dev_warn(core->dev, "invalid bar index: %u", idx);     \
			return;                                                \
		}                                                              \
                                                                               \
		regs = data->bar[idx];                                         \
		size = data->bar_size[idx];                                    \
		if (unlikely(!regs || (off + sizeof(type) > size))) {          \
			if (core->verbose)                                     \
				dev_warn(core->dev,                            \
					 "invalid mmio access: bar%u 0x%llx",  \
					 idx, off);                            \
			return;                                                \
		}                                                              \
                                                                               \
		wr(val, regs + off);                                           \
                                                                               \
		if (unlikely(core->verbose))                                   \
			dev_info(core->dev, "[BAR-%u][WR] 0x%llx: 0x%llx",     \
				 idx, off, (u64)val);                          \
	}                                                                      \
	EXPORT_SYMBOL(mango_core_bar_write##width);                            \
                                                                               \
	type mango_core_bar_read##width(struct mango_core_dev *core, u32 idx,  \
					u64 off)                               \
	{                                                                      \
		struct mango_core_pcie_data *data = TO_PCIE_DATA(core);        \
		void __iomem *regs;                                            \
		size_t size;                                                   \
		type val;                                                      \
                                                                               \
		if (unlikely(READ_ONCE(core->dead)))                           \
			return undef;                                          \
                                                                               \
		if (unlikely(core->verbose))                                   \
			dev_info(core->dev, "%s: idx(%u) off(0x%llx)",         \
				 __func__, idx, off);                          \
                                                                               \
		if (unlikely(idx >= MAX_PCIE_BAR)) {                           \
			dev_warn(core->dev, "invalid bar index: %u", idx);     \
			return undef;                                          \
		}                                                              \
                                                                               \
		regs = data->bar[idx];                                         \
		size = data->bar_size[idx];                                    \
		if (unlikely(!regs || (off + sizeof(type) > size))) {          \
			if (core->verbose)                                     \
				dev_warn(core->dev,                            \
					 "invalid mmio access: bar%u 0x%llx",  \
					 idx, off);                            \
			return undef;                                          \
		}                                                              \
                                                                               \
		val = rd(regs + off);                                          \
                                                                               \
		if (unlikely(val == (type)(undef)))                            \
			mango_core_pcie_sentinel(core, data->pdev);            \
                                                                               \
		if (unlikely(core->verbose))                                   \
			dev_info(core->dev, "[BAR-%u][RD] 0x%llx: 0x%llx",     \
				 idx, off, (u64)val);                          \
                                                                               \
		return val;                                                    \
	}                                                                      \
	EXPORT_SYMBOL(mango_core_bar_read##width)

DEFINE_BAR_ACCESSOR(16, u16, readw, writew, VALUE16_UNDEFINED);
DEFINE_BAR_ACCESSOR(32, u32, readl, writel, VALUE32_UNDEFINED);
DEFINE_BAR_ACCESSOR(64, u64, readq, writeq, VALUE64_UNDEFINED);

static irqreturn_t mango_core_msix_intr_handler(int irq, void *arg)
{
	struct mango_core_pcie_data *data = arg;
	struct mango_core_dev *core = READ_ONCE(data->core);
	int i;

	if (unlikely(!core))
		return IRQ_NONE;

	for (i = 0; i < core->num_irq; i++) {
		if (data->msix[i].vector == irq) {
			mango_core_intr_handler(i, core);
		}
	}

	return IRQ_HANDLED;
}

static void mango_core_pcie_fini_irq(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct msix_entry *msix = data->msix;

	if (msix) {
		int i;

		for (i = 0; i < core->num_irq; i++)
			free_irq(msix[i].vector, data);

		if (core->num_irq > 0)
			pci_disable_msix(data->pdev);

		kfree(msix);
	}

	core->num_irq = 0;
	data->msix = NULL;
}

static int mango_core_pcie_get_irq(struct mango_core_dev *core, int vec)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct msix_entry *msix = data->msix;

	if (msix) {
		if (vec >= core->num_irq)
			return -ERANGE;

		return msix[vec].vector;
	} else {
		return pci_irq_vector(data->pdev, vec);
	}
}

static int mango_core_pcie_init_irq(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	struct device *dev = core->dev;
	int num_vecs;

	num_vecs = pci_msix_vec_count(data->pdev);
	if (num_vecs > MAX_IRQ_VECS) {
		dev_warn(dev,
			 "Too many IRQ vectors, using the default value %d",
			 MAX_IRQ_VECS);
		num_vecs = MAX_IRQ_VECS;
	}

	if (num_vecs > 0 && !pci_dev_msi_enabled(pdev)) {
		struct msix_entry *msix;
		int i, err;

		msix = kzalloc(sizeof(*msix) * num_vecs, GFP_KERNEL);
		if (!msix) {
			core->num_irq = 0;
			return -ENOMEM;
		}

		for (i = 0; i < num_vecs; i++) {
			msix[i].entry = i;
			snprintf(data->msix_name[i], MSIX_NAME_MAXLEN,
				 "mango%d-msix%d", core->dev_idx, i);
		}

		err = pci_enable_msix_range(pdev, msix, num_vecs, num_vecs);
		if (err != num_vecs) {
			dev_err(dev, "Failed to enable MSI-x vectors: %d", err);
			kfree(msix);
			return err;
		}

		data->msix = msix;

		for (i = 0; i < num_vecs; i++) {
			err = request_irq(msix[i].vector,
					  mango_core_msix_intr_handler, 0,
					  data->msix_name[i], data);
			if (err < 0) {
				dev_err(dev,
					"Failed to register %d-th IRQ handler",
					i);
				mango_core_pcie_fini_irq(core);
				return err;
			}

			core->num_irq++;
		}
	} else {
		core->num_irq = num_vecs;
	}

	return 0;
}

static int mango_core_pcie_map_registers(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	resource_size_t start, size;
	void __iomem *regs;
	int i, err;

	err = pci_enable_device(pdev);
	if (err) {
		dev_err(core->dev, "Failed to enable PCIe device: %d", err);
		return err;
	}

	for (i = 0; i < MAX_PCIE_BAR; i++) {
		regs = pci_iomap(pdev, i, 0);
		if (!regs) {
			if (i == 0) {
				dev_err(core->dev, "Failed to map PCIe BAR0");
				pci_disable_device(pdev);
				return -EINVAL;
			}
			continue;
		}

		start = pci_resource_start(pdev, i);
		size = pci_resource_len(pdev, i);

		dev_info(core->dev, "BAR[%d]: 0x%llx-0x%llx (size: 0x%llx)", i,
			 start, start + size, size);

		data->bar[i] = regs;
		data->bar_addr[i] = start;
		data->bar_size[i] = size;
	}

	return 0;
}

static void mango_core_pcie_unmap_registers(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	int i;

	for (i = 0; i < MAX_PCIE_BAR; i++) {
		if (!data->bar[i])
			continue;

		pci_iounmap(pdev, data->bar[i]);
	}

	pci_disable_device(pdev);
}

static int mango_core_pcie_init_dma(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct device *dev = core->dev;
	struct pci_dev *pdev = data->pdev;
	int err;

	if (!data->pdev)
		return -EINVAL;

	err = pci_enable_device(pdev);
	if (err) {
		dev_err(dev, "Failed to enable PCIe device: %d", err);
		return err;
	}

	err = pci_request_regions(pdev, MANGO_CORE_NAME);
	if (err) {
		dev_err(dev, "Failed to request PCI regions: %d", err);
		goto err_disable_device;
	}

	err = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(MANGO_DMA_ADDR_BITS));
	if (err) {
		dev_err(dev, "Failed to set DMA mask: %d", err);
		goto err_release_regions;
	}

	pci_set_master(pdev);

	return 0;

err_release_regions:
	pci_release_regions(pdev);
err_disable_device:
	pci_disable_device(pdev);

	return err;
}

static void mango_core_pcie_fini_dma(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;

	if (!pdev)
		return;

	pci_release_regions(pdev);
	pci_disable_device(pdev);
	pci_clear_master(pdev);
}

static void mango_core_pcie_fence_saved_state(struct pci_dev *pdev)
{
	u32 old, seen;

	seen = READ_ONCE(pdev->saved_config_space[1]);

	if (!(seen & PCI_COMMAND_MASTER))
		return;

	do {
		old = seen;
		seen = cmpxchg(&pdev->saved_config_space[1], old,
			       old & ~PCI_COMMAND_MASTER);
	} while (seen != old && (seen & PCI_COMMAND_MASTER));
}

static void mango_core_pcie_fence_dma(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	u16 cmd;

	pci_read_config_word(pdev, PCI_COMMAND, &cmd);
	if (cmd & PCI_COMMAND_MASTER)
		pci_write_config_word(pdev, PCI_COMMAND,
				      cmd & ~PCI_COMMAND_MASTER);
	pdev->is_busmaster = 0;

	mango_core_pcie_fence_saved_state(pdev);
}

static int mango_core_pcie_fence_dma_confirm(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	u16 cmd;
	int rc;

	if (!pci_cfg_access_trylock(pdev))
		return -EBUSY;

	mango_core_pcie_fence_saved_state(pdev);

	rc = pci_read_config_word(pdev, PCI_COMMAND, &cmd);
	if (rc == PCIBIOS_SUCCESSFUL && cmd != 0xffff) {
		pci_clear_master(pdev);
		rc = pci_read_config_word(pdev, PCI_COMMAND, &cmd);
	}
	if (rc == PCIBIOS_SUCCESSFUL && cmd != 0xffff)
		rc = (cmd & PCI_COMMAND_MASTER) ? -EIO : 0;
	else
		rc = pci_device_is_present(pdev) ? -EIO : -ENODEV;

	pci_cfg_access_unlock(pdev);

	return rc;
}

static const char *mango_core_pcie_get_hw_addr(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	return &data->bdf[0];
}

static bool primary_bdf_valid(u32 bdf)
{
	return (bdf | PRIMARY_BDF_VALUE_MASK) == PRIMARY_BDF_FORMAT_MASK;
}

static const char *mango_core_pcie_get_primary_bdf(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	const u32 primary_bdf = atomic_read(&data->primary_bdf);

	if (!primary_bdf_valid(primary_bdf))
		return "";

	snprintf(data->primary_bdf_str, sizeof(data->primary_bdf_str),
		 PRIMARY_BDF_FMT,
		 PRIMARY_BDF_ARGS(pci_domain_nr(data->pdev->bus), primary_bdf));
	return data->primary_bdf_str;
}

static u32 mango_core_pcie_get_hw_port(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	return data->pdev->revision;
}

static void mango_core_pcie_own_slot(struct pci_dev *pdev,
				     struct mango_core_pcie_slot *s)
{
	s->domain = pci_domain_nr(pdev->bus);
	s->bus = pdev->bus->number;
	s->slot = PCI_SLOT(pdev->devfn);
}

static int mango_core_pcie_slot_collect(const struct mango_core_pcie_slot *s,
					bool (*match)(struct pci_dev *),
					struct device **found, int max)
{
	int fn, n = 0;

	for (fn = 0; fn != MANGO_CORE_SLOT_FUNCS && n < max; ++fn) {
		struct pci_dev *pdev = pci_get_domain_bus_and_slot(
			s->domain, s->bus, PCI_DEVFN(s->slot, fn));

		if (!pdev)
			continue;
		if (match(pdev))
			found[n++] = &pdev->dev;
		else
			pci_dev_put(pdev);
	}

	return n;
}

static bool mango_core_pcie_slot_managed(const struct mango_core_pcie_slot *s)
{
	struct device *mgr;

	if (!mango_core_pcie_slot_collect(s, mango_mgmt_pcie_manages, &mgr, 1))
		return false;
	put_device(mgr);
	return true;
}

static void mango_core_pcie_parse_mgmt_param(struct mango_core_pcie_data *data)
{
	unsigned int domain, bus, dev, fn;
	struct pci_dev *pdev;

	data->has_param_slot = false;
	if (!mango_core_mgmt || !*mango_core_mgmt)
		return;
	if (sscanf(mango_core_mgmt, "%x:%x:%x.%x", &domain, &bus, &dev, &fn) !=
	    4) {
		pr_warn_once("mango_core: mgmt=%s is not a PCI address\n",
			     mango_core_mgmt);
		return;
	}
	pdev = pci_get_domain_bus_and_slot(domain, bus, PCI_DEVFN(dev, fn));
	if (!pdev || !mango_mgmt_pcie_manages(pdev)) {
		pr_warn_once(
			"mango_core: mgmt=%s names no MangoBoost management function; ignored\n",
			mango_core_mgmt);
		pci_dev_put(pdev);
		return;
	}
	pci_dev_put(pdev);
	data->param_slot.domain = domain;
	data->param_slot.bus = bus;
	data->param_slot.slot = dev;
	data->has_param_slot = true;
}

static bool mango_core_pcie_param_on_card(struct mango_core_pcie_data *data)
{
	const u32 primary_bdf = atomic_read(&data->primary_bdf);
	struct mango_core_pcie_slot own;

	mango_core_pcie_own_slot(data->pdev, &own);
	if (data->param_slot.domain == own.domain &&
	    data->param_slot.bus == own.bus &&
	    data->param_slot.slot == own.slot)
		return true;
	return primary_bdf_valid(primary_bdf) &&
	       data->param_slot.domain == own.domain &&
	       data->param_slot.bus == PCI_BUS_NUM(primary_bdf) &&
	       data->param_slot.slot == PCI_SLOT(primary_bdf);
}

static bool
mango_core_pcie_param_mgmt_slot(const struct mango_core_pcie_data *data,
				struct mango_core_pcie_slot *s)
{
	if (!data->has_param_slot)
		return false;
	*s = data->param_slot;
	return true;
}

static bool mango_core_pcie_mgmt_slot(struct mango_core_dev *core,
				      struct mango_core_pcie_slot *s)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	const u32 primary_bdf = atomic_read(&data->primary_bdf);

	if (mango_core_pcie_param_mgmt_slot(data, s))
		return true;

	mango_core_pcie_own_slot(data->pdev, s);
	if (mango_core_pcie_slot_managed(s))
		return true;

	if (!primary_bdf_valid(primary_bdf))
		return false;

	s->bus = PCI_BUS_NUM(primary_bdf);
	s->slot = PCI_SLOT(primary_bdf);
	return true;
}

static struct pci_dev *
mango_core_pcie_find_mgmt(const struct mango_core_pcie_slot *s)
{
	struct device *mgmt;

	if (!mango_core_pcie_slot_collect(s, mango_mgmt_pcie_is_mgmt, &mgmt, 1))
		return NULL;
	return to_pci_dev(mgmt);
}

static bool mango_core_pcie_match_card(struct mango_core_dev *core,
				       struct pci_dev *dev)
{
	struct mango_core_pcie_slot s;

	if (!dev || !mango_core_pcie_mgmt_slot(core, &s))
		return false;

	return pci_domain_nr(dev->bus) == s.domain &&
	       dev->bus->number == s.bus && PCI_SLOT(dev->devfn) == s.slot;
}

static int mango_core_pcie_get_managers(struct mango_core_dev *core,
					struct device **mgrs, int max)
{
	struct mango_core_pcie_slot s;

	if (!mango_core_pcie_mgmt_slot(core, &s))
		return 0;
	return mango_core_pcie_slot_collect(&s, mango_mgmt_pcie_manages, mgrs,
					    max);
}

static bool mango_core_pcie_is_primary_pf(struct pci_dev *self, u32 bdf)
{
	const struct pci_device_id *id;
	struct pci_dev *pdev;
	bool ok;

	pdev = pci_get_domain_bus_and_slot(pci_domain_nr(self->bus),
					   PCI_BUS_NUM(bdf), bdf & 0xff);
	if (!pdev)
		return false;

	id = pci_match_id(mango_core_pci_table, pdev);
	ok = id && id->driver_data == MANGO_CORE_TYPE_PF && !pdev->is_virtfn &&
	     pdev->revision == 0;
	pci_dev_put(pdev);
	return ok;
}

#define MANGO_CORE_NO_PRIMARY_TIMEOUT_MS (30000)

static bool mango_core_pcie_dev_bound(struct device *dev)
{
	return READ_ONCE(dev->links.status) == DL_DEV_DRIVER_BOUND;
}

struct mango_core_pcie_waiter {
	struct list_head node;
	struct pci_dev *pdev;
	unsigned long since;
	bool attempted;
	bool probed;
};

static LIST_HEAD(mango_core_pcie_waiters);
static DEFINE_MUTEX(mango_core_pcie_waiters_lock);
static bool mango_core_pcie_waiters_closed;
static void mango_core_pcie_waiters_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(mango_core_pcie_waiters_work,
			    mango_core_pcie_waiters_fn);

static struct mango_core_pcie_waiter *
mango_core_pcie_waiter_find(struct pci_dev *pdev)
{
	struct mango_core_pcie_waiter *w;

	list_for_each_entry (w, &mango_core_pcie_waiters, node)
		if (w->pdev == pdev)
			return w;
	return NULL;
}

static void mango_core_pcie_waiter_free(struct mango_core_pcie_waiter *w)
{
	list_del(&w->node);
	pci_dev_put(w->pdev);
	kfree(w);
}

static void mango_core_pcie_waiters_arm(void)
{
	const unsigned long timeout =
		msecs_to_jiffies(MANGO_CORE_NO_PRIMARY_TIMEOUT_MS);
	struct mango_core_pcie_waiter *w;
	unsigned long next = 0, now = jiffies;
	bool any = false;

	if (mango_core_pcie_waiters_closed)
		return;
	list_for_each_entry (w, &mango_core_pcie_waiters, node) {
		if (w->attempted || w->probed)
			continue;
		if (!any || time_before(w->since + timeout, next))
			next = w->since + timeout;
		any = true;
	}
	if (any)
		mod_delayed_work(system_wq, &mango_core_pcie_waiters_work,
				 time_after(next, now) ? next - now : 0);
}

static bool mango_core_pcie_waiter_expired(struct pci_dev *pdev)
{
	struct mango_core_pcie_waiter *w;
	bool expired = false;

	mutex_lock(&mango_core_pcie_waiters_lock);
	w = mango_core_pcie_waiter_find(pdev);
	if (w) {
		expired = time_after_eq(
			jiffies,
			w->since + msecs_to_jiffies(
					   MANGO_CORE_NO_PRIMARY_TIMEOUT_MS));
	} else if (!mango_core_pcie_waiters_closed) {
		w = kzalloc(sizeof(*w), GFP_KERNEL);
		if (w) {
			w->pdev = pci_dev_get(pdev);
			w->since = jiffies;
			list_add_tail(&w->node, &mango_core_pcie_waiters);
			mango_core_pcie_waiters_arm();
		}
	}
	mutex_unlock(&mango_core_pcie_waiters_lock);
	return expired;
}

static void mango_core_pcie_waiters_fn(struct work_struct *work)
{
	const unsigned long timeout =
		msecs_to_jiffies(MANGO_CORE_NO_PRIMARY_TIMEOUT_MS);
	struct mango_core_pcie_waiter *w, *tmp;
	struct pci_dev *pdev;
	bool probed;

	for (;;) {
		pdev = NULL;
		mutex_lock(&mango_core_pcie_waiters_lock);
		list_for_each_entry (w, &mango_core_pcie_waiters, node) {
			if (w->attempted || w->probed ||
			    time_before(jiffies, w->since + timeout))
				continue;
			w->attempted = true;
			pdev = pci_dev_get(w->pdev);
			break;
		}
		mutex_unlock(&mango_core_pcie_waiters_lock);
		if (!pdev)
			break;
		pci_lock_rescan_remove();
		mutex_lock(&mango_core_pcie_waiters_lock);
		w = mango_core_pcie_waiter_find(pdev);
		probed = !w || w->probed;
		if (w && w->probed)
			w->attempted = false;
		mutex_unlock(&mango_core_pcie_waiters_lock);
		if (!probed && device_is_registered(&pdev->dev) &&
		    !mango_core_pcie_dev_bound(&pdev->dev)) {
			if (device_attach(&pdev->dev) < 0 ||
			    !mango_core_pcie_dev_bound(&pdev->dev))
				pci_warn(pdev, "timed re-probe did not bind\n");
		}
		pci_unlock_rescan_remove();
		pci_dev_put(pdev);
	}

	mutex_lock(&mango_core_pcie_waiters_lock);
	list_for_each_entry_safe (w, tmp, &mango_core_pcie_waiters, node)
		if (w->attempted || !device_is_registered(&w->pdev->dev) ||
		    mango_core_pcie_dev_bound(&w->pdev->dev))
			mango_core_pcie_waiter_free(w);
	mango_core_pcie_waiters_arm();
	mutex_unlock(&mango_core_pcie_waiters_lock);
}

static void mango_core_pcie_waiter_probed(struct pci_dev *pdev, bool ok)
{
	struct mango_core_pcie_waiter *w;

	mutex_lock(&mango_core_pcie_waiters_lock);
	w = mango_core_pcie_waiter_find(pdev);
	if (w && w->probed != ok) {
		w->probed = ok;
		mango_core_pcie_waiters_arm();
	}
	mutex_unlock(&mango_core_pcie_waiters_lock);
}

static void mango_core_pcie_waiter_unbound(struct pci_dev *pdev)
{
	struct mango_core_pcie_waiter *w;

	if (READ_ONCE(pdev->dev.links.status) != DL_DEV_UNBINDING)
		return;
	mutex_lock(&mango_core_pcie_waiters_lock);
	w = mango_core_pcie_waiter_find(pdev);
	if (w)
		mango_core_pcie_waiter_free(w);
	mutex_unlock(&mango_core_pcie_waiters_lock);
}

static void mango_core_pcie_waiters_close(void)
{
	struct mango_core_pcie_waiter *w, *tmp;

	mutex_lock(&mango_core_pcie_waiters_lock);
	mango_core_pcie_waiters_closed = true;
	mutex_unlock(&mango_core_pcie_waiters_lock);

	cancel_delayed_work_sync(&mango_core_pcie_waiters_work);

	mutex_lock(&mango_core_pcie_waiters_lock);
	list_for_each_entry_safe (w, tmp, &mango_core_pcie_waiters, node)
		mango_core_pcie_waiter_free(w);
	mutex_unlock(&mango_core_pcie_waiters_lock);
}

static int mango_core_pcie_secondary_own_anchor(struct mango_core_dev *core,
						u32 own, const char *why)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	atomic_set(&data->primary_bdf, own);
	dev_info(
		core->dev,
		"secondary port: management slot named by mgmt=%s, a unit of its own (%s)\n",
		mango_core_mgmt, why);
	return 0;
}

static int mango_core_pcie_resolve_primary(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct pci_dev *pdev = data->pdev;
	const int domain = pci_domain_nr(pdev->bus);
	const u32 own = PRIMARY_BDF_VALID_FLAG |
			(PRIMARY_BDF_VALUE_MASK & pci_dev_id(pdev));
	const u32 hw_port = mango_core_pcie_get_hw_port(core);
	struct mango_core_pcie_slot s;
	bool named, fallback;
	u32 hw_id;

	if (mango_core_failed(core))
		return -ENODEV;

	named = mango_core_pcie_param_mgmt_slot(data, &s);
	fallback = named && mango_core_dev_shell_needs_mgmt(core);

	if (!hw_port) {
		atomic_set(&data->primary_bdf, own);
		mango_core_dev_hw_id_write(core, own);
		if (named)
			dev_info(
				core->dev,
				"primary port: management slot named by mgmt=%s\n",
				mango_core_mgmt);
		else
			dev_info(core->dev,
				 "primary port: its own management slot\n");
		return 0;
	}

	mango_core_pcie_own_slot(pdev, &s);
	if (mango_core_pcie_slot_managed(&s)) {
		atomic_set(&data->primary_bdf, own);
		dev_info(core->dev,
			 "secondary port: its own management slot\n");
		return 0;
	}

	hw_id = mango_core_dev_hw_id_read(core);
	if (mango_core_failed(core))
		return -ENODEV;

	if (hw_id == VALUE_UNDEFINED) {
		if (fallback)
			return mango_core_pcie_secondary_own_anchor(
				core, own, "no HW_ID register");
		if (mango_core_dev_shell_needs_mgmt(core))
			return dev_err_probe(
				core->dev, -ENODEV,
				"no HW_ID register, and the shell's services live in the management function: load mango_core with mgmt=<its PCI address> to name it\n");
		dev_warn(
			core->dev,
			"no HW_ID register: unassociated, aux devices probe without the card's management functions\n");
		return 0;
	}
	if (!hw_id) {
		if (!mango_core_pcie_waiter_expired(pdev))
			return dev_err_probe(
				core->dev, -EPROBE_DEFER,
				"waiting for the primary port to write HW_ID\n");
		if (fallback)
			return mango_core_pcie_secondary_own_anchor(
				core, own,
				"the primary port never wrote HW_ID");
		if (mango_core_dev_shell_needs_mgmt(core))
			return dev_err_probe(
				core->dev, -ENODEV,
				"timed out after %d ms waiting for the primary port to write HW_ID, and the shell's services live in the management function: load mango_core with mgmt=<its PCI address> to name it\n",
				MANGO_CORE_NO_PRIMARY_TIMEOUT_MS);
		dev_warn(
			core->dev,
			"timed out after %d ms waiting for the primary port to write HW_ID: unassociated; aux devices probe without the card's management functions\n",
			MANGO_CORE_NO_PRIMARY_TIMEOUT_MS);
		return 0;
	}
	if (!primary_bdf_valid(hw_id)) {
		if (fallback)
			return mango_core_pcie_secondary_own_anchor(
				core, own, "HW_ID malformed");
		if (mango_core_dev_shell_needs_mgmt(core))
			return dev_err_probe(
				core->dev, -ENODEV,
				"unexpected HW_ID value 0x%08x, and the shell's services live in the management function: load mango_core with mgmt=<its PCI address> to name it\n",
				hw_id);
		dev_err(core->dev,
			"unexpected HW_ID value 0x%08x: unassociated\n", hw_id);
		return 0;
	}
	if (!mango_core_pcie_is_primary_pf(pdev, hw_id)) {
		if (fallback)
			return mango_core_pcie_secondary_own_anchor(
				core, own, "HW_ID stale");
		if (mango_core_dev_shell_needs_mgmt(core))
			return dev_err_probe(
				core->dev, -ENODEV,
				"HW_ID names " PRIMARY_BDF_FMT
				", not a primary data PF (stale), and the shell's services live in the management function: load mango_core with mgmt=<its PCI address> to name it\n",
				PRIMARY_BDF_ARGS(domain, hw_id));
		dev_warn(core->dev,
			 "HW_ID names " PRIMARY_BDF_FMT
			 ", not a primary data PF (stale): unassociated\n",
			 PRIMARY_BDF_ARGS(domain, hw_id));
		return 0;
	}

	atomic_set(&data->primary_bdf, hw_id);
	dev_info(core->dev,
		 "secondary port: management slot of primary " PRIMARY_BDF_FMT
		 "\n",
		 PRIMARY_BDF_ARGS(domain, hw_id));
	return 0;
}

static int mango_core_pcie_wait_mgmt_service(struct mango_core_dev *core)
{
	enum mango_mgmt_service_state svc;
	struct mango_core_pcie_slot s;
	struct pci_dev *mgmt;

	if (!mango_core_pcie_mgmt_slot(core, &s))
		return dev_err_probe(
			core->dev, -ENODEV,
			"no management slot known for this port (the shell's services live there): load mango_core with mgmt=<its PCI address> to name it\n");
	mgmt = mango_core_pcie_find_mgmt(&s);
	if (!mgmt)
		return dev_err_probe(
			core->dev, -EPROBE_DEFER,
			"no management function in the card's slot yet (the shell's services live there)\n");
	svc = mango_mgmt_pcie_service(mgmt);
	pci_dev_put(mgmt);
	switch (svc) {
	case MANGO_MGMT_SVC_READY:
		return 0;
	case MANGO_MGMT_SVC_UNBOUND:
		return dev_err_probe(
			core->dev, -EPROBE_DEFER,
			"waiting for the card's management function to bind (the shell's services live there)\n");
	case MANGO_MGMT_SVC_DEAD:
		return dev_err_probe(
			core->dev, -EPROBE_DEFER,
			"the card's management function is bound without service; waiting for it to rebind (the shell's services live there)\n");
	case MANGO_MGMT_SVC_FOREIGN:
		return dev_err_probe(
			core->dev, -ENODEV,
			"the card's management function is bound by another driver; the shell cannot be driven\n");
	default:
		return dev_err_probe(
			core->dev, -ENODEV,
			"the card's management function is in no state to serve (%d); the shell cannot be driven\n",
			svc);
	}
}

static int mango_core_pcie_check_named_card(struct mango_core_dev *core)
{
	u32 own = mango_core_dev_hw_id_read(core);
	u32 lent;
	int err;

	if (own == VALUE_UNDEFINED)
		return 0;
	err = mango_core_dev_shell_way_id_read(core, &lent);
	if (err == -EOPNOTSUPP)
		return 0;
	if (err)
		return err;
	if (lent == own)
		return 0;
	own = mango_core_dev_hw_id_read(core);
	if (lent == own)
		return 0;
	dev_warn(
		core->dev,
		"mgmt=%s serves another card (its way %u reads WAY_SHARED_ID 0x%08x, this port 0x%08x): ignored for this port\n",
		mango_core_mgmt, mango_core_pcie_get_hw_port(core), lent, own);
	return -ENXIO;
}

static void mango_core_pcie_forget_addr(struct mango_core_pcie_data *data)
{
	long old = atomic_long_xchg(&data->mgmt_addr, 0);

	kfree((void *)old);
}

static int mango_core_pcie_associate(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct mango_core_pcie_slot s;
	struct pci_dev *mgmt;
	int err;

	err = mango_core_pcie_resolve_primary(core);
	if (err)
		return err;
	if (data->has_param_slot && !mango_core_dev_shell_needs_mgmt(core) &&
	    !mango_core_pcie_param_on_card(data)) {
		dev_warn(
			core->dev,
			"mgmt=%s is in neither this port's slot nor its primary's: ignored for this port\n",
			mango_core_mgmt);
		data->has_param_slot = false;
	}
	if (!mango_core_dev_shell_needs_mgmt(core))
		return 0;
	err = mango_core_pcie_wait_mgmt_service(core);
	if (err || !data->has_param_slot)
		return err;
	err = mango_core_pcie_check_named_card(core);
	if (err != -ENXIO)
		return err;
	data->has_param_slot = false;
	mango_core_pcie_forget_addr(data);
	mango_core_dev_shell_forget_mgmt_addr(core);
	if (!mango_core_pcie_mgmt_slot(core, &s) ||
	    !(mgmt = mango_core_pcie_find_mgmt(&s)))
		return dev_err_probe(
			core->dev, -ENODEV,
			"mgmt=%s is another card's, and the slot topology gives this port holds no management function: reload mango_core with the right address\n",
			mango_core_mgmt);
	pci_dev_put(mgmt);
	return mango_core_pcie_wait_mgmt_service(core);
}

#define MANGO_CORE_PCIE_MGMT_ADDR_LEN 32

static const char *mango_core_pcie_get_addr(struct mango_core_dev *core,
					    atomic_long_t *cached_addr)
{
	long cached_value = atomic_long_read(cached_addr);
	char *new_value = NULL;
	struct mango_core_pcie_slot s;
	struct pci_dev *mgmt;

	if (cached_value)
		return (const char *)cached_value;

	if (!mango_core_pcie_mgmt_slot(core, &s))
		return NULL;

	mgmt = mango_core_pcie_find_mgmt(&s);
	if (!mgmt)
		return NULL;

	new_value = kzalloc(MANGO_CORE_PCIE_MGMT_ADDR_LEN, GFP_KERNEL);
	if (new_value)
		snprintf(new_value, MANGO_CORE_PCIE_MGMT_ADDR_LEN,
			 MANGO_MGMT_PCIE_ADDR_PREFIX "%s", pci_name(mgmt));
	pci_dev_put(mgmt);
	if (!new_value)
		return NULL;

	if (atomic_long_try_cmpxchg(cached_addr, &cached_value,
				    (long)new_value))
		return new_value;

	kfree(new_value);
	return (const char *)cached_value;
}

static const char *mango_core_pcie_get_mgmt_addr(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	return mango_core_pcie_get_addr(core, &data->mgmt_addr);
}

static u32 mango_core_pcie_get_func_id(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);

	return PCI_FUNC(data->pdev->devfn);
}

static void mango_core_pcie_hw_register(struct mango_core_pcie_data *data)
{
	if (!*mango_core_pcie_get_primary_bdf(data->core))
		return;
	mango_dev_register(data->pdev, atomic_read(&data->primary_bdf), "data");
}

static void mango_core_hw_reclaim_fenced(u16 domain, u8 bus, u64 park_seq_limit)
{
	mango_res_dma_release_quarantine_bus(domain, bus, park_seq_limit);
}

static const struct mango_dev_reset_ops mango_core_hw_reset_ops = {
	.park_seq_now = mango_res_park_seq_now,
	.reclaim_fenced = mango_core_hw_reclaim_fenced,
};

static int mango_core_probe_one(struct pci_dev *pdev,
				const struct pci_device_id *id)
{
	struct mango_core_dev *core;
	struct mango_core_transport *transport;
	struct mango_core_pcie_data *data;
	int err;

	id = pci_match_id(mango_core_pci_table, pdev);
	if (!id) {
		dev_warn(
			&pdev->dev,
			"refusing to bind mango_core to %04x:%04x (not a mango_core device; driver_override?)\n",
			pdev->vendor, pdev->device);
		return -ENODEV;
	}

	transport = kzalloc(sizeof(*transport), GFP_KERNEL);
	if (!transport)
		return -ENOMEM;

	data = kzalloc(sizeof(*data), GFP_KERNEL);
	if (!data) {
		err = -ENOMEM;
		goto free_transport;
	}

	data->pdev = pdev;
	mango_core_pcie_parse_mgmt_param(data);

	snprintf(data->bdf, 16, "0000:%02x:%02x.%x", pdev->bus->number,
		 PCI_SLOT(pdev->devfn), PCI_FUNC(pdev->devfn));

	transport->type = id->driver_data;
	transport->init_dma = mango_core_pcie_init_dma;
	transport->fini_dma = mango_core_pcie_fini_dma;
	transport->map_registers = mango_core_pcie_map_registers;
	transport->unmap_registers = mango_core_pcie_unmap_registers;
	transport->init_irq = mango_core_pcie_init_irq;
	transport->fini_irq = mango_core_pcie_fini_irq;
	transport->get_irq = mango_core_pcie_get_irq;
	transport->get_hw_addr = mango_core_pcie_get_hw_addr;
	transport->get_hw_port = mango_core_pcie_get_hw_port;
	transport->instantiate_params = mango_core_pcie_instantiate_params;
	transport->associate = mango_core_pcie_associate;
	transport->get_primary_bdf = mango_core_pcie_get_primary_bdf;
	transport->get_mgmt_addr = mango_core_pcie_get_mgmt_addr;
	transport->get_func_id = mango_core_pcie_get_func_id;
	transport->get_shell_lineage = mango_core_pcie_get_shell_lineage;
	transport->match_card = mango_core_pcie_match_card;
	transport->get_managers = mango_core_pcie_get_managers;
	transport->request_reset = mango_core_pcie_request_reset;
	transport->fence_dma = mango_core_pcie_fence_dma;
	transport->fence_dma_confirm = mango_core_pcie_fence_dma_confirm;
	transport->request_thermal_remove =
		mango_core_pcie_request_thermal_remove;
	transport->data = data;
	data->transport = transport;

	core = mango_core_dev_alloc(&pdev->dev, transport);
	if (!core) {
		err = -ENOMEM;
		goto free_data;
	}

	pci_set_drvdata(pdev, data);

	err = mango_core_dev_init(core);
	if (err < 0) {
		pci_set_drvdata(pdev, NULL);
		goto free_core;
	}

	data->core = core;

	pci_save_state(pdev);

	mango_core_pcie_hw_register(data);

	return 0;

free_core:
	mango_core_dev_free(core);
free_data:
	kfree(data);
free_transport:
	kfree(transport);
	return err;
}

static int mango_core_probe_pcie(struct pci_dev *pdev,
				 const struct pci_device_id *id)
{
	int err = mango_core_probe_one(pdev, id);

	mango_core_pcie_waiter_probed(pdev, !err);
	return err;
}

static void mango_core_remove_one(struct pci_dev *pdev)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);
	struct mango_core_transport *transport;
	struct mango_core_dev *core;
	char *field = NULL;

	mango_core_pcie_waiter_unbound(pdev);

	if (!data) {
		dev_warn(&pdev->dev,
			 "remove called with NULL drvdata (already removed?)");
		return;
	}

	pci_set_drvdata(pdev, NULL);

	mango_dev_unregister(pdev);

	transport = data->transport;
	core = data->core;

	if (core)
		mango_core_dev_free(core);

	field = (char *)atomic_long_xchg(&data->mgmt_addr, 0);
	if (field)
		kfree(field);

	kfree(data);
	kfree(transport);
}

#if defined(CONFIG_PCI_IOV)
static int mango_core_sriov_config(struct pci_dev *pdev, int num_vfs)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);
	struct mango_core_dev *core = data ? data->core : NULL;
	int err;

	if (!core)
		return -ENODEV;

	err = mango_core_dev_sriov_enable(core, num_vfs);
	if (err >= 0)
		data->num_vfs = err;
	else
		dev_err(core->dev, "Failed to enable SR-IOV with %d VFs",
			num_vfs);

	return err;
}
#endif

static void mango_core_pcie_uevent(struct pci_dev *pdev, const char *what,
				   const char *why)
{
	char key[64];
	char event[64];
	char *envp[3] = { key, event, NULL };

	snprintf(key, sizeof(key), "MANGO_EVENT=%s", what);
	snprintf(event, sizeof(event), "MANGO_REASON=%s", why);
	kobject_uevent_env(&pdev->dev.kobj, KOBJ_CHANGE, envp);
}

static const char *mango_fail_source_name(enum mango_fail_source source)
{
	switch (source) {
	case MANGO_FAIL_FROM_QDMA:
		return "qdma";
	case MANGO_FAIL_FROM_PCIE:
		return "pcie";
	case MANGO_FAIL_FROM_AUX:
		return "aux";
	case MANGO_FAIL_FROM_THERMAL:
		return "thermal";
	}
	return "?";
}

static int mango_core_pcie_request_reset(struct mango_core_dev *core)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	struct mango_dev_health_detail detail = {};
	struct mango_core_failure fail;
	const char *reason = "hw fatal fault";

	if (!mango_core_get_failure(core, &fail)) {
		if (fail.summary)
			reason = fail.summary;
		detail.source = mango_fail_source_name(fail.source);
		detail.code = fail.code;
		detail.has_code = true;
		if (fail.source == MANGO_FAIL_FROM_AUX)
			detail.src_aux = mango_aux_type_name(fail.src_aux);
	}

	dev_warn(
		&data->pdev->dev,
		"fatal fault -- escalating to re-enumeration (remove+rescan)\n");
	if (!atomic_read(&data->thermal_remove_requested))
		mango_core_pcie_uevent(data->pdev, "needs_bus_reset",
				       "fatal_needs_reenumeration");
	mango_dev_report_health(pci_domain_nr(data->pdev->bus),
				data->pdev->bus->number, reason, &detail);
	return 0;
}

static int mango_core_pcie_request_thermal_remove(struct mango_core_dev *core,
						  const char *reason)
{
	struct mango_core_pcie_data *data = TO_PCIE_DATA(core);
	int err;

	err = mango_dev_request_thermal_remove(pci_domain_nr(data->pdev->bus),
					       data->pdev->bus->number, reason);
	if (err)
		return err;

	if (!atomic_xchg(&data->thermal_remove_requested, 1))
		mango_core_pcie_uevent(data->pdev, "overtemp_removed",
				       "over_temperature_fatal");
	return 0;
}

static pci_ers_result_t
mango_core_pcie_error_detected(struct pci_dev *pdev, pci_channel_state_t state)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);
	struct mango_core_dev *core = data ? data->core : NULL;

	if (core)
		mango_core_latch_failure_pcie(core, (u32)state,
					      "PCIe AER error_detected");

	if (state == pci_channel_io_perm_failure)
		return PCI_ERS_RESULT_DISCONNECT;

	if (state == pci_channel_io_frozen)
		return PCI_ERS_RESULT_NEED_RESET;

	return PCI_ERS_RESULT_CAN_RECOVER;
}

static pci_ers_result_t mango_core_pcie_slot_reset(struct pci_dev *pdev)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);
	struct mango_core_dev *core = data ? data->core : NULL;

	pci_restore_state(pdev);
	pci_save_state(pdev);

	if (core && mango_core_failed(core))
		mango_core_pcie_fence_dma(core);

	if (core)
		mango_res_dma_release_quarantine(core);

	dev_warn(&pdev->dev,
		 "slot_reset: link reset complete, config restored");

	return PCI_ERS_RESULT_RECOVERED;
}

static void mango_core_pcie_resume(struct pci_dev *pdev)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);
	const struct mango_dev_health_detail aer_detail = {
		.source = mango_fail_source_name(MANGO_FAIL_FROM_PCIE),
	};

	dev_warn(
		&pdev->dev,
		"AER: slot reset complete, but the datapath cannot recover in place -- escalating to re-enumeration\n");
	if (!data || !atomic_read(&data->thermal_remove_requested))
		mango_core_pcie_uevent(pdev, "needs_bus_reset",
				       "aer_needs_reenumeration");
	mango_dev_report_health(pci_domain_nr(pdev->bus), pdev->bus->number,
				"PCIe AER: engine cannot recover in place",
				&aer_detail);
}

static void mango_core_pcie_reset_prepare(struct pci_dev *pdev)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);

	if (data && data->core)
		mango_core_dev_reset_prepare(data->core);
}

static void mango_core_pcie_reset_done(struct pci_dev *pdev)
{
	struct mango_core_pcie_data *data = pci_get_drvdata(pdev);

	if (data && data->core)
		mango_core_dev_reset_done(data->core);
}

static const struct pci_error_handlers mango_core_pcie_err_handlers = {
	.error_detected = mango_core_pcie_error_detected,
	.slot_reset = mango_core_pcie_slot_reset,
	.resume = mango_core_pcie_resume,
	.reset_prepare = mango_core_pcie_reset_prepare,
	.reset_done = mango_core_pcie_reset_done,
};

static struct pci_driver mango_core_pcie_driver = {
	.name = KBUILD_MODNAME,
	.id_table = mango_core_pci_table,
	.probe = mango_core_probe_pcie,
	.remove = mango_core_remove_one,
#if defined(CONFIG_PCI_IOV)
	.sriov_configure = mango_core_sriov_config,
#endif
	.err_handler = &mango_core_pcie_err_handlers,
};

int mango_core_pcie_register()
{
	int err;

	mango_dev_set_reset_ops(&mango_core_hw_reset_ops);

	err = pci_register_driver(&mango_core_pcie_driver);
	if (err) {
		mango_core_pcie_waiters_close();
		mango_dev_set_reset_ops(NULL);
		return err;
	}
	return 0;
}

void mango_core_pcie_unregister()
{
	mango_dev_set_reset_ops(NULL);

	mango_core_pcie_waiters_close();
	pci_unregister_driver(&mango_core_pcie_driver);
}
