// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include "common.h"

const struct mango_regcfg_group bnic_groups_base[BNIC_REG_GROUP_NUM] = {
	[BNIC_REG_GROUP_BNIC] = {
		.slot_relative = true,
		.bar = { .off = 0x0 },
	},
	[BNIC_REG_GROUP_VQE] = {
		.slot_relative = true,
		.stride = 0x40,
		.bar = { .off = 0x4000 },
	},
	[BNIC_REG_GROUP_RSS_HASH_KEY] = {
		.slot_relative = true,
		.stride = 0x4,
		.bar = { .off = 0x2000 },
	},
	[BNIC_REG_GROUP_RSS_INDIR] = {
		.slot_relative = true,
		.stride = 0x4,
		.bar = { .off = 0x3000 },
	},
};

const struct mango_regcfg bnic_regs_base[BNIC_REG_NUM] = {
	[BNIC_REG_VERSION] = {
		.name = "VERSION",
		.bar = { .off = 0x0 },
	},
	[BNIC_REG_FEATURE_MAP] = {
		.name = "FEATURE_MAP",
		.bar = { .off = 0x4 },
	},
	[BNIC_REG_DEVICE_CONFIG] = {
		.name = "DEVICE_CONFIG",
		.bar = { .off = 0x10 },
	},
	[BNIC_REG_DRIVER_CONFIG] = {
		.name = "DRIVER_CONFIG",
		.bar = { .off = 0x20 },
	},
	[BNIC_REG_MAX_VIRTQUEUE_PAIRS] = {
		.name = "MAX_VIRTQUEUE_PAIRS",
		.bar = { .off = 0x30 },
	},
	[BNIC_REG_MAX_MTU] = {
		.name = "MAX_MTU",
		.bar = { .off = 0x40 },
	},
	[BNIC_REG_RX_PKT_DROP_CTRL] = {
		.name = "RX_PKT_DROP_CTRL",
		.bar = { .off = 0xF0 },
	},
	[BNIC_REG_RX_PKT_DROP_STATUS] = {
		.name = "RX_PKT_DROP_STATUS",
		.bar = { .off = 0xF4 },
	},
	[BNIC_REG_VQE_DESC_ADDR_LOW] = {
		.name = "VQE_DESC_ADDR_LOW",
		.bar = { .off = 0x0 },
	},
	[BNIC_REG_VQE_DESC_ADDR_HIGH] = {
		.name = "VQE_DESC_ADDR_HIGH",
		.bar = { .off = 0x4 },
	},
	[BNIC_REG_VQE_SIZE] = {
		.name = "VQE_SIZE",
		.bar = { .off = 0x8 },
	},
	[BNIC_REG_VQE_MSIX_VECTOR] = {
		.name = "VQE_MSIX_VECTOR",
		.bar = { .off = 0xc },
	},
	[BNIC_REG_VQE_NOTIFY] = {
		.name = "VQE_NOTIFY",
		.bar = { .off = 0x14 },
	},
	[BNIC_REG_VQE_QDMA] = {
		.name = "VQE_QDMA",
		.bar = { .off = 0x18 },
	},
	[BNIC_REG_VQE_SHELL] = {
		.name = "VQE_SHELL",
		.bar = { .off = 0x1C },
	},
	[BNIC_REG_VQE_STATUS] = {
		.name = "VQE_STATUS",
		.bar = { .off = 0x34 },
	},
	[BNIC_REG_RSS_HASH_KEY] = {
		.name = "RSS_HASH_KEY",
		.bar = { .off = 0x0 },
	},
	[BNIC_REG_RSS_INDIR] = {
		.name = "RSS_INDIR",
		.bar = { .off = 0x0 },
	},
	[BNIC_REG_VQE_IRQ_MAX_USECS] = {
		.name = "VQE_IRQ_MAX_USECS",
		.bar = { .off = 0x20 },
	},
	[BNIC_REG_VQE_IRQ_MAX_PKTS] = {
		.name = "VQE_IRQ_MAX_PKTS",
		.bar = { .off = 0x24 },
	},
	[BNIC_REG_CYCLES_PER_USEC] = {
		.name = "CYCLES_PER_USEC",
		.bar = { .off = 0x50 },
	},
};

const struct mango_regpatch bnic_patches[] = {};
const u32 bnic_n_patches = ARRAY_SIZE(bnic_patches);

const struct bnic_vqe_words bnic_vqe_words_by_version[] = {
	{ .since = BNIC_VERSION(0, 5, 0),
	  .h2c_qid = { 0, 12 },
	  .c2h_qid = { 12, 12 },
	  .func_id = { 0, 16 } },
};
const u32 bnic_n_vqe_words = ARRAY_SIZE(bnic_vqe_words_by_version);

const struct bnic_vqe_words *bnic_vqe_words_for(u32 version)
{
	const struct bnic_vqe_words *w = &bnic_vqe_words_by_version[0];
	u32 i;

	for (i = 1; i < bnic_n_vqe_words; i++)
		if (bnic_vqe_words_by_version[i].since <= version)
			w = &bnic_vqe_words_by_version[i];
	return w;
}
