// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_REGMAP_H_
#define _MANGO_REGMAP_H_

#include <export.h>

#define MANGO_REGMAP_VALUE_UNDEFINED ((u32)-1)

#define MANGO_REGMAP_VERSION(M, m, p) (((M) << 16) | ((m) << 8) | (p))
#define MANGO_REGMAP_VERSION_MAJOR(v) (((v) >> 16) & 0xFF)
#define MANGO_REGMAP_VERSION_MINOR(v) (((v) >> 8) & 0xFF)
#define MANGO_REGMAP_VERSION_PATCH(v) ((v)&0xFF)

struct mango_regcfg_group {
	u64 stride;
	bool slot_relative;

	struct {
		u32 idx;
		u64 off;
		bool unused;
	} bar;
};

enum mango_reg_owner {
	MANGO_REG_OWNER_ANY = 0,
	MANGO_REG_OWNER_HOST,
	MANGO_REG_OWNER_SOC,
	MANGO_REG_OWNER_FIRMWARE,
	MANGO_REG_OWNER_SHARED,
	MANGO_REG_OWNER_RO,
};

struct mango_regcfg {
	const char *name;

	u64 stride;

	struct {
		u64 off;
		bool unused;
	} bar;

	enum mango_reg_owner owner;
};

struct mango_regpatch {
	u32 since;
	u32 id;
	bool is_group;
	union {
		struct mango_regcfg reg;
		struct mango_regcfg_group group;
	};
};

int mango_regmap_flatten(const struct mango_regcfg *base_regs, u32 n_regs,
			 const struct mango_regcfg_group *base_groups,
			 u32 n_groups, const struct mango_regpatch *patches,
			 u32 n_patches, u32 version,
			 struct mango_regcfg *out_regs,
			 struct mango_regcfg_group *out_groups,
			 u32 *layout_version);

static inline u64 mango_regcfg_stride(const struct mango_regcfg *c,
				      const struct mango_regcfg_group *g)
{
	return c->stride ? c->stride : g->stride;
}

static inline bool mango_regmap_resolve(struct mango_core_dev *core,
					const struct mango_regcfg_group *g,
					const struct mango_regcfg *c, u32 index,
					u32 *idx_out, u64 *off_out)
{
	u64 stride = mango_regcfg_stride(c, g);

	if (!mango_core_use_pcie(core) || g->bar.unused || c->bar.unused)
		return false;
	*idx_out = g->bar.idx;
	*off_out = g->bar.off + stride * index + c->bar.off;
	return true;
}

static inline u32 mango_regmap_read(struct mango_core_dev *core,
				    const struct mango_regcfg_group *g,
				    const struct mango_regcfg *c, u32 index)
{
	u32 idx;
	u64 off;

	if (!mango_regmap_resolve(core, g, c, index, &idx, &off))
		return MANGO_REGMAP_VALUE_UNDEFINED;
	return mango_core_bar_read32(core, idx, off);
}

static inline void mango_regmap_write(struct mango_core_dev *core,
				      const struct mango_regcfg_group *g,
				      const struct mango_regcfg *c, u32 index,
				      u32 val)
{
	u32 idx;
	u64 off;

	if (!mango_regmap_resolve(core, g, c, index, &idx, &off))
		return;
	mango_core_bar_write32(core, idx, off, val);
}

static inline bool mango_regmap_in_range(u32 version, u8 max_major)
{
	return version > MANGO_REGMAP_VERSION(0, 0, 0) &&
	       version < MANGO_REGMAP_VERSION(max_major + 1, 0, 0);
}

int mango_regmap_read_check(struct mango_core_dev *core,
			    const struct mango_regcfg_group *g,
			    const struct mango_regcfg *c, u32 index, u32 *val);

int mango_regmap_poll(struct mango_core_dev *core,
		      const struct mango_regcfg_group *g,
		      const struct mango_regcfg *c, u32 index, u32 mask,
		      u32 expect, unsigned int timeout_us);

void mango_regmap_doorbell(struct mango_core_dev *core,
			   const struct mango_regcfg_group *g,
			   const struct mango_regcfg *c, u32 index, u32 val);

u64 mango_regmap_read64(struct mango_core_dev *core,
			const struct mango_regcfg_group *g,
			const struct mango_regcfg *c, u32 index);
u64 mango_regmap_read64_stable(struct mango_core_dev *core,
			       const struct mango_regcfg_group *g,
			       const struct mango_regcfg *c, u32 index);
void mango_regmap_write64(struct mango_core_dev *core,
			  const struct mango_regcfg_group *g,
			  const struct mango_regcfg *c, u32 index, u64 val);

int mango_regmap_cmd_wait(struct mango_core_dev *core,
			  const struct mango_regcfg_group *g,
			  const struct mango_regcfg *trig, u32 trig_val,
			  const struct mango_regcfg *done, u32 mask, u32 expect,
			  unsigned int timeout_us);

int mango_regmap_write_sweep(struct mango_core_dev *core,
			     const struct mango_regcfg_group *g,
			     const struct mango_regcfg *c, u32 index_first,
			     u32 count, const u32 *vals);
int mango_regmap_write_sweep_const(struct mango_core_dev *core,
				   const struct mango_regcfg_group *g,
				   const struct mango_regcfg *c,
				   u32 index_first, u32 count, u32 val);
int mango_regmap_write_sweep64(struct mango_core_dev *core,
			       const struct mango_regcfg_group *g,
			       const struct mango_regcfg *c, u32 index_first,
			       u32 count, const u64 *vals);

int mango_dma_poll(struct mango_core_dev *core, const volatile u32 *addr,
		   u32 mask, u32 expect, unsigned int timeout_us);

int mango_poll_until(struct mango_core_dev *core, bool (*ready)(void *ctx),
		     void *ctx, unsigned int timeout_us);

int mango_regmap_ring_drain(struct mango_core_dev *core,
			    const struct mango_regcfg_group *g,
			    const struct mango_regcfg *head,
			    const struct mango_regcfg *tail,
			    const struct mango_regcfg *data, u32 ring_sz,
			    u32 entry_bytes, void *out, u32 *n_out);

#endif
