/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DMA_QDMA_H_
#define _MANGO_CORE_DMA_QDMA_H_

#include <linux/dma-direction.h>

#include "dma.h"

struct mango_core_qdma_conf {
	struct mango_core_dma_conf conf;
	bool rdma_intr;
	u16 qsets_max;
	int qsets_base;
	u16 msix_qvec_max;
	u16 mbox_msix_qvec_max;
	u16 error_msix_qvec_max;
	u16 user_msix_qvec_max;
	u16 data_msix_qvec_max;
	bool skip_msix_setup;
};

extern const struct mango_core_qdma_conf mango_core_qdma_conf_default;
extern const struct mango_core_qdma_conf mango_core_qdma_conf_bnic;

struct mango_core_qdma_plan {
	struct mango_core_dma_plan plan;
	u16 qid_base;
	u16 qid_per_func;
	u16 qid_per_port;
	u16 h2c_count;
	u16 c2h_count;
	bool interleaved;
	bool mm_mode;
	bool desc_bypass;
	bool pfetch_bypass;
};

extern const struct mango_core_qdma_plan mango_core_qdma_plan_bnic;

u32 mango_core_qdma_plan_entries(const struct mango_core_dma_plan *plan);
int mango_core_qdma_plan_qid(const struct mango_core_dma_plan *plan, u16 func,
			     u32 port, enum dma_data_direction dir, u32 idx);
u32 mango_core_qdma_plan_qid_top(const struct mango_core_dma_plan *plan,
				 u16 func);
unsigned long
mango_core_qdma_plan_flags(const struct mango_core_dma_plan *plan);
#endif
