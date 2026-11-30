// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DMA_H_
#define _MANGO_CORE_DMA_H_

#include "export.h"
#include "mango_shell.h"

struct mango_core_dma_ops;
struct mango_core_dma_plan;

struct mango_core_dma {
	struct mango_core_dev *core;

	struct mango_core_dma_ops *ops;
	void *ops_data;
};

struct mango_core_pfetch_csr {
	u32 bar;
	u64 set_off;
	u64 get_off;
	u8 tag_bits;
};
extern const struct mango_core_pfetch_csr mango_core_qdma_pfetch_csr;

struct mango_core_dma_ops {
	enum mango_shell_dma_kind kind;
	enum mango_shell_pfetch_source pfetch_src;
	const struct mango_core_pfetch_csr *pfetch_csr;

	u32 (*plan_entries)(const struct mango_core_dma_plan *);
	int (*plan_qid)(const struct mango_core_dma_plan *, u16 func, u32 port,
			enum dma_data_direction dir, u32 idx);
	u32 (*plan_qid_top)(const struct mango_core_dma_plan *, u16 func);
	unsigned long (*plan_flags)(const struct mango_core_dma_plan *);

	int (*init)(void);
	void (*fini)(void);

	bool (*supported)(struct mango_core_dma *);

	int (*alloc)(struct mango_core_dma *);
	void (*free)(struct mango_core_dma *);

	unsigned long (*get_handle)(struct mango_core_dma *);
#if defined(CONFIG_PCI_IOV)
	int (*config_sriov)(struct mango_core_dma *, int);
#endif
	int (*dma_start)(struct mango_core_dma *, enum dma_data_direction, int,
			 unsigned long);
	int (*dma_stop)(struct mango_core_dma *, enum dma_data_direction, int);
};

extern struct mango_core_dma_ops mango_core_qdma_ops;

struct mango_core_dma_conf {
	const struct mango_core_dma_ops *ops;
	const char *name;
};

struct mango_core_dma_plan {
	const struct mango_core_dma_ops *ops;
	const char *name;
};

struct mango_core_dma *mango_core_dma_alloc(struct mango_core_dev *);
void mango_core_dma_free(struct mango_core_dma *);
int mango_core_dma_register(void);
void mango_core_dma_unregister(void);

#endif
