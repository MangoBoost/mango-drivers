// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _SHELL_REGMAP_COMMON_H_
#define _SHELL_REGMAP_COMMON_H_

#include <export.h>
#include <mango_regmap.h>

#include <mango_mgmt_api.h>

#define VALUE_UNDEFINED MANGO_REGMAP_VALUE_UNDEFINED

enum shell_reg {
	SHELL_REG_INFO_VERSION,
	SHELL_REG_INFO_CONFIG,
	SHELL_REG_INFO_FEATURE,
	SHELL_REG_INFO_BASELOGIC,
	SHELL_REG_INFO_BUILD_TIMESTAMP,
	SHELL_REG_HW_ID,
	SHELL_REG_DED_SHELL_RST,
	SHELL_REG_QCH_REQ_HCPU,
	SHELL_REG_QCH_STATUS_HCPU,
	SHELL_REG_QCH_ACTIVE_HCPU,
	SHELL_REG_QCH_TIMEOUT_HCPU,
	SHELL_REG_QCH_REQ_LCPU,
	SHELL_REG_QCH_STATUS_LCPU,
	SHELL_REG_QCH_ACTIVE_LCPU,
	SHELL_REG_QCH_TIMEOUT_LCPU,
	SHELL_REG_DED_WAY_ID,
	SHELL_REG_PFCH_TAG,
	SHELL_REG_NUM,
};

enum shell_reg_group {
	SHELL_REG_GROUP_INFO = 0,
	SHELL_REG_GROUP_MULTI_HW,
	SHELL_REG_GROUP_SYSMAN_DED,
	SHELL_REG_GROUP_PFCH_TAG,
	SHELL_REG_GROUP_NUM,
};

struct shell_reg_trait {
	enum shell_reg_group group;
	bool reset_word;
};
extern const struct shell_reg_trait shell_reg_traits[SHELL_REG_NUM];

#define SHELL_IDENTITY_VERSION 0x00
#define SHELL_IDENTITY_V2_BASELOGIC 0x04
#define SHELL_IDENTITY_V2_CONFIG 0x08
#define SHELL_IDENTITY_V2_TIMESTAMP 0x14
extern const struct mango_regcfg_group shell_identity_block;

struct shell_platform_decode {
	u32 speed_mask;
	const u32 *speeds_mbps;
	u32 n_speeds;
};

struct shell_mgmt_group {
	bool used;
	enum mango_mgmt_shell_block blk;
	bool per_way;
	u32 words;
};

struct shell_layout {
	const struct mango_regcfg_group *groups;
	const struct mango_regcfg *regs;
	const struct mango_regpatch *patches;
	u32 n_patches;
	const struct shell_mgmt_group *mgmt;
};

struct shell_reg_loc {
	enum mango_mgmt_shell_block blk;
	u64 off;
};
extern const struct shell_layout shell_v2_layout;

struct shell_lineage_defaults;

struct shell_lineage {
	const char *name;
	u8 major;
	const struct shell_layout *layout;
	const struct shell_platform_decode *platform;
	const struct shell_lineage_defaults *defaults;
};

u32 shell_platform_speed(const struct shell_lineage *lin, u32 config);

extern const struct shell_lineage shell_v2;

#define SHELL_REGMAP_NAME_LEN 24

enum shell_state {
	SHELL_UNPROBED = 0,
	SHELL_RECOGNIZED,
	SHELL_UNRECOGNIZED,
};

struct shell_regmap {
	struct mango_core_dev *core;
	const struct shell_lineage *claimed;
	const struct shell_lineage *lineage;
	u32 layout_version;
	struct mango_regcfg_group groups[SHELL_REG_GROUP_NUM];
	struct mango_regcfg regs[SHELL_REG_NUM];
	u32 shell_version;
	enum shell_state state;
	u32 link_speed_mbps;
	struct shell_mgmt_group mgmt[SHELL_REG_GROUP_NUM];
	const char *mgmt_addr;
};

bool shell_regmap_locate_mgmt(const struct shell_regmap *regmap,
			      enum shell_reg reg, u32 idx, u32 hw_port,
			      struct shell_reg_loc *loc);

static inline bool shell_recognized(const struct shell_regmap *regmap)
{
	return regmap->state == SHELL_RECOGNIZED;
}

static inline bool shell_unrecognized(const struct shell_regmap *regmap)
{
	return regmap->state == SHELL_UNRECOGNIZED;
}

void shell_regmap_init(struct mango_core_dev *core,
		       struct shell_regmap *regmap);
int shell_regmap_format_name(struct shell_regmap *regmap, char *buf,
			     size_t len);
bool shell_regmap_has_reg(struct shell_regmap *regmap, enum shell_reg reg);

int shell_regmap_write_reset(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 val);
const char *mango_reg_owner_name(enum mango_reg_owner o);
u32 shell_regmap_read_identity(struct shell_regmap *regmap, u64 off);
int shell_regmap_write(struct shell_regmap *regmap, enum shell_reg reg,
		       u32 val);
int shell_regmap_write_index(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 idx, u32 val);
u32 shell_regmap_read(struct shell_regmap *regmap, enum shell_reg reg);
int shell_regmap_read_status(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 *val);
u64 shell_regmap_read64(struct shell_regmap *regmap, enum shell_reg reg);

u64 mango_core_dev_shell_read64(struct mango_core_dev *core,
				enum shell_reg reg);

#endif
