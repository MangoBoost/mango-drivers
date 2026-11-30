// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/kernel.h>

#include "dma/qdma.h"

#define MAX_QDMA_QUEUES_DEFAULT 64
const struct mango_core_qdma_conf mango_core_qdma_conf_default = {
	.conf = { .ops = &mango_core_qdma_ops, .name = "qdma/default" },
	.qsets_max = MAX_QDMA_QUEUES_DEFAULT,
	.qsets_base = -1,
	.msix_qvec_max = 8,
	.mbox_msix_qvec_max = 1,
	.error_msix_qvec_max = 1,
	.user_msix_qvec_max = 5,
	.data_msix_qvec_max = 1,
};
const struct mango_core_qdma_conf mango_core_qdma_conf_bnic = {
	.conf = { .ops = &mango_core_qdma_ops, .name = "qdma/bnic" },
	.qsets_max = MAX_QDMA_QUEUES_DEFAULT,
	.qsets_base = -1,
	.msix_qvec_max = 8,
	.data_msix_qvec_max = 8,
	.skip_msix_setup = true,
};

const struct mango_core_qdma_plan mango_core_qdma_plan_bnic = {
	.plan = { .ops = &mango_core_qdma_ops, .name = "qdma/bnic" },
	.qid_base = 32,
	.qid_per_func = 2,
	.h2c_count = 1,
	.c2h_count = 1,
	.interleaved = true,
	.mm_mode = false,
	.desc_bypass = true,
	.pfetch_bypass = true,
};

static const struct mango_core_qdma_plan *
qplan(const struct mango_core_dma_plan *plan)
{
	return plan ? container_of(plan, struct mango_core_qdma_plan, plan)
		    : NULL;
}

u32 mango_core_qdma_plan_entries(const struct mango_core_dma_plan *plan)
{
	const struct mango_core_qdma_plan *p = qplan(plan);

	return p ? max(p->h2c_count, p->c2h_count) : 0;
}

int mango_core_qdma_plan_qid(const struct mango_core_dma_plan *plan, u16 func,
			     u32 port, enum dma_data_direction dir, u32 idx)
{
	const struct mango_core_qdma_plan *p = qplan(plan);
	u32 count, base;

	if (!p)
		return -EINVAL;
	count = dir == MANGO_DMA_H2C ? p->h2c_count : p->c2h_count;
	base = p->qid_base + p->qid_per_port * port;
	if (idx >= count)
		return -EINVAL;
	if (p->interleaved)
		return base + p->qid_per_func * func + 2 * idx +
		       (dir == MANGO_DMA_H2C);
	return base + idx;
}

u32 mango_core_qdma_plan_qid_top(const struct mango_core_dma_plan *plan,
				 u16 func)
{
	const struct mango_core_qdma_plan *p = qplan(plan);
	u32 ports, top = 0, port, idx;
	int d, q;

	if (!p)
		return 0;
	ports = p->qid_per_port ? 2 : 1;
	for (port = 0; port < ports; port++)
		for (d = 0; d < 2; d++) {
			enum dma_data_direction dir =
				d ? MANGO_DMA_H2C : MANGO_DMA_C2H;

			for (idx = 0;; idx++) {
				q = mango_core_qdma_plan_qid(plan, func, port,
							     dir, idx);
				if (q < 0)
					break;
				top = max_t(u32, top, q + 1);
			}
		}
	return top;
}

unsigned long mango_core_qdma_plan_flags(const struct mango_core_dma_plan *plan)
{
	const struct mango_core_qdma_plan *p = qplan(plan);
	unsigned long flags;

	if (!p)
		return 0;
	flags = p->mm_mode ? MANGO_DMA_MM_MODE : MANGO_DMA_ST_MODE;

	if (p->desc_bypass)
		flags |= MANGO_DMA_DESC_BYPASS;
	if (p->pfetch_bypass)
		flags |= MANGO_DMA_PFETCH_ENABLE | MANGO_DMA_PFETCH_BYPASS;
	return flags;
}
