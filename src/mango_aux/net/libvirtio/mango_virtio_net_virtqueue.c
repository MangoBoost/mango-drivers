// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/virtio/virtio_ring.c
 * Copyright 2007 Rusty Russell IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/virtio.h>
#include <linux/virtio_ring.h>
#include <linux/virtio_config.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/module.h>
#include <linux/hrtimer.h>
#include <linux/dma-mapping.h>
#include <linux/spinlock.h>
#include <linux/gfp.h>
#include <linux/pci.h>

#include "mango_virtio_net_virtqueue.h"

#define CREATE_TRACE_POINTS
#include "mango_virtio_net_trace.h"

static bool mango_virtio_net_virtqueue_kick_prepare_split(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 new, old;
	bool needs_kick;

	START_USE(vq);

	mango_virtio_net_mb();

	old = vq->split.avail_idx_shadow - vq->num_added;
	new = vq->split.avail_idx_shadow;
	vq->num_added = 0;

	LAST_ADD_TIME_CHECK(vq);
	LAST_ADD_TIME_INVALID(vq);

	if (vq->event) {
		needs_kick = mango_virtio_net_vring_need_event(
			vring_avail_event(&vq->split.vring), new, old);
	} else {
		needs_kick =
			!(vq->split.vring.used->flags & VRING_USED_F_NO_NOTIFY);
	}

	END_USE(vq);
	return needs_kick;
}

static bool mango_virtio_net_virtqueue_kick_prepare_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 new, old, off_wrap, flags, wrap_counter, event_idx;
	bool needs_kick;
	union {
		struct {
			__le16 off_wrap;
			__le16 flags;
		};
		u32 u32;
	} snapshot;

	START_USE(vq);

	mango_virtio_net_mb();

	old = vq->packed.next_avail_idx - vq->num_added;
	new = vq->packed.next_avail_idx;
	vq->num_added = 0;

	snapshot.u32 = *(u32 *)vq->packed.vring.device;
	flags = le16_to_cpu(snapshot.flags);

	LAST_ADD_TIME_CHECK(vq);
	LAST_ADD_TIME_INVALID(vq);

	if (flags != VRING_PACKED_EVENT_FLAG_DESC) {
		needs_kick = (flags != VRING_PACKED_EVENT_FLAG_DISABLE);
		goto out;
	}

	off_wrap = le16_to_cpu(snapshot.off_wrap);

	wrap_counter = off_wrap >> VRING_PACKED_EVENT_F_WRAP_CTR;
	event_idx = off_wrap & ~(1 << VRING_PACKED_EVENT_F_WRAP_CTR);
	if (wrap_counter != vq->packed.avail_wrap_counter)
		event_idx -= vq->packed.vring.num;

	needs_kick = mango_virtio_net_vring_need_event(event_idx, new, old);
out:
	END_USE(vq);
	return needs_kick;
}

bool mango_virtio_net_virtqueue_kick_prepare(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_kick_prepare_packed(_vq);
	else
		return mango_virtio_net_virtqueue_kick_prepare_split(_vq);
}

static void mango_virtio_net_virtqueue_disable_cb_split(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	if (!(vq->split.avail_flags_shadow & VRING_AVAIL_F_NO_INTERRUPT)) {
		vq->split.avail_flags_shadow |= VRING_AVAIL_F_NO_INTERRUPT;

		if (vq->event_triggered)
			return;

		if (vq->event)
			vring_used_event(&vq->split.vring) = 0x0;
		else
			vq->split.vring.avail->flags =
				vq->split.avail_flags_shadow;
	}
}

static void mango_virtio_net_virtqueue_disable_cb_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	if (vq->packed.event_flags_shadow != VRING_PACKED_EVENT_FLAG_DISABLE) {
		vq->packed.event_flags_shadow = VRING_PACKED_EVENT_FLAG_DISABLE;
		vq->packed.vring.driver->flags =
			cpu_to_le16(vq->packed.event_flags_shadow);
	}
}

void mango_virtio_net_virtqueue_disable_cb(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	if (vq->packed_ring)
		mango_virtio_net_virtqueue_disable_cb_packed(_vq);
	else
		mango_virtio_net_virtqueue_disable_cb_split(_vq);
}

static unsigned mango_virtio_net_virtqueue_enable_cb_prepare_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	START_USE(vq);

	if (vq->event) {
		vq->packed.vring.driver->off_wrap =
			cpu_to_le16(vq->last_used_idx);
		mango_virtio_net_wmb();
	}

	if (vq->packed.event_flags_shadow == VRING_PACKED_EVENT_FLAG_DISABLE) {
		vq->packed.event_flags_shadow =
			vq->event ? VRING_PACKED_EVENT_FLAG_DESC
				  : VRING_PACKED_EVENT_FLAG_ENABLE;
		vq->packed.vring.driver->flags =
			cpu_to_le16(vq->packed.event_flags_shadow);
	}

	END_USE(vq);
	return vq->last_used_idx;
}

static unsigned mango_virtio_net_virtqueue_enable_cb_prepare_split(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 last_used_idx;

	START_USE(vq);

	if (vq->split.avail_flags_shadow & VRING_AVAIL_F_NO_INTERRUPT) {
		vq->split.avail_flags_shadow &= ~VRING_AVAIL_F_NO_INTERRUPT;
		if (!vq->event)
			vq->split.vring.avail->flags =
				vq->split.avail_flags_shadow;
	}

	vring_used_event(&vq->split.vring) =
		(last_used_idx = vq->last_used_idx);

	END_USE(vq);
	return last_used_idx;
}

unsigned mango_virtio_net_virtqueue_enable_cb_prepare(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	if (vq->event_triggered)
		vq->event_triggered = false;
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_enable_cb_prepare_packed(_vq);
	else
		return mango_virtio_net_virtqueue_enable_cb_prepare_split(_vq);
}

static inline bool mango_virtio_net_is_used_desc_packed(
	const struct mango_virtio_net_vring_virtqueue *vq, u16 idx,
	bool used_wrap_counter)
{
	bool avail, used;
	u16 flags;
	flags = le16_to_cpu(vq->packed.vring.desc[idx].flags);
	avail = !!(flags & (1 << VRING_PACKED_DESC_F_AVAIL));
	used = !!(flags & (1 << VRING_PACKED_DESC_F_USED));

	return avail == used && used == used_wrap_counter;
}

static bool
mango_virtio_net_virtqueue_poll_packed(struct mango_virtio_net_virtqueue *_vq,
				       u16 off_wrap)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	bool used_wrap_counter;
	u16 used_idx;
	used_wrap_counter = off_wrap >> VRING_PACKED_EVENT_F_WRAP_CTR;
	used_idx = off_wrap & ~(1 << VRING_PACKED_EVENT_F_WRAP_CTR);
	return mango_virtio_net_is_used_desc_packed(vq, used_idx,
						    used_wrap_counter);
}

static bool
mango_virtio_net_virtqueue_poll_split(struct mango_virtio_net_virtqueue *_vq,
				      unsigned last_used_idx)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	return (u16)last_used_idx != vq->split.vring.used->idx;
}

bool mango_virtio_net_virtqueue_poll(struct mango_virtio_net_virtqueue *_vq,
				     unsigned last_used_idx)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	if (unlikely(vq->broken))
		return false;

	mango_virtio_net_mb();
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_poll_packed(_vq,
							      last_used_idx);
	else
		return mango_virtio_net_virtqueue_poll_split(_vq,
							     last_used_idx);
}

static inline bool packed_used_wrap_counter(u16 last_used_idx)
{
	return !!(last_used_idx & (1 << VRING_PACKED_EVENT_F_WRAP_CTR));
}

static inline u16 packed_last_used(u16 last_used_idx)
{
	return last_used_idx & ~(-(1 << VRING_PACKED_EVENT_F_WRAP_CTR));
}

static inline bool
mango_virtio_net_more_used_packed(struct mango_virtio_net_vring_virtqueue *vq)
{
	u16 last_used;
	u16 last_used_idx;
	bool used_wrap_counter;

	last_used_idx = READ_ONCE(vq->last_used_idx);
	last_used = packed_last_used(last_used_idx);
	used_wrap_counter = packed_used_wrap_counter(last_used_idx);

	return mango_virtio_net_is_used_desc_packed(vq, last_used,
						    used_wrap_counter);
}

static inline bool
mango_virtio_net_more_used_split(struct mango_virtio_net_vring_virtqueue *vq)
{
	return vq->last_used_idx != vq->split.vring.used->idx;
}

bool mango_virtio_net_virtqueue_more_used(struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	return vq->packed_ring ? mango_virtio_net_more_used_packed(vq)
			       : mango_virtio_net_more_used_split(vq);
}

int mango_virtio_net_virtqueue_ring_hole(struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 last_used_idx, last_used, num, idx;
	bool wrap;
	int posted, i;

	if (!vq->packed_ring || vq->broken)
		return -1;

	num = vq->packed.vring.num;
	last_used_idx = READ_ONCE(vq->last_used_idx);
	last_used = packed_last_used(last_used_idx);
	wrap = packed_used_wrap_counter(last_used_idx);
	posted = num - READ_ONCE(_vq->num_free);

	mango_virtio_net_rmb();
	if (mango_virtio_net_is_used_desc_packed(vq, last_used, wrap))
		return -1;

	for (i = 1; i < posted; i++) {
		bool w = wrap;

		idx = last_used + i;
		if (idx >= num) {
			idx -= num;
			w = !w;
		}
		if (mango_virtio_net_is_used_desc_packed(vq, idx, w)) {
			mango_virtio_net_rmb();
			if (READ_ONCE(vq->last_used_idx) != last_used_idx ||
			    mango_virtio_net_is_used_desc_packed(vq, last_used,
								 wrap))
				return -1;
			return last_used_idx;
		}
	}

	return -1;
}

bool mango_virtio_net_virtqueue_enable_cb(struct mango_virtio_net_virtqueue *_vq)
{
	unsigned last_used_idx =
		mango_virtio_net_virtqueue_enable_cb_prepare(_vq);

	return !mango_virtio_net_virtqueue_poll(_vq, last_used_idx);
}

static bool mango_virtio_net_virtqueue_enable_cb_delayed_split(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 bufs;

	START_USE(vq);

	if (vq->split.avail_flags_shadow & VRING_AVAIL_F_NO_INTERRUPT) {
		vq->split.avail_flags_shadow &= ~VRING_AVAIL_F_NO_INTERRUPT;
		if (!vq->event)
			vq->split.vring.avail->flags =
				vq->split.avail_flags_shadow;
	}

	bufs = (u16)(vq->split.avail_idx_shadow - vq->last_used_idx) * 3 / 4;

	mango_virtio_net_store_mb(&vring_used_event(&vq->split.vring),
				  vq->last_used_idx + bufs);

	if (unlikely((u16)(vq->split.vring.used->idx - vq->last_used_idx) >
		     bufs)) {
		END_USE(vq);
		return false;
	}

	END_USE(vq);
	return true;
}

static bool mango_virtio_net_virtqueue_enable_cb_delayed_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 used_idx, wrap_counter, last_used_idx;
	u16 bufs;

	START_USE(vq);

	if (vq->event) {
		bufs = (vq->packed.vring.num - vq->vq.num_free) * 3 / 4;
		last_used_idx = READ_ONCE(vq->last_used_idx);
		wrap_counter = packed_used_wrap_counter(last_used_idx);

		used_idx = packed_last_used(last_used_idx) + bufs;
		if (used_idx >= vq->packed.vring.num) {
			used_idx -= vq->packed.vring.num;
			wrap_counter ^= 1;
		}

		vq->packed.vring.driver->off_wrap = cpu_to_le16(
			used_idx |
			(wrap_counter << VRING_PACKED_EVENT_F_WRAP_CTR));

		mango_virtio_net_wmb();
	}

	if (vq->packed.event_flags_shadow == VRING_PACKED_EVENT_FLAG_DISABLE) {
		vq->packed.event_flags_shadow =
			vq->event ? VRING_PACKED_EVENT_FLAG_DESC
				  : VRING_PACKED_EVENT_FLAG_ENABLE;
		vq->packed.vring.driver->flags =
			cpu_to_le16(vq->packed.event_flags_shadow);
	}

	mango_virtio_net_mb();

	last_used_idx = READ_ONCE(vq->last_used_idx);
	wrap_counter = packed_used_wrap_counter(last_used_idx);
	used_idx = packed_last_used(last_used_idx);
	if (mango_virtio_net_is_used_desc_packed(vq, used_idx, wrap_counter)) {
		END_USE(vq);
		return false;
	}

	END_USE(vq);
	return true;
}

bool mango_virtio_net_virtqueue_enable_cb_delayed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	if (unlikely(vq->broken))
		return true;

	if (vq->event_triggered)
		vq->event_triggered = false;
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_enable_cb_delayed_packed(_vq);
	else
		return mango_virtio_net_virtqueue_enable_cb_delayed_split(_vq);
}

static inline struct device *mango_virtio_net_vring_dma_dev(
	const struct mango_virtio_net_vring_virtqueue *vq)
{
	struct mango_virtio_net_priv *priv = vq->vq.priv;

	return priv->dev;
}

static void mango_virtio_net_vring_unmap_one_split_indirect(
	const struct mango_virtio_net_vring_virtqueue *vq,
	struct mango_virtio_net_vring_desc *desc)
{
	u16 flags = desc->flags;

	if (flags & VRING_DESC_F_INDIRECT) {
		dma_unmap_single(mango_virtio_net_vring_dma_dev(vq), desc->addr,
				 desc->len,
				 (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							      : DMA_TO_DEVICE);
	} else {
		dma_unmap_page(mango_virtio_net_vring_dma_dev(vq), desc->addr,
			       desc->len,
			       (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							    : DMA_TO_DEVICE);
	}
}

static unsigned int mango_virtio_net_vring_unmap_one_split(
	const struct mango_virtio_net_vring_virtqueue *vq, unsigned int i)
{
	struct mango_virtio_net_vring_desc_extra *extra = vq->split.desc_extra;
	u16 flags;

	flags = extra[i].flags;

	if (flags & VRING_DESC_F_INDIRECT) {
		dma_unmap_single(mango_virtio_net_vring_dma_dev(vq),
				 extra[i].addr, extra[i].len,
				 (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							      : DMA_TO_DEVICE);
	} else {
		dma_unmap_page(mango_virtio_net_vring_dma_dev(vq),
			       extra[i].addr, extra[i].len,
			       (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							    : DMA_TO_DEVICE);
	}

	return extra[i].next;
}

static void
mango_virtio_net_detach_buf_split(struct mango_virtio_net_vring_virtqueue *vq,
				  unsigned int head, void **ctx)
{
	unsigned int i, j;

	vq->split.desc_state[head].data = NULL;

	i = head;

	while (vq->split.desc_extra[i].flags & VRING_DESC_F_NEXT) {
		mango_virtio_net_vring_unmap_one_split(vq, i);
		i = vq->split.desc_extra[i].next;
		vq->vq.num_free++;
	}

	mango_virtio_net_vring_unmap_one_split(vq, i);
	vq->split.desc_extra[i].next = vq->free_head;
	vq->free_head = head;

	vq->vq.num_free++;

	if (vq->indirect) {
		struct mango_virtio_net_vring_desc *indir_desc =
			vq->split.desc_state[head].indir_desc;
		u32 len;

		if (!indir_desc)
			return;

		len = vq->split.desc_extra[head].len;

		BUG_ON(!(vq->split.desc_extra[head].flags &
			 VRING_DESC_F_INDIRECT));
		BUG_ON(len == 0 ||
		       len % sizeof(struct mango_virtio_net_vring_desc));

		for (j = 0;
		     j < len / sizeof(struct mango_virtio_net_vring_desc); j++)
			mango_virtio_net_vring_unmap_one_split_indirect(
				vq, &indir_desc[j]);

		kfree(indir_desc);
		vq->split.desc_state[head].indir_desc = NULL;
	} else if (ctx) {
		*ctx = vq->split.desc_state[head].indir_desc;
	}
}

static void mango_virtio_net_vring_unmap_state_packed(
	const struct mango_virtio_net_vring_virtqueue *vq,
	struct mango_virtio_net_vring_desc_extra *state)
{
	u16 flags;

	if (!vq->use_dma_api)
		return;

	flags = state->flags;

	if (flags & VRING_DESC_F_INDIRECT) {
		dma_unmap_single(mango_virtio_net_vring_dma_dev(vq),
				 state->addr, state->len,
				 (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							      : DMA_TO_DEVICE);
	} else {
		dma_unmap_page(mango_virtio_net_vring_dma_dev(vq), state->addr,
			       state->len,
			       (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							    : DMA_TO_DEVICE);
	}
}

static void mango_virtio_net_vring_unmap_desc_packed(
	const struct mango_virtio_net_vring_virtqueue *vq,
	struct mango_virtio_net_vring_packed_desc *desc)
{
	u16 flags;

	if (!vq->use_dma_api)
		return;

	flags = le16_to_cpu(desc->flags);

	if (flags & VRING_DESC_F_INDIRECT) {
		dma_unmap_single(mango_virtio_net_vring_dma_dev(vq),
				 le64_to_cpu(desc->addr),
				 le32_to_cpu(desc->len),
				 (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							      : DMA_TO_DEVICE);
	} else {
		dma_unmap_page(mango_virtio_net_vring_dma_dev(vq),
			       le64_to_cpu(desc->addr), le32_to_cpu(desc->len),
			       (flags & VRING_DESC_F_WRITE) ? DMA_FROM_DEVICE
							    : DMA_TO_DEVICE);
	}
}

static void
mango_virtio_net_detach_buf_packed(struct mango_virtio_net_vring_virtqueue *vq,
				   unsigned int id, void **ctx)
{
	struct mango_virtio_net_vring_desc_state_packed *state = NULL;
	struct mango_virtio_net_vring_packed_desc *desc;
	unsigned int i, curr;

	state = &vq->packed.desc_state[id];

	state->data = NULL;

	vq->packed.desc_extra[state->last].next = vq->free_head;
	vq->free_head = id;
	vq->vq.num_free += state->num;

	if (unlikely(vq->use_dma_api)) {
		curr = id;
		for (i = 0; i < state->num; i++) {
			mango_virtio_net_vring_unmap_state_packed(
				vq, &vq->packed.desc_extra[curr]);
			curr = vq->packed.desc_extra[curr].next;
		}
	}

	if (vq->indirect) {
		u32 len;

		desc = state->indir_desc;
		if (!desc)
			return;

		if (vq->use_dma_api) {
			len = vq->packed.desc_extra[id].len;
			for (i = 0;
			     i <
			     len / sizeof(struct mango_virtio_net_vring_packed_desc);
			     i++)
				mango_virtio_net_vring_unmap_desc_packed(
					vq, &desc[i]);
		}
		kfree(desc);
		state->indir_desc = NULL;
	} else if (ctx) {
		*ctx = state->indir_desc;
	}
}

static void *mango_virtio_net_virtqueue_get_buf_ctx_packed(
	struct mango_virtio_net_virtqueue *_vq, unsigned int *len, void **ctx)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	u16 last_used, id, last_used_idx;
	bool used_wrap_counter;
	void *ret;

	START_USE(vq);

	if (unlikely(vq->broken)) {
		END_USE(vq);
		return NULL;
	}

	if (!mango_virtio_net_more_used_packed(vq)) {
		END_USE(vq);
		return NULL;
	}

	mango_virtio_net_rmb();

	last_used_idx = READ_ONCE(vq->last_used_idx);
	used_wrap_counter = packed_used_wrap_counter(last_used_idx);
	last_used = packed_last_used(last_used_idx);
	id = le16_to_cpu(vq->packed.vring.desc[last_used].id);
	*len = le32_to_cpu(vq->packed.vring.desc[last_used].len);

	if (unlikely(id >= vq->packed.vring.num)) {
		BAD_RING(vq, "id %u out of range (max %u)\n", id,
			 vq->packed.vring.num);
		mango_virtio_net_report_fatal(
			to_mango_priv(vq),
			"ring desync: completion id out of range");
		return NULL;
	}
	if (unlikely(!vq->packed.desc_state[id].data)) {
		BAD_RING(vq, "id %u is not a head!\n", id);
		mango_virtio_net_report_fatal(
			to_mango_priv(vq),
			"ring desync: completion id is not a head");
		return NULL;
	}

	ret = vq->packed.desc_state[id].data;
	mango_virtio_net_detach_buf_packed(vq, id, ctx);

	last_used += vq->packed.desc_state[id].num;
	if (unlikely(last_used >= vq->packed.vring.num)) {
		last_used -= vq->packed.vring.num;
		used_wrap_counter ^= 1;
	}

	last_used = (last_used |
		     (used_wrap_counter << VRING_PACKED_EVENT_F_WRAP_CTR));
	WRITE_ONCE(vq->last_used_idx, last_used);

	if (vq->packed.event_flags_shadow == VRING_PACKED_EVENT_FLAG_DESC)
		virtio_store_mb(vq->weak_barriers,
				&vq->packed.vring.driver->off_wrap,
				cpu_to_le16(vq->last_used_idx));

	LAST_ADD_TIME_INVALID(vq);

	END_USE(vq);
	return ret;
}

static void *mango_virtio_net_virtqueue_get_buf_ctx_split(
	struct mango_virtio_net_virtqueue *_vq, unsigned int *len, void **ctx)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	void *ret;
	unsigned int i;
	u16 last_used;

	START_USE(vq);

	if (unlikely(vq->broken)) {
		END_USE(vq);
		return NULL;
	}

	if (!mango_virtio_net_more_used_split(vq)) {
		pr_debug("No more buffers in queue\n");
		END_USE(vq);
		return NULL;
	}

	mango_virtio_net_rmb();

	last_used = (vq->last_used_idx & (vq->split.vring.num - 1));
	i = vq->split.vring.used->ring[last_used].id;
	*len = vq->split.vring.used->ring[last_used].len;

	if (unlikely(i >= vq->split.vring.num)) {
		BAD_RING(vq, "id %u out of range\n", i);
		return NULL;
	}
	if (unlikely(!vq->split.desc_state[i].data)) {
		BAD_RING(vq, "id %u is not a head!\n", i);
		return NULL;
	}

	ret = vq->split.desc_state[i].data;
	mango_virtio_net_detach_buf_split(vq, i, ctx);
	vq->last_used_idx++;

	if (!(vq->split.avail_flags_shadow & VRING_AVAIL_F_NO_INTERRUPT))
		mango_virtio_net_store_mb(&vring_used_event(&vq->split.vring),
					  vq->last_used_idx);

	LAST_ADD_TIME_INVALID(vq);

	END_USE(vq);
	return ret;
}

void *
mango_virtio_net_virtqueue_get_buf_ctx(struct mango_virtio_net_virtqueue *_vq,
				       unsigned int *len, void **ctx)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_get_buf_ctx_packed(_vq, len,
								     ctx);
	else
		return mango_virtio_net_virtqueue_get_buf_ctx_split(_vq, len,
								    ctx);
}

void *mango_virtio_net_virtqueue_get_buf(struct mango_virtio_net_virtqueue *_vq,
					 unsigned int *len)
{
	return mango_virtio_net_virtqueue_get_buf_ctx(_vq, len, NULL);
}

static inline bool
mango_virtio_net_virtqueue_use_indirect(struct mango_virtio_net_virtqueue *_vq,
					unsigned int total_sg)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	return (vq->indirect && total_sg > 1 && vq->vq.num_free);
}

static struct mango_virtio_net_vring_desc *
mango_virtio_net_alloc_indirect_split(struct mango_virtio_net_virtqueue *_vq,
				      unsigned int total_sg, gfp_t gfp)
{
	struct mango_virtio_net_vring_desc *desc;
	unsigned int i;

	gfp &= ~__GFP_HIGHMEM;

	desc = kmalloc_array(total_sg,
			     sizeof(struct mango_virtio_net_vring_desc), gfp);
	if (!desc)
		return NULL;

	for (i = 0; i < total_sg; i++)
		desc[i].next = i + 1;

	return desc;
}

static dma_addr_t mango_virtio_net_vring_map_one_sg(
	const struct mango_virtio_net_vring_virtqueue *vq,
	struct scatterlist *sg, enum dma_data_direction direction)
{
	return dma_map_page(mango_virtio_net_vring_dma_dev(vq), sg_page(sg),
			    sg->offset, sg->length, direction);
}

static int mango_virtio_net_vring_mapping_error(
	const struct mango_virtio_net_vring_virtqueue *vq, dma_addr_t addr)
{
	return dma_mapping_error(mango_virtio_net_vring_dma_dev(vq), addr);
}

static inline unsigned int mango_virtio_net_virtqueue_add_desc_split(
	struct mango_virtio_net_virtqueue *vq,
	struct mango_virtio_net_vring_desc *desc, unsigned int i,
	dma_addr_t addr, unsigned int len, u16 flags, bool indirect)
{
	struct mango_virtio_net_vring_virtqueue *vring =
		to_mango_virtio_net_vvq(vq);
	struct mango_virtio_net_vring_desc_extra *extra =
		vring->split.desc_extra;
	u16 next;

	desc[i].flags = flags;
	desc[i].addr = addr;
	desc[i].len = len;

	if (!indirect) {
		next = extra[i].next;
		desc[i].next = next;

		extra[i].addr = addr;
		extra[i].len = len;
		extra[i].flags = flags;
	} else {
		next = desc[i].next;
	}

	return next;
}

static dma_addr_t mango_virtio_net_vring_map_single(
	const struct mango_virtio_net_vring_virtqueue *vq, void *cpu_addr,
	size_t size, enum dma_data_direction direction)
{
	return dma_map_single(mango_virtio_net_vring_dma_dev(vq), cpu_addr,
			      size, direction);
}

static struct mango_virtio_net_vring_packed_desc *
mango_virtio_net_alloc_indirect_packed(unsigned int total_sg, gfp_t gfp)
{
	struct mango_virtio_net_vring_packed_desc *desc;

	gfp &= ~__GFP_HIGHMEM;

	desc = kmalloc_array(total_sg,
			     sizeof(struct mango_virtio_net_vring_packed_desc),
			     gfp);

	return desc;
}

static int mango_virtio_net_virtqueue_add_indirect_packed(
	struct mango_virtio_net_vring_virtqueue *vq, struct scatterlist *sgs[],
	unsigned int total_sg, unsigned int out_sgs, unsigned int in_sgs,
	void *data, gfp_t gfp)
{
	struct mango_virtio_net_vring_packed_desc *desc;
	struct scatterlist *sg;
	unsigned int i, n, err_idx;
	u16 head, id;
	dma_addr_t addr;

	head = vq->packed.next_avail_idx;
	desc = mango_virtio_net_alloc_indirect_packed(total_sg, gfp);
	if (!desc)
		return -ENOMEM;

	if (unlikely(vq->vq.num_free < 1)) {
		pr_debug("%s: Can't add buf len 1 - avail = 0\n", __func__);
		kfree(desc);
		END_USE(vq);
		return -ENOSPC;
	}

	i = 0;
	id = vq->free_head;
	BUG_ON(id == vq->packed.vring.num);

	for (n = 0; n < out_sgs + in_sgs; n++) {
		for (sg = sgs[n]; sg; sg = sg_next(sg)) {
			addr = mango_virtio_net_vring_map_one_sg(
				vq, sg,
				n < out_sgs ? DMA_TO_DEVICE : DMA_FROM_DEVICE);
			if (mango_virtio_net_vring_mapping_error(vq, addr))
				goto unmap_release;

			desc[i].flags = cpu_to_le16(
				n < out_sgs ? 0 : VRING_DESC_F_WRITE);
			desc[i].addr = cpu_to_le64(addr);
			desc[i].len = cpu_to_le32(sg->length);
			i++;
		}
	}

	addr = mango_virtio_net_vring_map_single(
		vq, desc,
		total_sg * sizeof(struct mango_virtio_net_vring_packed_desc),
		DMA_TO_DEVICE);
	if (mango_virtio_net_vring_mapping_error(vq, addr))
		goto unmap_release;

	vq->packed.vring.desc[head].addr = cpu_to_le64(addr);
	vq->packed.vring.desc[head].len = cpu_to_le32(
		total_sg * sizeof(struct mango_virtio_net_vring_packed_desc));
	vq->packed.vring.desc[head].id = cpu_to_le16(id);

	if (vq->use_dma_api) {
		vq->packed.desc_extra[id].addr = addr;
		vq->packed.desc_extra[id].len =
			total_sg *
			sizeof(struct mango_virtio_net_vring_packed_desc);
		vq->packed.desc_extra[id].flags =
			VRING_DESC_F_INDIRECT | vq->packed.avail_used_flags;
	}

	mango_virtio_net_wmb();
	vq->packed.vring.desc[head].flags = cpu_to_le16(
		VRING_DESC_F_INDIRECT | vq->packed.avail_used_flags);

	vq->vq.num_free -= 1;

	n = head + 1;
	if (n >= vq->packed.vring.num) {
		n = 0;
		vq->packed.avail_wrap_counter ^= 1;
		vq->packed.avail_used_flags ^= 1 << VRING_PACKED_DESC_F_AVAIL |
					       1 << VRING_PACKED_DESC_F_USED;
	}
	vq->packed.next_avail_idx = n;
	vq->free_head = vq->packed.desc_extra[id].next;

	vq->packed.desc_state[id].num = 1;
	vq->packed.desc_state[id].data = data;
	vq->packed.desc_state[id].indir_desc = desc;
	vq->packed.desc_state[id].last = id;

	vq->num_added += 1;

	END_USE(vq);

	return 0;

unmap_release:
	err_idx = i;

	for (i = 0; i < err_idx; i++)
		mango_virtio_net_vring_unmap_desc_packed(vq, &desc[i]);

	kfree(desc);

	END_USE(vq);
	return -ENOMEM;
}

static inline int mango_virtio_net_virtqueue_add_packed(
	struct mango_virtio_net_virtqueue *_vq, struct scatterlist *sgs[],
	unsigned int total_sg, unsigned int out_sgs, unsigned int in_sgs,
	void *data, void *ctx, gfp_t gfp)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	struct mango_virtio_net_vring_packed_desc *desc;
	struct scatterlist *sg;
	unsigned int i, n, c, descs_used, err_idx;
	__le16 head_flags = 0, flags;
	u16 head, id, prev = 0, curr, avail_used_flags;
	int err;

	START_USE(vq);

	BUG_ON(data == NULL);
	BUG_ON(ctx && vq->indirect);

	if (unlikely(vq->broken)) {
		END_USE(vq);
		return -EIO;
	}

	LAST_ADD_TIME_UPDATE(vq);

	BUG_ON(total_sg == 0);

	if (mango_virtio_net_virtqueue_use_indirect(_vq, total_sg)) {
		err = mango_virtio_net_virtqueue_add_indirect_packed(
			vq, sgs, total_sg, out_sgs, in_sgs, data, gfp);
		if (err != -ENOMEM) {
			END_USE(vq);
			return err;
		}
	}

	head = vq->packed.next_avail_idx;
	avail_used_flags = vq->packed.avail_used_flags;

	WARN_ON_ONCE(total_sg > vq->packed.vring.num && !vq->indirect);

	desc = vq->packed.vring.desc;
	i = head;
	descs_used = total_sg;

	if (unlikely(vq->vq.num_free < descs_used)) {
		pr_debug("%s: Can't add buf len %i - avail = %i\n", __func__,
			 descs_used, vq->vq.num_free);
		END_USE(vq);
		return -ENOSPC;
	}

	id = vq->free_head;
	BUG_ON(id == vq->packed.vring.num);

	curr = id;
	c = 0;
	for (n = 0; n < out_sgs + in_sgs; n++) {
		for (sg = sgs[n]; sg; sg = sg_next(sg)) {
			dma_addr_t addr = mango_virtio_net_vring_map_one_sg(
				vq, sg,
				n < out_sgs ? DMA_TO_DEVICE : DMA_FROM_DEVICE);
			if (mango_virtio_net_vring_mapping_error(vq, addr))
				goto unmap_release;

			desc[i].addr = cpu_to_le64(addr);
			desc[i].len = cpu_to_le32(sg->length);
			desc[i].id = cpu_to_le16(id);

			flags = cpu_to_le16(
				vq->packed.avail_used_flags |
				(++c == total_sg ? 0 : VRING_DESC_F_NEXT) |
				(n < out_sgs ? 0 : VRING_DESC_F_WRITE));
			if (i == head)
				head_flags = flags;
			else {
				mango_virtio_net_wmb();
				desc[i].flags = flags;

				if (total_sg > 1)
					trace_mango_virtio_tx_desc_flags(
						_vq->index / 2, i,
						le16_to_cpu(flags));
			}

			if (unlikely(vq->use_dma_api)) {
				vq->packed.desc_extra[curr].addr = addr;
				vq->packed.desc_extra[curr].len = sg->length;
				vq->packed.desc_extra[curr].flags =
					le16_to_cpu(flags);
			}
			prev = curr;
			curr = vq->packed.desc_extra[curr].next;

			if ((unlikely(++i >= vq->packed.vring.num))) {
				i = 0;
				vq->packed.avail_used_flags ^=
					1 << VRING_PACKED_DESC_F_AVAIL |
					1 << VRING_PACKED_DESC_F_USED;
			}
		}
	}

	if (i < head)
		vq->packed.avail_wrap_counter ^= 1;

	vq->vq.num_free -= descs_used;

	vq->packed.next_avail_idx = i;
	vq->free_head = curr;

	vq->packed.desc_state[id].num = descs_used;
	vq->packed.desc_state[id].data = data;
	vq->packed.desc_state[id].indir_desc = ctx;
	vq->packed.desc_state[id].last = prev;

	mango_virtio_net_wmb();
	vq->packed.vring.desc[head].flags = head_flags;
	vq->num_added += descs_used;

	if (total_sg > 1)
		trace_mango_virtio_tx_head_flags(_vq->index / 2, head,
						 le16_to_cpu(head_flags));

	END_USE(vq);

	return 0;

unmap_release:
	err_idx = i;
	i = head;
	curr = vq->free_head;

	vq->packed.avail_used_flags = avail_used_flags;

	for (n = 0; n < total_sg; n++) {
		if (i == err_idx)
			break;
		mango_virtio_net_vring_unmap_state_packed(
			vq, &vq->packed.desc_extra[curr]);
		curr = vq->packed.desc_extra[curr].next;
		i++;
		if (i >= vq->packed.vring.num)
			i = 0;
	}

	END_USE(vq);
	return -EIO;
}

static inline int mango_virtio_net_virtqueue_add_split(
	struct mango_virtio_net_virtqueue *_vq, struct scatterlist *sgs[],
	unsigned int total_sg, unsigned int out_sgs, unsigned int in_sgs,
	void *data, void *ctx, gfp_t gfp)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	struct scatterlist *sg;
	struct mango_virtio_net_vring_desc *desc;
	unsigned int i, n, avail, descs_used, prev = 0, err_idx;
	int head;
	bool indirect;

	START_USE(vq);

	BUG_ON(data == NULL);
	BUG_ON(ctx && vq->indirect);

	if (unlikely(vq->broken)) {
		END_USE(vq);
		return -EIO;
	}

	LAST_ADD_TIME_UPDATE(vq);

	BUG_ON(total_sg == 0);

	head = vq->free_head;

	if (mango_virtio_net_virtqueue_use_indirect(_vq, total_sg))
		desc = mango_virtio_net_alloc_indirect_split(_vq, total_sg,
							     gfp);
	else {
		desc = NULL;
		WARN_ON_ONCE(total_sg > vq->split.vring.num && !vq->indirect);
	}

	if (desc) {
		indirect = true;
		i = 0;
		descs_used = 1;
	} else {
		indirect = false;
		desc = vq->split.vring.desc;
		i = head;
		descs_used = total_sg;
	}

	if (vq->vq.num_free < descs_used) {
		pr_debug("%s: Can't add buf len %i - avail = %i\n", __func__,
			 descs_used, vq->vq.num_free);
		if (indirect)
			kfree(desc);
		END_USE(vq);
		return -ENOSPC;
	}

	for (n = 0; n < out_sgs; n++) {
		for (sg = sgs[n]; sg; sg = sg_next(sg)) {
			dma_addr_t addr = mango_virtio_net_vring_map_one_sg(
				vq, sg, DMA_TO_DEVICE);
			if (mango_virtio_net_vring_mapping_error(vq, addr))
				goto unmap_release;

			prev = i;
			i = mango_virtio_net_virtqueue_add_desc_split(
				_vq, desc, i, addr, sg->length,
				VRING_DESC_F_NEXT, indirect);
		}
	}

	for (; n < (out_sgs + in_sgs); n++) {
		for (sg = sgs[n]; sg; sg = sg_next(sg)) {
			dma_addr_t addr = mango_virtio_net_vring_map_one_sg(
				vq, sg, DMA_FROM_DEVICE);
			if (mango_virtio_net_vring_mapping_error(vq, addr))
				goto unmap_release;

			prev = i;
			i = mango_virtio_net_virtqueue_add_desc_split(
				_vq, desc, i, addr, sg->length,
				VRING_DESC_F_NEXT | VRING_DESC_F_WRITE,
				indirect);
		}
	}

	desc[prev].flags &= ~VRING_DESC_F_NEXT;
	vq->split.desc_extra[prev & (vq->split.vring.num - 1)].flags &=
		~VRING_DESC_F_NEXT;

	if (indirect) {
		dma_addr_t addr = mango_virtio_net_vring_map_single(
			vq, desc,
			total_sg * sizeof(struct mango_virtio_net_vring_desc),
			DMA_TO_DEVICE);
		if (mango_virtio_net_vring_mapping_error(vq, addr))
			goto unmap_release;

		mango_virtio_net_virtqueue_add_desc_split(
			_vq, vq->split.vring.desc, head, addr,
			total_sg * sizeof(struct mango_virtio_net_vring_desc),
			VRING_DESC_F_INDIRECT, false);
	}

	vq->vq.num_free -= descs_used;

	if (indirect)
		vq->free_head = vq->split.desc_extra[head].next;
	else
		vq->free_head = i;

	vq->split.desc_state[head].data = data;
	if (indirect)
		vq->split.desc_state[head].indir_desc = desc;
	else
		vq->split.desc_state[head].indir_desc = ctx;

	avail = vq->split.avail_idx_shadow & (vq->split.vring.num - 1);
	vq->split.vring.avail->ring[avail] = head;

	mango_virtio_net_wmb();
	vq->split.avail_idx_shadow++;
	vq->split.vring.avail->idx = vq->split.avail_idx_shadow;
	vq->num_added++;

	pr_debug("Added buffer head %i to %p\n", head, vq);
	END_USE(vq);

	if (unlikely(vq->num_added == (1 << 16) - 1))
		pr_info("65535 buffers added without notify — kick skipped (HW handles notify)\n");

	return 0;

unmap_release:
	err_idx = i;

	if (indirect)
		i = 0;
	else
		i = head;

	for (n = 0; n < total_sg; n++) {
		if (i == err_idx)
			break;
		if (indirect) {
			mango_virtio_net_vring_unmap_one_split_indirect(
				vq, &desc[i]);
			i = desc[i].next;
		} else {
			i = mango_virtio_net_vring_unmap_one_split(vq, i);
		}
	}

	if (indirect)
		kfree(desc);

	END_USE(vq);
	return -ENOMEM;
}

static inline int
mango_virtio_net_virtqueue_add(struct mango_virtio_net_virtqueue *_vq,
			       struct scatterlist *sgs[], unsigned int total_sg,
			       unsigned int out_sgs, unsigned int in_sgs,
			       void *data, void *ctx, gfp_t gfp)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	if (vq->packed_ring)
		return mango_virtio_net_virtqueue_add_packed(
			_vq, sgs, total_sg, out_sgs, in_sgs, data, ctx, gfp);
	return mango_virtio_net_virtqueue_add_split(_vq, sgs, total_sg, out_sgs,
						    in_sgs, data, ctx, gfp);
}

int mango_virtio_net_virtqueue_add_outbuf(struct mango_virtio_net_virtqueue *vq,
					  struct scatterlist *sg,
					  unsigned int num, void *data,
					  gfp_t gfp)
{
	return mango_virtio_net_virtqueue_add(vq, &sg, num, 1, 0, data, NULL,
					      gfp);
}

static void *mango_virtio_net_virtqueue_detach_unused_buf_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	unsigned int i;
	void *buf;

	START_USE(vq);

	for (i = 0; i < vq->packed.vring.num; i++) {
		if (!vq->packed.desc_state[i].data)
			continue;
		buf = vq->packed.desc_state[i].data;
		mango_virtio_net_detach_buf_packed(vq, i, NULL);
		END_USE(vq);
		return buf;
	}
	BUG_ON(vq->vq.num_free != vq->packed.vring.num);

	END_USE(vq);
	return NULL;
}

static void *mango_virtio_net_virtqueue_detach_unused_buf_split(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	unsigned int i;
	void *buf;

	START_USE(vq);

	for (i = 0; i < vq->split.vring.num; i++) {
		if (!vq->split.desc_state[i].data)
			continue;

		buf = vq->split.desc_state[i].data;
		mango_virtio_net_detach_buf_split(vq, i, NULL);
		vq->split.avail_idx_shadow--;
		vq->split.vring.avail->idx = vq->split.avail_idx_shadow;

		END_USE(vq);
		return buf;
	}

	BUG_ON(vq->vq.num_free != vq->split.vring.num);

	END_USE(vq);
	return NULL;
}

void *mango_virtio_net_virtqueue_detach_unused_buf(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	return vq->packed_ring
		       ? mango_virtio_net_virtqueue_detach_unused_buf_packed(
				 _vq)
		       : mango_virtio_net_virtqueue_detach_unused_buf_split(
				 _vq);
}

int mango_virtio_net_virtqueue_add_inbuf(struct mango_virtio_net_virtqueue *vq,
					 struct scatterlist *sg,
					 unsigned int num, void *data,
					 gfp_t gfp)
{
	return mango_virtio_net_virtqueue_add(vq, &sg, num, 0, 1, data, NULL,
					      gfp);
}

int mango_virtio_net_virtqueue_add_inbuf_ctx(
	struct mango_virtio_net_virtqueue *vq, struct scatterlist *sg,
	unsigned int num, void *data, void *ctx, gfp_t gfp)
{
	return mango_virtio_net_virtqueue_add(vq, &sg, num, 0, 1, data, ctx,
					      gfp);
}

dma_addr_t mango_virtio_net_virtqueue_get_desc_addr_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	BUG_ON(!vq->we_own_ring);

	return vq->packed.ring_dma_addr;
}

dma_addr_t mango_virtio_net_virtqueue_get_device_addr_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	BUG_ON(!vq->we_own_ring);

	return vq->packed.device_event_dma_addr;
}

dma_addr_t mango_virtio_net_virtqueue_get_driver_addr_packed(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);

	BUG_ON(!vq->we_own_ring);

	return vq->packed.driver_event_dma_addr;
}

unsigned int mango_virtio_net_virtqueue_get_vring_size(
	struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	if (vq->packed_ring)
		return vq->packed.vring.num;
	else
		return vq->split.vring.num;
}

static void *
mango_virtio_net_vring_alloc_queue(struct mango_virtio_net_priv *priv,
				   size_t size, dma_addr_t *dma_handle,
				   gfp_t flag)
{
	return dma_alloc_coherent(priv->dev, size, dma_handle, flag);
}

static struct mango_virtio_net_vring_desc_extra *
mango_virtio_net_vring_alloc_desc_extra(
	struct mango_virtio_net_vring_virtqueue *vq, unsigned int num)
{
	struct mango_virtio_net_vring_desc_extra *desc_extra;
	unsigned int i;

	desc_extra =
		kmalloc_array(num,
			      sizeof(struct mango_virtio_net_vring_desc_extra),
			      GFP_KERNEL);
	if (!desc_extra)
		return NULL;

	memset(desc_extra, 0,
	       num * sizeof(struct mango_virtio_net_vring_desc_extra));

	for (i = 0; i < num - 1; i++)
		desc_extra[i].next = i + 1;

	return desc_extra;
}

static void
mango_virtio_net_vring_free_queue(struct mango_virtio_net_priv *priv,
				  size_t size, void *queue,
				  dma_addr_t dma_handle)
{
	dma_free_coherent(priv->dev, size, queue, dma_handle);
}

static inline bool
mango_virtio_net_has_feature(const struct mango_virtio_net_priv *priv,
			     unsigned int fbit)
{
	return priv->features & (ULL(1) << fbit);
}

struct mango_virtio_net_virtqueue *
mango_virtio_net_vring_create_virtqueue_packed(
	struct mango_virtio_net_priv *priv, unsigned int index,
	unsigned int num, unsigned int vring_align, bool may_reduce_num,
	bool context, bool (*notify)(struct mango_virtio_net_virtqueue *),
	const char *name)
{
	struct mango_virtio_net_vring_virtqueue *vq;
	struct mango_virtio_net_vring_packed_desc *ring;
	struct mango_virtio_net_vring_packed_desc_event *driver, *device;
	dma_addr_t ring_dma_addr, driver_event_dma_addr, device_event_dma_addr;
	size_t ring_size_in_bytes, event_size_in_bytes;

	ring_size_in_bytes =
		num * sizeof(struct mango_virtio_net_vring_packed_desc);

	ring = mango_virtio_net_vring_alloc_queue(
		priv, ring_size_in_bytes, &ring_dma_addr,
		GFP_KERNEL | __GFP_NOWARN | __GFP_ZERO);
	if (!ring)
		goto err_ring;

	event_size_in_bytes =
		sizeof(struct mango_virtio_net_vring_packed_desc_event);

	driver = mango_virtio_net_vring_alloc_queue(
		priv, event_size_in_bytes, &driver_event_dma_addr,
		GFP_KERNEL | __GFP_NOWARN | __GFP_ZERO);
	if (!driver)
		goto err_driver;

	device = mango_virtio_net_vring_alloc_queue(
		priv, event_size_in_bytes, &device_event_dma_addr,
		GFP_KERNEL | __GFP_NOWARN | __GFP_ZERO);
	if (!device)
		goto err_device;

	vq = kmalloc(sizeof(*vq), GFP_KERNEL);
	if (!vq)
		goto err_vq;

	vq->vq.name = name;
	vq->vq.num_free = num;
	vq->vq.index = index;
	vq->we_own_ring = true;
	vq->notify = notify;
	vq->broken = false;
	vq->last_used_idx = 0 | (1 << VRING_PACKED_EVENT_F_WRAP_CTR);
	vq->event_triggered = false;
	vq->num_added = 0;
	vq->packed_ring = true;
	vq->use_dma_api = true;
#ifdef DEBUG
	vq->in_use = false;
	vq->last_add_time_valid = false;
#endif

	vq->indirect = mango_virtio_net_has_feature(
			       priv, VIRTIO_RING_F_INDIRECT_DESC) &&
		       !context;
	vq->event = mango_virtio_net_has_feature(priv, VIRTIO_RING_F_EVENT_IDX);

	if (mango_virtio_net_has_feature(priv, VIRTIO_F_ORDER_PLATFORM))
		vq->weak_barriers = false;

	vq->packed.ring_dma_addr = ring_dma_addr;
	vq->packed.driver_event_dma_addr = driver_event_dma_addr;
	vq->packed.device_event_dma_addr = device_event_dma_addr;

	vq->packed.ring_size_in_bytes = ring_size_in_bytes;
	vq->packed.event_size_in_bytes = event_size_in_bytes;

	vq->packed.vring.num = num;
	vq->packed.vring.desc = ring;
	vq->packed.vring.driver = driver;
	vq->packed.vring.device = device;

	vq->packed.next_avail_idx = 0;
	vq->packed.avail_wrap_counter = 1;
	vq->packed.event_flags_shadow = 0;
	vq->packed.avail_used_flags = 1 << VRING_PACKED_DESC_F_AVAIL;
	vq->vq.priv = priv;

	vq->packed.desc_state = kmalloc_array(
		num, sizeof(struct mango_virtio_net_vring_desc_state_packed),
		GFP_KERNEL);
	if (!vq->packed.desc_state)
		goto err_desc_state;

	memset(vq->packed.desc_state, 0,
	       num * sizeof(struct mango_virtio_net_vring_desc_state_packed));

	vq->free_head = 0;

	vq->packed.desc_extra =
		mango_virtio_net_vring_alloc_desc_extra(vq, num);
	if (!vq->packed.desc_extra)
		goto err_desc_extra;

	spin_lock(&priv->mango_vqs_list_lock);
	list_add_tail(&vq->vq.list, &priv->mango_vqs);
	spin_unlock(&priv->mango_vqs_list_lock);
	return &vq->vq;

err_desc_extra:
	kfree(vq->packed.desc_state);
err_desc_state:
	kfree(vq);
err_vq:
	mango_virtio_net_vring_free_queue(priv, event_size_in_bytes, device,
					  device_event_dma_addr);
err_device:
	mango_virtio_net_vring_free_queue(priv, event_size_in_bytes, driver,
					  driver_event_dma_addr);
err_driver:
	mango_virtio_net_vring_free_queue(priv, ring_size_in_bytes, ring,
					  ring_dma_addr);
err_ring:
	return NULL;
}

void mango_virtio_net_vring_del_virtqueue(struct mango_virtio_net_virtqueue *_vq)
{
	struct mango_virtio_net_vring_virtqueue *vq =
		to_mango_virtio_net_vvq(_vq);
	struct mango_virtio_net_priv *priv = vq->vq.priv;

	spin_lock(&priv->mango_vqs_list_lock);
	list_del(&_vq->list);
	spin_unlock(&priv->mango_vqs_list_lock);

	if (vq->we_own_ring) {
		if (vq->packed_ring) {
			mango_virtio_net_vring_free_queue(
				priv, vq->packed.ring_size_in_bytes,
				vq->packed.vring.desc,
				vq->packed.ring_dma_addr);

			mango_virtio_net_vring_free_queue(
				priv, vq->packed.event_size_in_bytes,
				vq->packed.vring.driver,
				vq->packed.driver_event_dma_addr);

			mango_virtio_net_vring_free_queue(
				priv, vq->packed.event_size_in_bytes,
				vq->packed.vring.device,
				vq->packed.device_event_dma_addr);

			kfree(vq->packed.desc_state);
			kfree(vq->packed.desc_extra);
		} else {
			mango_virtio_net_vring_free_queue(
				priv, vq->split.queue_size_in_bytes,
				vq->split.vring.desc, vq->split.queue_dma_addr);
		}
	}
	if (!vq->packed_ring) {
		kfree(vq->split.desc_state);
		kfree(vq->split.desc_extra);
	}
	kfree(vq);
}
