// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/slab.h>

#include "dma.h"

struct mango_core_dma *mango_core_dma_alloc(struct mango_core_dev *core)
{
	struct mango_core_dma *dma;

	dma = kzalloc(sizeof(*dma), GFP_KERNEL);
	if (!dma)
		return NULL;

	dma->core = core;
	dma->ops = &mango_core_qdma_ops;

	if (!dma->ops->supported(dma) || dma->ops->alloc(dma) < 0) {
		kfree(dma);
		return NULL;
	}

	return dma;
}

void mango_core_dma_free(struct mango_core_dma *dma)
{
	dma->ops->free(dma);
	kfree(dma);
}

int mango_core_dma_register(void)
{
	return mango_core_qdma_ops.init();
}

void mango_core_dma_unregister(void)
{
	mango_core_qdma_ops.fini();
}
