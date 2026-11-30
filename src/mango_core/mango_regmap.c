// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/sched.h>
#include <linux/string.h>
#include <linux/bug.h>

#include "mango_regmap.h"

#define REGNAME(c) ((c) && (c)->name ? (c)->name : "reg")

int mango_regmap_flatten(const struct mango_regcfg *base_regs, u32 n_regs,
			 const struct mango_regcfg_group *base_groups,
			 u32 n_groups, const struct mango_regpatch *patches,
			 u32 n_patches, u32 version,
			 struct mango_regcfg *out_regs,
			 struct mango_regcfg_group *out_groups,
			 u32 *layout_version)
{
	u32 i, last_since = 0, applied = 0;

	if (!base_regs || !out_regs || !base_groups || !out_groups)
		return -EINVAL;
	if (n_patches && !patches)
		return -EINVAL;

	memcpy(out_regs, base_regs, (size_t)n_regs * sizeof(*out_regs));
	memcpy(out_groups, base_groups, (size_t)n_groups * sizeof(*out_groups));

	for (i = 0; i < n_patches; i++) {
		const struct mango_regpatch *p = &patches[i];

		WARN_ONCE(
			p->since < last_since,
			"mango_regmap: patch %u out of version order (0x%x < 0x%x)\n",
			i, p->since, last_since);
		last_since = p->since;

		if (p->since > version)
			continue;
		applied = p->since;

		if (p->is_group) {
			if (p->id >= n_groups)
				return -EINVAL;
			out_groups[p->id] = p->group;
		} else {
			struct mango_regcfg reg = p->reg;

			if (p->id >= n_regs)
				return -EINVAL;
			reg.name = out_regs[p->id].name;
			if (!reg.owner)
				reg.owner = out_regs[p->id].owner;
			if (!reg.stride)
				reg.stride = out_regs[p->id].stride;
			out_regs[p->id] = reg;
		}
	}
	if (layout_version)
		*layout_version = applied;
	return 0;
}
EXPORT_SYMBOL(mango_regmap_flatten);

#define MANGO_POLL_SLEEP_MIN_US 10
#define MANGO_POLL_SLEEP_MAX_US 30

int mango_regmap_read_check(struct mango_core_dev *core,
			    const struct mango_regcfg_group *g,
			    const struct mango_regcfg *c, u32 index, u32 *val)
{
	u32 v;

	if (mango_core_failed(core)) {
		if (val)
			*val = MANGO_REGMAP_VALUE_UNDEFINED;
		return -ENODEV;
	}

	v = mango_regmap_read(core, g, c, index);
	if (val)
		*val = v;

	if (mango_core_failed(core)) {
		dev_dbg(core->dev, "read_check %s[%u]: device dead\n",
			REGNAME(c), index);
		return -ENODEV;
	}
	return 0;
}
EXPORT_SYMBOL(mango_regmap_read_check);

int mango_regmap_poll(struct mango_core_dev *core,
		      const struct mango_regcfg_group *g,
		      const struct mango_regcfg *c, u32 index, u32 mask,
		      u32 expect, unsigned int timeout_us)
{
	ktime_t deadline = ktime_add_us(ktime_get(), timeout_us);

	for (;;) {
		u32 v;

		if (mango_core_failed(core))
			return -ENODEV;

		v = mango_regmap_read(core, g, c, index);
		if (mango_core_failed(core))
			return -ENODEV;

		if ((v & mask) == expect) {
			dev_dbg(core->dev, "poll %s[%u] hit 0x%08x & 0x%08x\n",
				REGNAME(c), index, v, mask);
			return 0;
		}

		if (ktime_after(ktime_get(), deadline)) {
			dev_dbg(core->dev,
				"poll %s[%u] timeout (last 0x%08x, want 0x%08x/0x%08x)\n",
				REGNAME(c), index, v, expect, mask);
			return -ETIMEDOUT;
		}

		usleep_range(MANGO_POLL_SLEEP_MIN_US, MANGO_POLL_SLEEP_MAX_US);
	}
}
EXPORT_SYMBOL(mango_regmap_poll);

void mango_regmap_doorbell(struct mango_core_dev *core,
			   const struct mango_regcfg_group *g,
			   const struct mango_regcfg *c, u32 index, u32 val)
{
	if (mango_core_failed(core))
		return;
	mango_regmap_write(core, g, c, index, val);
}
EXPORT_SYMBOL(mango_regmap_doorbell);

u64 mango_regmap_read64(struct mango_core_dev *core,
			const struct mango_regcfg_group *g,
			const struct mango_regcfg *c, u32 index)
{
	u32 idx, lo, hi;
	u64 off;

	if (mango_core_failed(core))
		return ~0ULL;
	if (!mango_regmap_resolve(core, g, c, index, &idx, &off))
		return ~0ULL;

	lo = mango_core_bar_read32(core, idx, off);
	hi = mango_core_bar_read32(core, idx, off + 4);
	return ((u64)hi << 32) | lo;
}
EXPORT_SYMBOL(mango_regmap_read64);

#define MANGO_READ64_STABLE_TRIES 5

u64 mango_regmap_read64_stable(struct mango_core_dev *core,
			       const struct mango_regcfg_group *g,
			       const struct mango_regcfg *c, u32 index)
{
	u32 idx, lo = 0, hi, hi_again;
	u64 off;
	int i;

	if (mango_core_failed(core))
		return ~0ULL;
	if (!mango_regmap_resolve(core, g, c, index, &idx, &off))
		return ~0ULL;

	hi = mango_core_bar_read32(core, idx, off + 4);

	for (i = 0; i < MANGO_READ64_STABLE_TRIES; i++) {
		lo = mango_core_bar_read32(core, idx, off);
		hi_again = mango_core_bar_read32(core, idx, off + 4);

		if (hi_again == hi)
			return ((u64)hi << 32) | lo;
		hi = hi_again;
	}

	dev_dbg(core->dev, "read64_stable %s[%u]: high dword never settled\n",
		REGNAME(c), index);
	return ((u64)hi << 32) | lo;
}
EXPORT_SYMBOL(mango_regmap_read64_stable);

void mango_regmap_write64(struct mango_core_dev *core,
			  const struct mango_regcfg_group *g,
			  const struct mango_regcfg *c, u32 index, u64 val)
{
	u32 idx;
	u64 off;

	if (mango_core_failed(core))
		return;
	if (!mango_regmap_resolve(core, g, c, index, &idx, &off))
		return;

	mango_core_bar_write32(core, idx, off, lower_32_bits(val));
	mango_core_bar_write32(core, idx, off + 4, upper_32_bits(val));
}
EXPORT_SYMBOL(mango_regmap_write64);

int mango_regmap_cmd_wait(struct mango_core_dev *core,
			  const struct mango_regcfg_group *g,
			  const struct mango_regcfg *trig, u32 trig_val,
			  const struct mango_regcfg *done, u32 mask, u32 expect,
			  unsigned int timeout_us)
{
	if (mango_core_failed(core))
		return -ENODEV;

	mango_regmap_write(core, g, trig, 0, trig_val);
	dev_dbg(core->dev, "cmd %s=0x%x -> wait %s & 0x%08x == 0x%08x\n",
		REGNAME(trig), trig_val, REGNAME(done), mask, expect);
	return mango_regmap_poll(core, g, done, 0, mask, expect, timeout_us);
}
EXPORT_SYMBOL(mango_regmap_cmd_wait);

int mango_regmap_write_sweep(struct mango_core_dev *core,
			     const struct mango_regcfg_group *g,
			     const struct mango_regcfg *c, u32 index_first,
			     u32 count, const u32 *vals)
{
	u32 i;

	if (mango_core_failed(core))
		return -ENODEV;

	for (i = 0; i < count; i++) {
		if (mango_core_failed(core))
			return -ENODEV;
		mango_regmap_write(core, g, c, index_first + i, vals[i]);
		if ((i & 0x3f) == 0x3f)
			cond_resched();
	}
	dev_dbg(core->dev, "sweep %s[%u..%u] (%u writes)\n", REGNAME(c),
		index_first, index_first + count - 1, count);
	return 0;
}
EXPORT_SYMBOL(mango_regmap_write_sweep);

int mango_regmap_write_sweep_const(struct mango_core_dev *core,
				   const struct mango_regcfg_group *g,
				   const struct mango_regcfg *c,
				   u32 index_first, u32 count, u32 val)
{
	u32 i;

	if (mango_core_failed(core))
		return -ENODEV;

	for (i = 0; i < count; i++) {
		if (mango_core_failed(core))
			return -ENODEV;
		mango_regmap_write(core, g, c, index_first + i, val);
		if ((i & 0x3f) == 0x3f)
			cond_resched();
	}
	dev_dbg(core->dev, "sweep_const %s[%u..%u] = 0x%08x (%u writes)\n",
		REGNAME(c), index_first, index_first + count - 1, val, count);
	return 0;
}
EXPORT_SYMBOL(mango_regmap_write_sweep_const);

int mango_regmap_write_sweep64(struct mango_core_dev *core,
			       const struct mango_regcfg_group *g,
			       const struct mango_regcfg *c, u32 index_first,
			       u32 count, const u64 *vals)
{
	u32 i;

	if (mango_core_failed(core))
		return -ENODEV;

	for (i = 0; i < count; i++) {
		if (mango_core_failed(core))
			return -ENODEV;
		mango_regmap_write64(core, g, c, index_first + i, vals[i]);
		if ((i & 0x3f) == 0x3f)
			cond_resched();
	}
	dev_dbg(core->dev, "sweep64 %s[%u..%u] (%u writes)\n", REGNAME(c),
		index_first, index_first + count - 1, count);
	return 0;
}
EXPORT_SYMBOL(mango_regmap_write_sweep64);

int mango_dma_poll(struct mango_core_dev *core, const volatile u32 *addr,
		   u32 mask, u32 expect, unsigned int timeout_us)
{
	ktime_t deadline = ktime_add_us(ktime_get(), timeout_us);

	for (;;) {
		u32 v = READ_ONCE(*addr);

		if ((v & mask) == expect)
			return 0;
		if (mango_core_failed(core))
			return -ENODEV;
		if (ktime_after(ktime_get(), deadline))
			return -ETIMEDOUT;
		usleep_range(MANGO_POLL_SLEEP_MIN_US, MANGO_POLL_SLEEP_MAX_US);
	}
}
EXPORT_SYMBOL(mango_dma_poll);

int mango_poll_until(struct mango_core_dev *core, bool (*ready)(void *ctx),
		     void *ctx, unsigned int timeout_us)
{
	ktime_t deadline = ktime_add_us(ktime_get(), timeout_us);

	for (;;) {
		if (ready(ctx))
			return 0;
		if (mango_core_failed(core))
			return -ENODEV;
		if (ktime_after(ktime_get(), deadline))
			return -ETIMEDOUT;
		usleep_range(MANGO_POLL_SLEEP_MIN_US, MANGO_POLL_SLEEP_MAX_US);
	}
}
EXPORT_SYMBOL(mango_poll_until);

int mango_regmap_ring_drain(struct mango_core_dev *core,
			    const struct mango_regcfg_group *g,
			    const struct mango_regcfg *head,
			    const struct mango_regcfg *tail,
			    const struct mango_regcfg *data, u32 ring_sz,
			    u32 entry_bytes, void *out, u32 *n_out)
{
	u32 h, t, n = 0, words = entry_bytes / sizeof(u32);
	u32 *dst = out;
	int rc;

	if (n_out)
		*n_out = 0;
	if (!ring_sz || !words)
		return -EINVAL;

	rc = mango_regmap_read_check(core, g, head, 0, &h);
	if (rc)
		return rc;
	rc = mango_regmap_read_check(core, g, tail, 0, &t);
	if (rc)
		return rc;

	while (t != h && n < ring_sz) {
		u32 w;

		for (w = 0; w < words; w++) {
			if (mango_core_failed(core))
				return -ENODEV;
			dst[n * words + w] =
				mango_regmap_read(core, g, data, t * words + w);
		}
		t = (t + 1) % ring_sz;
		n++;
	}

	if (n_out)
		*n_out = n;
	dev_dbg(core->dev, "ring_drain %s/%s drained %u entries\n",
		REGNAME(head), REGNAME(tail), n);
	return 0;
}
EXPORT_SYMBOL(mango_regmap_ring_drain);
