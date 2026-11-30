// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_TRANSPORT_H_
#define _MANGO_CORE_TRANSPORT_H_

#include <export.h>

#define VALUE16_UNDEFINED ((u16)-1)
#define VALUE32_UNDEFINED ((u32)-1)
#define VALUE64_UNDEFINED ((u64)-1)

struct mango_shell_profile;
struct shell_lineage;

#define MANGO_CORE_SLOT_FUNCS 8

#define MANGO_CORE_TO_PCIE(core)                                               \
	(mango_core_use_pcie(core)                                             \
		 ? (container_of(core->dev, struct pci_dev, dev))              \
		 : NULL)

struct mango_core_transport {
	enum mango_core_type type;

	void *data;

	int (*init_dma)(struct mango_core_dev *);
	void (*fini_dma)(struct mango_core_dev *);

	int (*map_registers)(struct mango_core_dev *);
	void (*unmap_registers)(struct mango_core_dev *);

	int (*init_irq)(struct mango_core_dev *);
	void (*fini_irq)(struct mango_core_dev *);
	int (*get_irq)(struct mango_core_dev *, int);

	const char *(*get_hw_addr)(struct mango_core_dev *);
	u32 (*get_hw_port)(struct mango_core_dev *);
	void (*instantiate_params)(struct mango_core_dev *,
				   struct mango_shell_profile *);
	int (*associate)(struct mango_core_dev *);
	const char *(*get_primary_bdf)(struct mango_core_dev *);
	const char *(*get_mgmt_addr)(struct mango_core_dev *);
	u32 (*get_func_id)(struct mango_core_dev *);
	const struct shell_lineage *(*get_shell_lineage)(
		struct mango_core_dev *);
	bool (*match_card)(struct mango_core_dev *, struct pci_dev *);
	int (*get_managers)(struct mango_core_dev *, struct device **, int);
	int (*request_reset)(struct mango_core_dev *);
	int (*request_thermal_remove)(struct mango_core_dev *,
				      const char *reason);

	void (*fence_dma)(struct mango_core_dev *);
	int (*fence_dma_confirm)(struct mango_core_dev *);
};

#endif
