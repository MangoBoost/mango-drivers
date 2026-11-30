// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _BNIC_REGMAP_COMMON_H_
#define _BNIC_REGMAP_COMMON_H_

#include <export.h>
#include <mango_regmap.h>
#include <mango_shell.h>

#define BNIC_VERSION(M, m, p) MANGO_REGMAP_VERSION(M, m, p)
#define BNIC_VERSION_MAJOR(v) MANGO_REGMAP_VERSION_MAJOR(v)
#define BNIC_VERSION_MINOR(v) MANGO_REGMAP_VERSION_MINOR(v)
#define BNIC_VERSION_PATCH(v) MANGO_REGMAP_VERSION_PATCH(v)

#define VALUE_UNDEFINED MANGO_REGMAP_VALUE_UNDEFINED

enum bnic_reg {
	BNIC_REG_VERSION = 0,
	BNIC_REG_FEATURE_MAP,
	BNIC_REG_DEVICE_CONFIG,
	BNIC_REG_DRIVER_CONFIG,
	BNIC_REG_MAX_VIRTQUEUE_PAIRS,
	BNIC_REG_MAX_MTU,
	BNIC_REG_RX_PKT_DROP_CTRL,
	BNIC_REG_RX_PKT_DROP_STATUS,
	BNIC_REG_VQE_DESC_ADDR_LOW,
	BNIC_REG_VQE_DESC_ADDR_HIGH,
	BNIC_REG_VQE_SIZE,
	BNIC_REG_VQE_MSIX_VECTOR,
	BNIC_REG_VQE_NOTIFY,
	BNIC_REG_VQE_QDMA,
	BNIC_REG_VQE_SHELL,
	BNIC_REG_VQE_STATUS,
	BNIC_REG_RSS_HASH_KEY,
	BNIC_REG_RSS_INDIR,
	BNIC_REG_VQE_IRQ_MAX_USECS,
	BNIC_REG_VQE_IRQ_MAX_PKTS,
	BNIC_REG_CYCLES_PER_USEC,
	BNIC_REG_NUM,
};

enum bnic_reg_group {
	BNIC_REG_GROUP_BNIC = 0,
	BNIC_REG_GROUP_VQE,
	BNIC_REG_GROUP_RSS_HASH_KEY,
	BNIC_REG_GROUP_RSS_INDIR,
	BNIC_REG_GROUP_NUM,
};

struct bnic_regmap {
	struct mango_core_dev *core;
	struct mango_shell_window win;
	u32 version;
	struct mango_regcfg_group groups[BNIC_REG_GROUP_NUM];
	struct mango_regcfg regs[BNIC_REG_NUM];
};

#define BNIC_REGMAP_VERSION_MIN BNIC_VERSION(0, 5, 0)
#define BNIC_REGMAP_VERSION_LATEST BNIC_VERSION(0, 5, 0)

struct bnic_vqe_field {
	u8 shift;
	u8 bits;
};

struct bnic_vqe_words {
	u32 since;
	struct bnic_vqe_field h2c_qid, c2h_qid, pfch_tag;
	struct bnic_vqe_field flow_id, func_id;
};

extern const struct bnic_vqe_words bnic_vqe_words_by_version[];
extern const u32 bnic_n_vqe_words;

const struct bnic_vqe_words *bnic_vqe_words_for(u32 version);

static inline u32 bnic_vqe_field(const struct bnic_vqe_field *f, u32 val)
{
	return f->bits ? (val & GENMASK(f->bits - 1, 0)) << f->shift : 0;
}

extern const struct mango_regcfg_group bnic_groups_base[BNIC_REG_GROUP_NUM];
extern const struct mango_regcfg bnic_regs_base[BNIC_REG_NUM];
extern const struct mango_regpatch bnic_patches[];
extern const u32 bnic_n_patches;

int bnic_regmap_init(struct mango_core_dev *core, struct bnic_regmap *regmap);
static inline const struct bnic_vqe_words *
bnic_regmap_vqe_words(const struct bnic_regmap *regmap)
{
	return bnic_vqe_words_for(regmap->version);
}
void bnic_regmap_write(struct bnic_regmap *regmap, enum bnic_reg reg, u32 val);
u32 bnic_regmap_read(struct bnic_regmap *regmap, enum bnic_reg reg);
void bnic_regmap_write_index(struct bnic_regmap *regmap, enum bnic_reg reg,
			     u32 idx, u32 val);
u32 bnic_regmap_read_index(struct bnic_regmap *regmap, enum bnic_reg reg,
			   u32 idx);

int bnic_regmap_poll(struct bnic_regmap *regmap, enum bnic_reg reg, u32 mask,
		     u32 expect, unsigned int timeout_us);

u32 bnic_regmap_read_rss_key_word(struct bnic_regmap *regmap, u32 word_idx);
u32 bnic_regmap_read_rss_indir(struct bnic_regmap *regmap, u32 entry_idx);

#endif
