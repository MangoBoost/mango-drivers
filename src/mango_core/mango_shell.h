// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_SHELL_H_
#define _MANGO_SHELL_H_

#include <linux/bits.h>
#include <export.h>
#include <mango_regmap.h>

struct mango_core_dma_plan;

enum mango_shell_dma_kind {
	MANGO_SHELL_DMA_NONE = 0,
	MANGO_SHELL_DMA_QDMA,
};

enum mango_shell_pfetch_source {
	MANGO_SHELL_PFETCH_SRC_NONE = 0,
	MANGO_SHELL_PFETCH_SRC_QDMA_BAR0,
};

enum mango_shell_pfetch_publish {
	MANGO_SHELL_PFETCH_PUB_NONE = 0,
	MANGO_SHELL_PFETCH_PUB_SHELL_TABLE,
};

struct mango_shell_window {
	struct {
		u32 idx;
		u64 off;
		u64 size;
		bool unused;
	} bar;
};

struct mango_shell_irq_range {
	bool valid;
	u16 start;
	u16 num;
	bool clamp_to_num_irq;
};

struct mango_shell_dma_attach {
	int h2c_qid;
	int c2h_qid;
	u32 tag;
	u8 tag_bits;
	bool has_tag;
};

static inline u32 mango_shell_tag_field(u32 word, u8 tag_bits)
{
	return tag_bits ? word & GENMASK(tag_bits - 1, 0) : 0;
}

static inline u32
mango_shell_dma_tag_field(const struct mango_shell_dma_attach *q)
{
	if (!q->has_tag || !q->tag_bits)
		return 0;
	return q->tag & GENMASK(q->tag_bits - 1, 0);
}

struct mango_shell_slot_dma {
	enum mango_shell_dma_kind kind;
	enum mango_shell_pfetch_source pfetch_src;
	enum mango_shell_pfetch_publish pfetch_pub;
	const struct mango_core_dma_plan *plan;
	u8 tag_bits;
};

struct mango_shell_route {
	u16 func_id;
};

struct mango_shell_slot {
	bool present;
	bool owns_reset;
	struct mango_shell_window win;
	struct mango_shell_irq_range irq;
	struct mango_shell_slot_dma dma;
	struct mango_shell_route route;
	u32 clock_hz;
	u32 link_speed_mbps;
};

bool mango_core_port_mac_addr(struct mango_core_dev *core, u8 mac[6]);

const struct mango_shell_slot *mango_core_slot(struct mango_core_dev *core,
					       enum mango_aux_type type);

bool mango_core_slot_irq_range(struct mango_core_dev *core,
			       enum mango_aux_type type, u16 *start, u16 *num);

int mango_core_slot_qid(struct mango_core_dev *core, enum mango_aux_type type,
			enum dma_data_direction dir, u32 idx);

int mango_core_slot_dma_attach(struct mango_core_dev *core,
			       enum mango_aux_type type, u32 idx,
			       struct mango_shell_dma_attach *out);
void mango_core_slot_dma_detach(struct mango_core_dev *core,
				enum mango_aux_type type, u32 idx);
u32 mango_core_slot_dma_entries(struct mango_core_dev *core,
				enum mango_aux_type type);

struct mango_shell_reset_hooks {
	int (*idle)(void *data);
	int (*reinit)(void *data);
	void *data;
};

int mango_core_slot_reset(struct mango_core_dev *core,
			  enum mango_aux_type type);

int mango_core_slot_reset_with(struct mango_core_dev *core,
			       enum mango_aux_type type,
			       const struct mango_shell_reset_hooks *hooks);

void mango_shell_rebase_groups(struct mango_regcfg_group *groups, u32 n,
			       const struct mango_shell_window *win);

#endif
