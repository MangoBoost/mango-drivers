// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MGMT_REGMAP_H_
#define _MGMT_REGMAP_H_

#include "dev.h"

#define VALUE_UNDEFINED (0xFFFFFFFF)
#define IS_VALUE_DEFINED(val) ((val) != VALUE_UNDEFINED && (val) != 0xdeadbeef)

#define MPIPE_STS_FILL_LEVEL_MASK GENMASK(8, 0)
#define MPIPE_STS_MAX_ENT_SHIFT (16)
#define MPIPE_STS_MAX_ENT_MASK GENMASK(24, 16)
#define MPIPE_CTRL_LOW_WM_MASK GENMASK(8, 0)
#define MPIPE_CTRL_HIGH_WM_SHIFT (9)
#define MPIPE_CTRL_HIGH_WM_MASK GENMASK(17, 9)

#define MGMT_V2_CFG_HAS_MPIPE BIT(16)

#define MANGO_MGMT_REG_LIST(X)                                                 \
	X(V2_VERSION, V2_SYSMAN, 0x0000, ANY)                                  \
	X(V2_CONFIGURATION, V2_SYSMAN, 0x0008, ANY)                            \
	X(HOST_H2C_TX_DATA, MPIPE, 0x0000, HOST)                               \
	X(HOST_C2H_RX_DATA, MPIPE, 0x0004, HOST)                               \
	X(HOST_H2C_STS, MPIPE, 0x0008, HOST)                                   \
	X(HOST_H2C_CTRL, MPIPE, 0x000C, HOST)                                  \
	X(HOST_C2H_STS, MPIPE, 0x0010, HOST)                                   \
	X(HOST_C2H_CTRL, MPIPE, 0x0014, HOST)                                  \
	X(SOC_C2H_TX_DATA, MPIPE, 0x1000, SOC)                                 \
	X(SOC_H2C_RX_DATA, MPIPE, 0x1004, SOC)                                 \
	X(SOC_C2H_STS, MPIPE, 0x1008, SOC)                                     \
	X(SOC_C2H_CTRL, MPIPE, 0x100C, SOC)                                    \
	X(SOC_H2C_STS, MPIPE, 0x1010, SOC)                                     \
	X(SOC_H2C_CTRL, MPIPE, 0x1014, SOC)

#define MGMT_X_REG_ENUM(name, blk, off, side) MGMT_REG_##name,
enum mango_mgmt_reg { MANGO_MGMT_REG_LIST(MGMT_X_REG_ENUM) MGMT_REG_NUM };
#undef MGMT_X_REG_ENUM

enum mango_mgmt_block {
	MGMT_BLK_V2_SYSMAN,
	MGMT_BLK_MPIPE,
	MGMT_BLK_GCQ,
	MGMT_BLK_GCQ_PAYLOAD,
	MGMT_BLK_DCMAC,
	MGMT_BLK_SYSMAN_DED0,
	MGMT_BLK_SYSMAN_DED1,
	MGMT_BLK_PFCH_TAG0,
	MGMT_BLK_PFCH_TAG1,
	MGMT_BLK_NUM,
};

struct mango_mgmt_block_cfg {
	u32 idx;
	u64 off;
	u64 len;
};

struct mango_mgmt_regmap {
	struct mango_mgmt_block_cfg blk[MGMT_BLK_NUM];
};

extern const struct mango_mgmt_regmap mango_mgmt_regmap_pcie_v2;
extern const struct mango_mgmt_regmap mango_mgmt_regmap_mmio_v2;

void mango_mgmt_regmap_write_offset(struct mango_mgmt_dev *,
				    enum mango_mgmt_reg, u64 extra_off,
				    u32 val);
u32 mango_mgmt_regmap_read_offset(struct mango_mgmt_dev *, enum mango_mgmt_reg,
				  u64 extra_off);

void mango_mgmt_regmap_write(struct mango_mgmt_dev *, enum mango_mgmt_reg,
			     u32 val);
u32 mango_mgmt_regmap_read(struct mango_mgmt_dev *, enum mango_mgmt_reg);

bool mango_mgmt_regmap_has(struct mango_mgmt_dev *, enum mango_mgmt_block);

unsigned long mango_mgmt_regmap_region_mask(const struct mango_mgmt_regmap *);

int mango_mgmt_regmap_validate(struct mango_mgmt_dev *);

int mango_mgmt_regmap_block(struct mango_mgmt_dev *, enum mango_mgmt_block,
			    void __iomem **base, u64 *len);

int mango_mgmt_regmap_mpipe_phys(struct mango_mgmt_dev *, phys_addr_t *phys,
				 size_t *size);

#endif
