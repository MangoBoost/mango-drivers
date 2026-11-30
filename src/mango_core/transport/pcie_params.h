// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_PCIE_PARAMS_H_
#define _MANGO_CORE_PCIE_PARAMS_H_

#include <linux/pci.h>

#include "shell/profile.h"

enum mango_core_pcie_slot_rule {
	MANGO_CORE_PCIE_SLOT_INHERIT = 0,
	MANGO_CORE_PCIE_SLOT_PF,
	MANGO_CORE_PCIE_SLOT_PF_IF_ETH,
};

struct mango_core_pcie_params_class;

struct mango_core_pcie_params {
	char chain[MANGO_SHELL_BUILD_NAME_LEN];
	u16 device;
	const struct shell_lineage *lineage;
	enum mango_device_type product;
	enum mango_core_pcie_slot_rule slot[MANGO_AUX_MAX];
	struct mango_shell_irq_range irq[MANGO_AUX_MAX];
	const struct mango_core_dma_conf *dma;
};

extern const char mango_core_pcie_params_source[];

const struct mango_core_pcie_params_class *
mango_core_pcie_find_params_class(u16 device);

const struct shell_lineage *mango_core_pcie_params_class_lineage(
	const struct mango_core_pcie_params_class *cls);

void mango_core_pcie_params_resolve(
	const struct mango_core_pcie_params_class *cls,
	struct mango_core_pcie_params *params);

void mango_core_pcie_params_instantiate(
	const struct mango_core_pcie_params *params, enum mango_core_type type,
	bool eth_class, struct mango_shell_profile *prof);

#endif
