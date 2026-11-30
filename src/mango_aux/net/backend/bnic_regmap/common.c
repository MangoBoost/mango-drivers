// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#include "common.h"
#include <mango_shell.h>

static enum bnic_reg_group bnic_get_reg_group(enum bnic_reg reg)
{
	switch (reg) {
	case BNIC_REG_VERSION:
	case BNIC_REG_FEATURE_MAP:
	case BNIC_REG_DEVICE_CONFIG:
	case BNIC_REG_DRIVER_CONFIG:
	case BNIC_REG_MAX_VIRTQUEUE_PAIRS:
	case BNIC_REG_MAX_MTU:
	case BNIC_REG_RX_PKT_DROP_CTRL:
	case BNIC_REG_RX_PKT_DROP_STATUS:
	case BNIC_REG_CYCLES_PER_USEC:
		return BNIC_REG_GROUP_BNIC;
	case BNIC_REG_VQE_DESC_ADDR_LOW:
	case BNIC_REG_VQE_DESC_ADDR_HIGH:
	case BNIC_REG_VQE_SIZE:
	case BNIC_REG_VQE_MSIX_VECTOR:
	case BNIC_REG_VQE_NOTIFY:
	case BNIC_REG_VQE_QDMA:
	case BNIC_REG_VQE_SHELL:
	case BNIC_REG_VQE_STATUS:
	case BNIC_REG_VQE_IRQ_MAX_USECS:
	case BNIC_REG_VQE_IRQ_MAX_PKTS:
		return BNIC_REG_GROUP_VQE;
	case BNIC_REG_RSS_HASH_KEY:
		return BNIC_REG_GROUP_RSS_HASH_KEY;
	case BNIC_REG_RSS_INDIR:
		return BNIC_REG_GROUP_RSS_INDIR;
	default:
		return BNIC_REG_GROUP_NUM;
	}
}

static u32 bnic_regmap_read_version(struct mango_core_dev *core,
				    const struct mango_shell_window *win)
{
	struct mango_regcfg_group probe = bnic_groups_base[BNIC_REG_GROUP_BNIC];

	mango_shell_rebase_groups(&probe, 1, win);
	return mango_regmap_read(core, &probe,
				 &bnic_regs_base[BNIC_REG_VERSION], 0);
}

int bnic_regmap_init(struct mango_core_dev *core, struct bnic_regmap *regmap)
{
	const struct mango_shell_slot *slot;
	u32 version;

	regmap->core = core;

	slot = mango_core_slot(core, MANGO_AUX_NET);
	if (!slot) {
		dev_err(core->dev, "shell profile has no BaseNIC slot");
		return -ENODEV;
	}
	regmap->win = slot->win;

	version = bnic_regmap_read_version(core, &regmap->win);
	if (version == MANGO_REGMAP_VALUE_UNDEFINED) {
		dev_err(core->dev,
			"BaseNIC VERSION reads 0xffffffff: the slot window is not responding\n");
		return -EIO;
	}
	if (version < BNIC_REGMAP_VERSION_MIN ||
	    !mango_regmap_in_range(
		    version, BNIC_VERSION_MAJOR(BNIC_REGMAP_VERSION_LATEST))) {
		dev_err(core->dev,
			"BaseNIC v%u.%u.%u is not supported by this driver (VERSION 0x%08x; supported v%u.%u.x and later 0.x)\n",
			BNIC_VERSION_MAJOR(version),
			BNIC_VERSION_MINOR(version),
			BNIC_VERSION_PATCH(version), version,
			BNIC_VERSION_MAJOR(BNIC_REGMAP_VERSION_MIN),
			BNIC_VERSION_MINOR(BNIC_REGMAP_VERSION_MIN));
		return -ENODEV;
	}
	regmap->version = version;
	mango_regmap_flatten(bnic_regs_base, BNIC_REG_NUM, bnic_groups_base,
			     BNIC_REG_GROUP_NUM, bnic_patches, bnic_n_patches,
			     regmap->version, regmap->regs, regmap->groups,
			     NULL);
	mango_shell_rebase_groups(regmap->groups, BNIC_REG_GROUP_NUM,
				  &regmap->win);

	dev_info(core->dev, "BNIC regmap v%u.%u.%u",
		 BNIC_VERSION_MAJOR(regmap->version),
		 BNIC_VERSION_MINOR(regmap->version),
		 BNIC_VERSION_PATCH(regmap->version));
	return 0;
}

void bnic_regmap_write(struct bnic_regmap *regmap, enum bnic_reg reg, u32 val)
{
	bnic_regmap_write_index(regmap, reg, 0, val);
}

void bnic_regmap_write_index(struct bnic_regmap *regmap, enum bnic_reg reg,
			     u32 idx, u32 val)
{
	enum bnic_reg_group reg_group;

	if (reg < 0 || reg >= BNIC_REG_NUM)
		return;

	reg_group = bnic_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= BNIC_REG_GROUP_NUM)
		return;

	mango_regmap_write(regmap->core, &regmap->groups[reg_group],
			   &regmap->regs[reg], idx, val);
}

u32 bnic_regmap_read(struct bnic_regmap *regmap, enum bnic_reg reg)
{
	return bnic_regmap_read_index(regmap, reg, 0);
}

u32 bnic_regmap_read_index(struct bnic_regmap *regmap, enum bnic_reg reg,
			   u32 idx)
{
	enum bnic_reg_group reg_group;

	if (reg < 0 || reg >= BNIC_REG_NUM)
		return VALUE_UNDEFINED;

	reg_group = bnic_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= BNIC_REG_GROUP_NUM)
		return VALUE_UNDEFINED;

	return mango_regmap_read(regmap->core, &regmap->groups[reg_group],
				 &regmap->regs[reg], idx);
}

int bnic_regmap_poll(struct bnic_regmap *regmap, enum bnic_reg reg, u32 mask,
		     u32 expect, unsigned int timeout_us)
{
	enum bnic_reg_group reg_group;

	if (reg < 0 || reg >= BNIC_REG_NUM)
		return -EINVAL;

	reg_group = bnic_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= BNIC_REG_GROUP_NUM)
		return -EINVAL;

	return mango_regmap_poll(regmap->core, &regmap->groups[reg_group],
				 &regmap->regs[reg], 0, mask, expect,
				 timeout_us);
}

#define BNIC_REGMAP_RSS_KEY_WORDS_PER_FUNC 16u
#define BNIC_REGMAP_RSS_INDIR_WORDS_PER_FUNC 128u

u32 bnic_regmap_read_rss_key_word(struct bnic_regmap *regmap, u32 word_idx)
{
	u32 func_id = mango_core_get_func_id(regmap->core);
	u32 effective_idx =
		func_id * BNIC_REGMAP_RSS_KEY_WORDS_PER_FUNC + word_idx;
	return bnic_regmap_read_index(regmap, BNIC_REG_RSS_HASH_KEY,
				      effective_idx);
}

u32 bnic_regmap_read_rss_indir(struct bnic_regmap *regmap, u32 entry_idx)
{
	u32 func_id = mango_core_get_func_id(regmap->core);
	u32 effective_idx =
		func_id * BNIC_REGMAP_RSS_INDIR_WORDS_PER_FUNC + entry_idx;
	return bnic_regmap_read_index(regmap, BNIC_REG_RSS_INDIR,
				      effective_idx);
}
