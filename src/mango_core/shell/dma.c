// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/bitmap.h>

#include "dev_priv.h"
#include "dma.h"

static unsigned long *slot_queue_map(struct mango_core_priv *priv,
				     enum mango_aux_type type,
				     enum dma_data_direction dir)
{
	return priv->slot_queues[type][dir == MANGO_DMA_H2C];
}

static int slot_queue_open(struct mango_core_dev *core,
			   enum mango_aux_type type,
			   const struct mango_shell_slot *slot,
			   enum dma_data_direction dir, int qid)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	int err;

	if (qid >= MANGO_SHELL_QID_MAX)
		return -ERANGE;
	err = mango_core_enable_dma(
		core, dir, qid,
		slot->dma.plan->ops->plan_flags(slot->dma.plan));
	if (err < 0)
		return err;
	set_bit(qid, slot_queue_map(priv, type, dir));
	return 0;
}

static void slot_queue_close(struct mango_core_dev *core,
			     enum mango_aux_type type,
			     enum dma_data_direction dir, int qid)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	if (qid < 0 || qid >= MANGO_SHELL_QID_MAX)
		return;
	if (test_and_clear_bit(qid, slot_queue_map(priv, type, dir)))
		mango_core_disable_dma(core, dir, qid);
}

int mango_core_slot_dma_attach(struct mango_core_dev *core,
			       enum mango_aux_type type, u32 idx,
			       struct mango_shell_dma_attach *out)
{
	const struct mango_shell_slot *slot = mango_core_slot(core, type);
	int err;

	if (!out)
		return -EINVAL;
	memset(out, 0, sizeof(*out));
	out->h2c_qid = out->c2h_qid = -1;
	if (!slot)
		return -EINVAL;
	out->h2c_qid = mango_core_slot_qid(core, type, MANGO_DMA_H2C, idx);
	out->c2h_qid = mango_core_slot_qid(core, type, MANGO_DMA_C2H, idx);
	if (out->h2c_qid < 0 && out->c2h_qid < 0)
		return -EINVAL;

	switch (slot->dma.kind) {
	case MANGO_SHELL_DMA_NONE:
		return 0;
	case MANGO_SHELL_DMA_QDMA:
		break;
	}

	if (out->c2h_qid >= 0) {
		err = slot_queue_open(core, type, slot, MANGO_DMA_C2H,
				      out->c2h_qid);
		if (err)
			return err;
	}
	if (out->h2c_qid >= 0) {
		err = slot_queue_open(core, type, slot, MANGO_DMA_H2C,
				      out->h2c_qid);
		if (err)
			goto close_c2h;
	}

	if (out->c2h_qid >= 0 &&
	    (slot->dma.plan->ops->plan_flags(slot->dma.plan) &
	     MANGO_DMA_PFETCH_ENABLE)) {
		err = mango_core_slot_pfetch_tag(core, type, out->c2h_qid,
						 &out->tag);
		if (err == -ENODEV &&
		    slot->dma.pfetch_pub == MANGO_SHELL_PFETCH_PUB_NONE)
			return 0;
		if (err)
			goto close_both;
		out->has_tag = true;
		out->tag_bits = slot->dma.tag_bits;
	}
	return 0;

close_both:
	slot_queue_close(core, type, MANGO_DMA_H2C, out->h2c_qid);
close_c2h:
	slot_queue_close(core, type, MANGO_DMA_C2H, out->c2h_qid);
	return err;
}
EXPORT_SYMBOL(mango_core_slot_dma_attach);

void mango_core_slot_dma_detach(struct mango_core_dev *core,
				enum mango_aux_type type, u32 idx)
{
	if (!mango_core_slot(core, type))
		return;
	slot_queue_close(core, type, MANGO_DMA_H2C,
			 mango_core_slot_qid(core, type, MANGO_DMA_H2C, idx));
	slot_queue_close(core, type, MANGO_DMA_C2H,
			 mango_core_slot_qid(core, type, MANGO_DMA_C2H, idx));
}
EXPORT_SYMBOL(mango_core_slot_dma_detach);

void mango_shell_slot_dma_detach_all(struct mango_core_dev *core,
				     enum mango_aux_type type)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	const enum dma_data_direction dirs[] = { MANGO_DMA_C2H, MANGO_DMA_H2C };
	int d, qid;

	if (type < 0 || type >= MANGO_AUX_MAX || !priv->dma)
		return;
	for (d = 0; d < ARRAY_SIZE(dirs); d++) {
		unsigned long *map = slot_queue_map(priv, type, dirs[d]);

		for_each_set_bit (qid, map, MANGO_SHELL_QID_MAX) {
			dev_warn(
				core->dev,
				"aux %s left %s queue %d attached; detaching\n",
				mango_shell_aux_name(type),
				dirs[d] == MANGO_DMA_H2C ? "H2C" : "C2H", qid);
			slot_queue_close(core, type, dirs[d], qid);
		}
	}
}

int mango_shell_slot_dma_republish(struct mango_core_dev *core,
				   enum mango_aux_type type)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	const struct mango_shell_slot *slot = mango_core_slot(core, type);
	unsigned long *map;
	u32 qid, tag;
	int err;

	if (!slot || slot->dma.pfetch_pub == MANGO_SHELL_PFETCH_PUB_NONE)
		return 0;
	map = slot_queue_map(priv, type, MANGO_DMA_C2H);
	for_each_set_bit (qid, map, MANGO_SHELL_QID_MAX) {
		err = mango_core_slot_pfetch_tag(core, type, qid, &tag);
		if (err) {
			dev_err(core->dev,
				"aux type %d: C2H queue %u: prefetch tag not re-published (%d)\n",
				type, qid, err);
			return err;
		}
		dev_dbg(core->dev,
			"aux type %d: C2H queue %u: tag %u re-published\n",
			type, qid, tag);
	}
	return 0;
}

int mango_shell_publish_tag(struct mango_core_dev *core, u32 qid, u32 tag)
{
	struct shell_regmap *regmap = &TO_CORE_PRIV(core)->shell_regmap;

	if (!shell_regmap_has_reg(regmap, SHELL_REG_PFCH_TAG))
		return -EOPNOTSUPP;
	return shell_regmap_write_index(regmap, SHELL_REG_PFCH_TAG, qid, tag);
}
