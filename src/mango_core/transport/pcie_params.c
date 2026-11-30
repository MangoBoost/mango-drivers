// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/string.h>

#include "pci_ids.h"
#include "pcie_params.h"
#include "dma/qdma.h"

struct mango_core_pcie_params_class {
	const struct mango_core_pcie_params_class *base;
	u16 device;
	const char *name;
	const struct shell_lineage *lineage;
	enum mango_device_type product;
	enum mango_core_pcie_slot_rule slot[MANGO_AUX_MAX];
	struct mango_shell_irq_range irq[MANGO_AUX_MAX];
	const struct mango_core_dma_conf *dma;
};

const char mango_core_pcie_params_source[] =
	"the BoostX BaseNIC build, PCI device 1f52:2110";

static const struct mango_core_pcie_params_class shell_build = {
	.name = "shell-build",
	.slot = { [MANGO_AUX_NET] = MANGO_CORE_PCIE_SLOT_PF_IF_ETH },
	.dma = &mango_core_qdma_conf_default.conf,
};

static const struct mango_core_pcie_params_class shell_v2_build = {
	.base = &shell_build,
	.name = "shell-v2",
	.lineage = &shell_v2,
};

static const struct mango_core_pcie_params_class basenic_v2 = {
	.base = &shell_v2_build,
	.device = PCI_DEVICE_ID_MANGOBOOST_BASENIC_V2,
	.name = "basenic_v2",
	.product = MANGO_DEVICE_BNIC,
	.slot = { [MANGO_AUX_NET] = MANGO_CORE_PCIE_SLOT_PF },
	.irq = { [MANGO_AUX_NET] = MANGO_SHELL_IRQ_CLAMPED(0, 64) },
	.dma = &mango_core_qdma_conf_bnic.conf,
};

static const struct mango_core_pcie_params_class unknown_id = {
	.base = &shell_build,
	.name = "unknown-id",
};

static const struct mango_core_pcie_params_class
	*const mango_core_pcie_params_classes[] = {
		&basenic_v2,
	};

const struct mango_core_pcie_params_class *
mango_core_pcie_find_params_class(u16 device)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(mango_core_pcie_params_classes); i++)
		if (mango_core_pcie_params_classes[i]->device == device)
			return mango_core_pcie_params_classes[i];
	return &unknown_id;
}

static void
mango_core_pcie_params_apply(const struct mango_core_pcie_params_class *cls,
			     struct mango_core_pcie_params *params)
{
	int i;

	if (cls->base)
		mango_core_pcie_params_apply(cls->base, params);

	if (cls->lineage)
		params->lineage = cls->lineage;
	if (cls->product != MANGO_DEVICE_UNKNOWN)
		params->product = cls->product;
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		if (cls->slot[i] != MANGO_CORE_PCIE_SLOT_INHERIT)
			params->slot[i] = cls->slot[i];
		if (cls->irq[i].valid)
			params->irq[i] = cls->irq[i];
	}
	if (cls->dma)
		params->dma = cls->dma;
}

const struct shell_lineage *mango_core_pcie_params_class_lineage(
	const struct mango_core_pcie_params_class *cls)
{
	for (; cls; cls = cls->base)
		if (cls->lineage)
			return cls->lineage;
	return NULL;
}

static void
mango_core_pcie_params_chain(const struct mango_core_pcie_params_class *cls,
			     char *buf, size_t len)
{
	size_t n = 0;

	for (; cls && n < len; cls = cls->base)
		n += scnprintf(buf + n, len - n, "%s%s", n ? "<" : "",
			       cls->name);
}

void mango_core_pcie_params_resolve(
	const struct mango_core_pcie_params_class *cls,
	struct mango_core_pcie_params *params)
{
	memset(params, 0, sizeof(*params));
	params->device = cls->device;
	mango_core_pcie_params_apply(cls, params);
	mango_core_pcie_params_chain(cls, params->chain, sizeof(params->chain));
}

static bool mango_core_pcie_slot_present(enum mango_core_pcie_slot_rule rule,
					 enum mango_core_type type,
					 bool eth_class)
{
	const bool pf = type == MANGO_CORE_TYPE_PF;

	switch (rule) {
	case MANGO_CORE_PCIE_SLOT_PF:
		return pf;
	case MANGO_CORE_PCIE_SLOT_PF_IF_ETH:
		return pf && eth_class;
	case MANGO_CORE_PCIE_SLOT_INHERIT:
	default:
		return false;
	}
}

void mango_core_pcie_params_instantiate(
	const struct mango_core_pcie_params *params, enum mango_core_type type,
	bool eth_class, struct mango_shell_profile *prof)
{
	int i;

	strscpy(prof->build, params->chain, sizeof(prof->build));
	prof->build_source = mango_core_pcie_params_source;
	prof->product = params->product;
	prof->dma_conf = params->dma;

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		prof->slot[i].present = mango_core_pcie_slot_present(
			params->slot[i], type, eth_class);
		if (params->irq[i].valid)
			prof->slot[i].irq = params->irq[i];
	}
}
