// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#include <linux/kernel.h>
#include <linux/string.h>

#include "common.h"
#include "transport.h"

static const char *shell_regmap_mgmt_addr(struct shell_regmap *regmap)
{
	if (!regmap->mgmt_addr)
		regmap->mgmt_addr = mango_core_get_mgmt_addr(regmap->core);
	return regmap->mgmt_addr;
}

static int shell_regmap_mgmt_read(struct shell_regmap *regmap,
				  const struct shell_reg_loc *loc, u32 *val)
{
	const char *addr = shell_regmap_mgmt_addr(regmap);
	int err;

	err = !addr ? -ENODEV
		    : mango_mgmt_shell_read32(addr, loc->blk, loc->off, val);
	if (err)
		dev_warn_ratelimited(
			regmap->core->dev,
			"shell regmap: management aperture block %d +0x%llx not readable (%d)",
			loc->blk, loc->off, err);
	return err;
}

static int shell_regmap_mgmt_write(struct shell_regmap *regmap,
				   const struct shell_reg_loc *loc, u32 val)
{
	const char *addr = shell_regmap_mgmt_addr(regmap);
	int err;

	err = !addr ? -ENODEV
		    : mango_mgmt_shell_write32(addr, loc->blk, loc->off, val);
	if (err)
		dev_warn_ratelimited(
			regmap->core->dev,
			"shell regmap: write to management aperture block %d +0x%llx dropped (%d)",
			loc->blk, loc->off, err);
	return err;
}

static int shell_regmap_lent_unreachable(struct shell_regmap *regmap,
					 enum shell_reg reg, u32 idx)
{
	const enum shell_reg_group g = shell_reg_traits[reg].group;
	const struct shell_mgmt_group *m = &regmap->mgmt[g];
	const char *name =
		regmap->regs[reg].name ? regmap->regs[reg].name : "reg";
	const u32 hw_port = mango_core_get_hw_port(regmap->core);

	if (m->per_way && hw_port > 1) {
		dev_err_ratelimited(
			regmap->core->dev,
			"shell regmap: %s is lent by the management function per way, and hardware port %u has no block\n",
			name, hw_port);
		return -ENODEV;
	}
	if (m->words && idx >= m->words) {
		dev_err_ratelimited(
			regmap->core->dev,
			"shell regmap: %s[%u] is past the %u words the management function lends\n",
			name, idx, m->words);
		return -ERANGE;
	}
	dev_err_ratelimited(
		regmap->core->dev,
		"shell regmap: %s[%u] is lent by the management function but not reachable\n",
		name, idx);
	return -ENODEV;
}

static int shell_layout_flatten(const struct shell_lineage *lin, u32 version,
				struct shell_regmap *regmap)
{
	const struct shell_layout *l = lin->layout;
	u32 applied;
	int err;

	err = mango_regmap_flatten(l->regs, SHELL_REG_NUM, l->groups,
				   SHELL_REG_GROUP_NUM, l->patches,
				   l->n_patches, version, regmap->regs,
				   regmap->groups, &applied);
	if (err)
		return err;
	regmap->layout_version = applied ?: MANGO_VERSION(lin->major, 0, 0);
	return 0;
}

static int shell_regmap_adopt(struct shell_regmap *regmap,
			      const struct shell_lineage *lin)
{
	int err;

	err = shell_layout_flatten(lin, 0, regmap);
	if (err)
		return err;
	regmap->lineage = lin;
	if (lin->layout->mgmt)
		memcpy(regmap->mgmt, lin->layout->mgmt, sizeof(regmap->mgmt));
	else
		memset(regmap->mgmt, 0, sizeof(regmap->mgmt));
	return 0;
}

static enum shell_reg_group shell_get_reg_group(enum shell_reg reg)
{
	if (reg < 0 || reg >= SHELL_REG_NUM)
		return SHELL_REG_GROUP_NUM;
	return shell_reg_traits[reg].group;
}

u32 shell_regmap_read_identity(struct shell_regmap *regmap, u64 off)
{
	const struct mango_regcfg word = { .bar = { .off = off } };
	u32 val;

	val = mango_regmap_read(regmap->core, &shell_identity_block, &word, 0);
	dev_dbg(regmap->core->dev, "shell identity +0x%02llx = 0x%08x\n", off,
		val);
	return val;
}

bool shell_regmap_has_reg(struct shell_regmap *regmap, enum shell_reg reg)
{
	const struct mango_regcfg *c;
	enum shell_reg_group g;

	if (!shell_recognized(regmap) || reg < 0 || reg >= SHELL_REG_NUM)
		return false;
	g = shell_get_reg_group(reg);
	if (g < 0 || g >= SHELL_REG_GROUP_NUM)
		return false;
	c = &regmap->regs[reg];
	if (regmap->mgmt[g].used)
		return !c->bar.unused;
	return !regmap->groups[g].bar.unused && !c->bar.unused;
}

static bool shell_reg_is_reset(enum shell_reg reg)
{
	return reg >= 0 && reg < SHELL_REG_NUM &&
	       shell_reg_traits[reg].reset_word;
}

const char *mango_reg_owner_name(enum mango_reg_owner o)
{
	switch (o) {
	case MANGO_REG_OWNER_HOST:
		return "host";
	case MANGO_REG_OWNER_SOC:
		return "soc";
	case MANGO_REG_OWNER_FIRMWARE:
		return "firmware";
	case MANGO_REG_OWNER_SHARED:
		return "shared";
	case MANGO_REG_OWNER_RO:
		return "read-only";
	default:
		return "any";
	}
}

static bool shell_regmap_write_allowed(struct shell_regmap *regmap,
				       enum shell_reg reg, bool from_reset)
{
	const struct mango_regcfg *c = &regmap->regs[reg];
	const char *why = NULL;

	if (!shell_recognized(regmap))
		why = "shell unrecognized";
	else if (c->owner == MANGO_REG_OWNER_RO)
		why = "read-only";
	else if (c->owner == MANGO_REG_OWNER_FIRMWARE)
		why = "owned by the management controller firmware";
	else if (c->owner == MANGO_REG_OWNER_SHARED)
		why = "shared RW word between the two CPUs (no atomic RMW)";
	else if (c->owner == MANGO_REG_OWNER_SOC)
		why = "owned by the SoC side";
	else if (shell_reg_is_reset(reg) && !from_reset)
		why = "reset word outside the reset recipe";
	if (!why)
		return true;
	dev_warn_ratelimited(regmap->core->dev,
			     "shell regmap: write to %s dropped: %s",
			     c->name ? c->name : "reg", why);
	return false;
}

int shell_regmap_format_name(struct shell_regmap *regmap, char *buf, size_t len)
{
	if (!shell_recognized(regmap))
		return scnprintf(buf, len, "unrecognized");
	return scnprintf(buf, len, "Shell Regmap v%u.x",
			 regmap->lineage->major);
}

u32 shell_platform_speed(const struct shell_lineage *lin, u32 config)
{
	const struct shell_platform_decode *d = lin ? lin->platform : NULL;
	u32 v;

	if (!d || !d->speed_mask)
		return 0;
	v = (config & d->speed_mask) >> __builtin_ctz(d->speed_mask);
	return v < d->n_speeds ? d->speeds_mbps[v] : 0;
}

static void shell_regmap_decode_speed(struct shell_regmap *regmap)
{
	u32 config = shell_regmap_read(regmap, SHELL_REG_INFO_CONFIG);

	regmap->link_speed_mbps = shell_platform_speed(regmap->lineage, config);
}

void shell_regmap_init(struct mango_core_dev *core, struct shell_regmap *regmap)
{
	char name[SHELL_REGMAP_NAME_LEN];
	const char *why;

	regmap->core = core;
	regmap->state = SHELL_UNPROBED;
	regmap->lineage = NULL;
	regmap->link_speed_mbps = 0;
	regmap->mgmt_addr = NULL;
	regmap->claimed = core->transport->get_shell_lineage
				  ? core->transport->get_shell_lineage(core)
				  : NULL;

	regmap->shell_version =
		shell_regmap_read_identity(regmap, SHELL_IDENTITY_VERSION);

	if (regmap->shell_version == VALUE_UNDEFINED &&
	    shell_regmap_read_identity(regmap, SHELL_IDENTITY_V2_CONFIG) ==
		    VALUE_UNDEFINED) {
		why = "VERSION and CONFIGURATION read all-ones: the function is dark";
	} else if (!regmap->claimed) {
		why = "the device identity names no shell lineage";
	} else if (shell_regmap_adopt(regmap, regmap->claimed)) {
		why = "the lineage's layout could not be built";
	} else {
		regmap->state = SHELL_RECOGNIZED;
		shell_regmap_format_name(regmap, name, sizeof(name));
		shell_regmap_decode_speed(regmap);
		dev_info(core->dev, "Using %s (shell %s by device identity)",
			 name, regmap->lineage->name);
		return;
	}

	regmap->state = SHELL_UNRECOGNIZED;
	dev_err(core->dev,
		"shell regmap: %s; identity says %s, VERSION=0x%08x (BASELOGIC_VERSION=0x%08x CONFIGURATION=0x%08x BUILD_TIMESTAMP=0x%08x): refusing to touch shell registers",
		why, regmap->claimed ? regmap->claimed->name : "nothing",
		regmap->shell_version,
		shell_regmap_read_identity(regmap, SHELL_IDENTITY_V2_BASELOGIC),
		shell_regmap_read_identity(regmap, SHELL_IDENTITY_V2_CONFIG),
		shell_regmap_read_identity(regmap,
					   SHELL_IDENTITY_V2_TIMESTAMP));
}

bool shell_regmap_locate_mgmt(const struct shell_regmap *regmap,
			      enum shell_reg reg, u32 idx, u32 hw_port,
			      struct shell_reg_loc *loc)
{
	const struct shell_mgmt_group *m;
	const struct mango_regcfg *c;
	enum shell_reg_group g;
	u64 stride;

	if (reg < 0 || reg >= SHELL_REG_NUM)
		return false;
	g = shell_reg_traits[reg].group;
	if (g < 0 || g >= SHELL_REG_GROUP_NUM)
		return false;
	m = &regmap->mgmt[g];
	c = &regmap->regs[reg];
	if (!m->used || c->bar.unused)
		return false;
	if (m->per_way && hw_port > 1)
		return false;
	if (m->words && idx >= m->words)
		return false;
	stride = mango_regcfg_stride(c, &regmap->groups[g]);
	loc->blk = m->blk + (m->per_way ? hw_port : 0);
	loc->off = c->bar.off + (u64)idx * stride;
	return true;
}

static bool shell_regmap_in_mgmt(struct shell_regmap *regmap,
				 enum shell_reg reg, u32 idx,
				 struct shell_reg_loc *loc)
{
	return shell_regmap_locate_mgmt(
		regmap, reg, idx, mango_core_get_hw_port(regmap->core), loc);
}

static bool shell_regmap_lent(const struct shell_regmap *regmap,
			      enum shell_reg reg)
{
	const enum shell_reg_group g = shell_reg_traits[reg].group;

	return g >= 0 && g < SHELL_REG_GROUP_NUM && regmap->mgmt[g].used;
}

static int shell_regmap_write_gated(struct shell_regmap *regmap,
				    enum shell_reg reg, u32 idx, u32 val,
				    bool from_reset)
{
	enum shell_reg_group reg_group;
	struct shell_reg_loc loc;

	if (reg < 0 || reg >= SHELL_REG_NUM)
		return -EINVAL;
	if (!shell_regmap_write_allowed(regmap, reg, from_reset))
		return -EPERM;
	reg_group = shell_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= SHELL_REG_GROUP_NUM)
		return -EINVAL;
	if (shell_regmap_in_mgmt(regmap, reg, idx, &loc))
		return shell_regmap_mgmt_write(regmap, &loc, val);
	if (shell_regmap_lent(regmap, reg))
		return shell_regmap_lent_unreachable(regmap, reg, idx);
	mango_regmap_write(regmap->core, &regmap->groups[reg_group],
			   &regmap->regs[reg], idx, val);
	return 0;
}

int shell_regmap_write(struct shell_regmap *regmap, enum shell_reg reg, u32 val)
{
	return shell_regmap_write_gated(regmap, reg, 0, val, false);
}

int shell_regmap_write_index(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 idx, u32 val)
{
	return shell_regmap_write_gated(regmap, reg, idx, val, false);
}

int shell_regmap_write_reset(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 val)
{
	if (reg < 0 || reg >= SHELL_REG_NUM)
		return -EINVAL;
	if (!shell_reg_is_reset(reg)) {
		dev_warn_ratelimited(
			regmap->core->dev,
			"shell regmap: %s is not a reset word; write dropped",
			regmap->regs[reg].name ? regmap->regs[reg].name
					       : "reg");
		return -EINVAL;
	}
	return shell_regmap_write_gated(regmap, reg, 0, val, true);
}

int shell_regmap_read_status(struct shell_regmap *regmap, enum shell_reg reg,
			     u32 *val)
{
	enum shell_reg_group reg_group;
	struct shell_reg_loc loc;

	*val = VALUE_UNDEFINED;
	if (!regmap->lineage)
		return -ENODEV;
	if (reg < 0 || reg >= SHELL_REG_NUM)
		return -EINVAL;

	reg_group = shell_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= SHELL_REG_GROUP_NUM)
		return -EINVAL;

	if (shell_regmap_in_mgmt(regmap, reg, 0, &loc))
		return shell_regmap_mgmt_read(regmap, &loc, val);
	if (shell_regmap_lent(regmap, reg))
		return shell_regmap_lent_unreachable(regmap, reg, 0);
	*val = mango_regmap_read(regmap->core, &regmap->groups[reg_group],
				 &regmap->regs[reg], 0);
	return 0;
}

u32 shell_regmap_read(struct shell_regmap *regmap, enum shell_reg reg)
{
	u32 val;

	return shell_regmap_read_status(regmap, reg, &val) ? VALUE_UNDEFINED
							   : val;
}

u64 shell_regmap_read64(struct shell_regmap *regmap, enum shell_reg reg)
{
	enum shell_reg_group reg_group;
	struct shell_reg_loc loc;

	if (!regmap->lineage)
		return ~0ULL;
	if (reg < 0 || reg >= SHELL_REG_NUM)
		return ~0ULL;

	reg_group = shell_get_reg_group(reg);
	if (reg_group < 0 || reg_group >= SHELL_REG_GROUP_NUM)
		return ~0ULL;

	if (shell_regmap_in_mgmt(regmap, reg, 0, &loc)) {
		struct shell_reg_loc hi = { .blk = loc.blk,
					    .off = loc.off + 4 };
		u32 lo_w, hi_w;

		if (shell_regmap_mgmt_read(regmap, &loc, &lo_w) ||
		    shell_regmap_mgmt_read(regmap, &hi, &hi_w))
			return ~0ULL;
		return ((u64)hi_w << 32) | lo_w;
	}
	return mango_regmap_read64_stable(regmap->core,
					  &regmap->groups[reg_group],
					  &regmap->regs[reg], 0);
}
