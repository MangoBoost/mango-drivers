// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include "common.h"
#include "hw_contract.h"

#define SHELL_BAR2(_off) .bar = { .idx = 2, .off = (_off) }
#define SHELL_AT(_off) .bar = { .off = (_off) }
#define SHELL_UNUSED .bar = { .unused = true }
#define SHELL_LENT_GROUP SHELL_UNUSED
#define SHELL_PATCH_GROUP(_since, _g, ...)                                     \
	{                                                                      \
		.since = (_since), .id = SHELL_REG_GROUP_##_g,                 \
		.is_group = true, .group = {                                   \
			__VA_ARGS__                                            \
		}                                                              \
	}
#define SHELL_PATCH_REG(_since, _r, ...)                                       \
	{                                                                      \
		.since = (_since), .id = SHELL_REG_##_r,                       \
		.reg = { __VA_ARGS__ }                                         \
	}

#define SHELL_IDENTITY_BLOCK SHELL_BAR2(0x8000000)
const struct mango_regcfg_group shell_identity_block = { SHELL_IDENTITY_BLOCK };
#define SHELL_RO .owner = MANGO_REG_OWNER_RO
#define SHELL_HOST .owner = MANGO_REG_OWNER_HOST
#define SHELL_SOC .owner = MANGO_REG_OWNER_SOC

static const struct mango_regcfg_group
	shell_v2_groups_base[SHELL_REG_GROUP_NUM] = {
		[SHELL_REG_GROUP_INFO] = { SHELL_IDENTITY_BLOCK },
		[SHELL_REG_GROUP_MULTI_HW] = { SHELL_BAR2(0x8000000) },
		[SHELL_REG_GROUP_SYSMAN_DED] = { SHELL_LENT_GROUP },
		[SHELL_REG_GROUP_PFCH_TAG] = { .stride = 4, SHELL_LENT_GROUP },
	};

static const struct shell_mgmt_group shell_v2_mgmt_groups[SHELL_REG_GROUP_NUM] = {
	[SHELL_REG_GROUP_SYSMAN_DED] = { .used = true,
					 .blk = MANGO_MGMT_SHELL_SYSMAN_DED0,
					 .per_way = true },
	[SHELL_REG_GROUP_PFCH_TAG] = { .used = true,
				       .blk = MANGO_MGMT_SHELL_PFCH_TAG0,
				       .per_way = true,
				       .words = MANGO_HW_MGMT_V2_PFCH_TAG0_LEN /
						sizeof(u32) },
};

static const struct mango_regcfg shell_v2_regs_base[SHELL_REG_NUM] = {
	[SHELL_REG_INFO_VERSION] = { .name = "INFO_VERSION",
				     SHELL_RO,
				     SHELL_AT(0x0) },
	[SHELL_REG_INFO_CONFIG] = { .name = "INFO_CONFIG",
				    SHELL_RO,
				    SHELL_AT(0x8) },
	[SHELL_REG_INFO_FEATURE] = { .name = "INFO_FEATURE",
				     SHELL_RO,
				     SHELL_AT(0xC) },
	[SHELL_REG_INFO_BASELOGIC] = { .name = "INFO_BASELOGIC",
				       SHELL_RO,
				       SHELL_AT(0x4) },
	[SHELL_REG_INFO_BUILD_TIMESTAMP] = { .name = "INFO_BUILD_TIMESTAMP",
					     SHELL_RO,
					     SHELL_AT(0x14) },
	[SHELL_REG_HW_ID] = { .name = "HW_ID", SHELL_AT(0x48) },
	[SHELL_REG_DED_SHELL_RST] = { .name = "DED_SHELL_RST", SHELL_AT(0x20) },
	[SHELL_REG_QCH_REQ_HCPU] = { .name = "QCH_REQ_HCPU",
				     SHELL_HOST,
				     SHELL_AT(0x28) },
	[SHELL_REG_QCH_STATUS_HCPU] = { .name = "QCH_STATUS_HCPU",
					SHELL_RO,
					SHELL_AT(0x2C) },
	[SHELL_REG_QCH_ACTIVE_HCPU] = { .name = "QCH_ACTIVE_HCPU",
					SHELL_RO,
					SHELL_AT(0x30) },
	[SHELL_REG_QCH_TIMEOUT_HCPU] = { .name = "QCH_TIMEOUT_HCPU",
					 SHELL_RO,
					 SHELL_AT(0x34) },
	[SHELL_REG_QCH_REQ_LCPU] = { .name = "QCH_REQ_LCPU",
				     SHELL_SOC,
				     SHELL_AT(0x38) },
	[SHELL_REG_QCH_STATUS_LCPU] = { .name = "QCH_STATUS_LCPU",
					SHELL_RO,
					SHELL_AT(0x3C) },
	[SHELL_REG_QCH_ACTIVE_LCPU] = { .name = "QCH_ACTIVE_LCPU",
					SHELL_RO,
					SHELL_AT(0x40) },
	[SHELL_REG_QCH_TIMEOUT_LCPU] = { .name = "QCH_TIMEOUT_LCPU",
					 SHELL_RO,
					 SHELL_AT(0x44) },
	[SHELL_REG_DED_WAY_ID] = { .name = "DED_WAY_ID",
				   SHELL_RO,
				   SHELL_AT(0x48) },
	[SHELL_REG_PFCH_TAG] = { .name = "PFCH_TAG", SHELL_HOST, SHELL_AT(0x0) },
};

const struct shell_layout shell_v2_layout = {
	.groups = shell_v2_groups_base,
	.regs = shell_v2_regs_base,
	.mgmt = shell_v2_mgmt_groups,
};

#define SHELL_GROUP(_g) .group = SHELL_REG_GROUP_##_g
#define SHELL_RESET_WORD .reset_word = true
const struct shell_reg_trait shell_reg_traits[SHELL_REG_NUM] = {
	[SHELL_REG_INFO_VERSION] = { SHELL_GROUP(INFO) },
	[SHELL_REG_INFO_CONFIG] = { SHELL_GROUP(INFO) },
	[SHELL_REG_INFO_FEATURE] = { SHELL_GROUP(INFO) },
	[SHELL_REG_INFO_BASELOGIC] = { SHELL_GROUP(INFO) },
	[SHELL_REG_INFO_BUILD_TIMESTAMP] = { SHELL_GROUP(INFO) },
	[SHELL_REG_HW_ID] = { SHELL_GROUP(MULTI_HW) },
	[SHELL_REG_DED_SHELL_RST] = { SHELL_GROUP(SYSMAN_DED),
				      SHELL_RESET_WORD },
	[SHELL_REG_QCH_REQ_HCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_STATUS_HCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_ACTIVE_HCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_TIMEOUT_HCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_REQ_LCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_STATUS_LCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_ACTIVE_LCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_QCH_TIMEOUT_LCPU] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_DED_WAY_ID] = { SHELL_GROUP(SYSMAN_DED) },
	[SHELL_REG_PFCH_TAG] = { SHELL_GROUP(PFCH_TAG) },
};
