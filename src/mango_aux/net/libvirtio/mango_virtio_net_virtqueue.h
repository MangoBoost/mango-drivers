// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/virtio/virtio_ring.c
 * Copyright 2007 Rusty Russell IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_VIRTIO_NET_VIRTQUEUE_H_
#define _MANGO_VIRTIO_NET_VIRTQUEUE_H_

#include <linux/types.h>
#include <linux/scatterlist.h>
#include <linux/spinlock.h>
#include <linux/virtio.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/module.h>
#include <linux/hrtimer.h>
#include <asm/barrier.h>

#include "mango_virtio_net.h"
#include "mango_virtio_net_vring.h"

#define to_mango_priv(vq) ((struct mango_virtio_net_priv *)(vq)->vq.priv)
#ifdef DEBUG
#define BAD_RING(_vq, fmt, args...)                                            \
	do {                                                                   \
		struct mango_virtio_net_priv *__priv = to_mango_priv(_vq);     \
		dev_err(__priv->dev, "%s:" fmt, (_vq)->vq.name, ##args);       \
		BUG();                                                         \
	} while (0)
#define START_USE(_vq)                                                         \
	do {                                                                   \
		if ((_vq)->in_use)                                             \
			panic("%s:in_use = %i\n", (_vq)->vq.name,              \
			      (_vq)->in_use);                                  \
		(_vq)->in_use = __LINE__;                                      \
	} while (0)
#define END_USE(_vq)                                                           \
	do {                                                                   \
		BUG_ON(!(_vq)->in_use);                                        \
		(_vq)->in_use = 0;                                             \
	} while (0)
#define LAST_ADD_TIME_UPDATE(_vq)                                              \
	do {                                                                   \
		ktime_t now = ktime_get();                                     \
                                                                               \
		if ((_vq)->last_add_time_valid)                                \
			WARN_ON(ktime_to_ms(ktime_sub(                         \
					now, (_vq)->last_add_time)) > 100);    \
		(_vq)->last_add_time = now;                                    \
		(_vq)->last_add_time_valid = true;                             \
	} while (0)
#define LAST_ADD_TIME_CHECK(_vq)                                               \
	do {                                                                   \
		if ((_vq)->last_add_time_valid) {                              \
			WARN_ON(ktime_to_ms(ktime_sub(ktime_get(),             \
						      (_vq)->last_add_time)) > \
				100);                                          \
		}                                                              \
	} while (0)
#define LAST_ADD_TIME_INVALID(_vq) ((_vq)->last_add_time_valid = false)
#else
#define BAD_RING(_vq, fmt, args...)                                            \
	do {                                                                   \
		dev_err(to_mango_priv(_vq)->dev, "%s:" fmt, (_vq)->vq.name,    \
			##args);                                               \
		(_vq)->broken = true;                                          \
	} while (0)
#define START_USE(vq)
#define END_USE(vq)
#define LAST_ADD_TIME_UPDATE(vq)
#define LAST_ADD_TIME_CHECK(vq)
#define LAST_ADD_TIME_INVALID(vq)
#endif

static inline void mango_virtio_net_mb(void)
{
	mb();
}

static inline void mango_virtio_net_rmb(void)
{
	dma_rmb();
}

static inline void mango_virtio_net_wmb(void)
{
	dma_wmb();
}

#define mango_virtio_net_store_mb(p, v)                                        \
	do {                                                                   \
		WRITE_ONCE(*(p), (v));                                         \
		mb();                                                          \
	} while (0)

struct mango_virtio_net_virtqueue {
	struct list_head list;
	const char *name;
	unsigned int index;
	unsigned int num_free;
	void *priv;
	unsigned int hw_vq_id;
};

struct mango_virtio_net_vring_desc_state_split {
	void *data;
	struct mango_virtio_net_vring_desc *indir_desc;
};

struct mango_virtio_net_vring_desc_state_packed {
	void *data;
	struct mango_virtio_net_vring_packed_desc *indir_desc;
	u16 num;
	u16 last;
};

struct mango_virtio_net_vring_desc_extra {
	dma_addr_t addr;
	u32 len;
	u16 flags;
	u16 next;
};

struct mango_virtio_net_vring_virtqueue {
	struct mango_virtio_net_virtqueue vq;

	bool packed_ring;

	bool use_dma_api;

	bool weak_barriers;

	bool broken;

	bool indirect;

	bool event;

	unsigned int free_head;
	unsigned int num_added;

	u16 last_used_idx;

	bool event_triggered;

	union {
		struct {
			struct mango_virtio_net_vring vring;

			u16 avail_flags_shadow;

			u16 avail_idx_shadow;

			struct mango_virtio_net_vring_desc_state_split
				*desc_state;
			struct mango_virtio_net_vring_desc_extra *desc_extra;

			dma_addr_t queue_dma_addr;
			size_t queue_size_in_bytes;
		} split;

		struct {
			struct {
				unsigned int num;
				struct mango_virtio_net_vring_packed_desc *desc;
				struct mango_virtio_net_vring_packed_desc_event
					*driver;
				struct mango_virtio_net_vring_packed_desc_event
					*device;
			} vring;

			bool avail_wrap_counter;

			u16 avail_used_flags;

			u16 next_avail_idx;

			u16 event_flags_shadow;

			struct mango_virtio_net_vring_desc_state_packed
				*desc_state;
			struct mango_virtio_net_vring_desc_extra *desc_extra;

			dma_addr_t ring_dma_addr;
			dma_addr_t driver_event_dma_addr;
			dma_addr_t device_event_dma_addr;
			size_t ring_size_in_bytes;
			size_t event_size_in_bytes;
		} packed;
	};

	bool (*notify)(struct mango_virtio_net_virtqueue *vq);

	bool we_own_ring;

#ifdef DEBUG
	u32 in_use;

	bool last_add_time_valid;
	ktime_t last_add_time;
#endif
};

#define to_mango_virtio_net_vvq(_vq)                                           \
	container_of(_vq, struct mango_virtio_net_vring_virtqueue, vq)
struct mango_virtio_net_virtqueue *
mango_virtio_net_vring_create_virtqueue_packed(
	struct mango_virtio_net_priv *priv, unsigned int index,
	unsigned int num, unsigned int vring_align, bool may_reduce_num,
	bool context, bool (*notify)(struct mango_virtio_net_virtqueue *),
	const char *name);
void mango_virtio_net_vring_del_virtqueue(
	struct mango_virtio_net_virtqueue *_vq);

dma_addr_t mango_virtio_net_virtqueue_get_desc_addr_packed(
	struct mango_virtio_net_virtqueue *_vq);
dma_addr_t mango_virtio_net_virtqueue_get_device_addr_packed(
	struct mango_virtio_net_virtqueue *_vq);
dma_addr_t mango_virtio_net_virtqueue_get_driver_addr_packed(
	struct mango_virtio_net_virtqueue *_vq);
unsigned int mango_virtio_net_virtqueue_get_vring_size(
	struct mango_virtio_net_virtqueue *_vq);

bool mango_virtio_net_virtqueue_kick_prepare(
	struct mango_virtio_net_virtqueue *_vq);
void mango_virtio_net_virtqueue_disable_cb(
	struct mango_virtio_net_virtqueue *_vq);
unsigned mango_virtio_net_virtqueue_enable_cb_prepare(
	struct mango_virtio_net_virtqueue *_vq);
bool mango_virtio_net_virtqueue_poll(struct mango_virtio_net_virtqueue *_vq,
				     unsigned last_used_idx);
bool mango_virtio_net_virtqueue_more_used(
	struct mango_virtio_net_virtqueue *_vq);
int mango_virtio_net_virtqueue_ring_hole(struct mango_virtio_net_virtqueue *_vq);
bool mango_virtio_net_virtqueue_enable_cb(
	struct mango_virtio_net_virtqueue *_vq);
bool mango_virtio_net_virtqueue_enable_cb_delayed(
	struct mango_virtio_net_virtqueue *_vq);

void *
mango_virtio_net_virtqueue_get_buf_ctx(struct mango_virtio_net_virtqueue *_vq,
				       unsigned int *len, void **ctx);
void *mango_virtio_net_virtqueue_get_buf(struct mango_virtio_net_virtqueue *_vq,
					 unsigned int *len);
int mango_virtio_net_virtqueue_add_outbuf(struct mango_virtio_net_virtqueue *vq,
					  struct scatterlist *sg,
					  unsigned int num, void *data,
					  gfp_t gfp);
void *mango_virtio_net_virtqueue_detach_unused_buf(
	struct mango_virtio_net_virtqueue *_vq);
int mango_virtio_net_virtqueue_add_inbuf(struct mango_virtio_net_virtqueue *vq,
					 struct scatterlist *sg,
					 unsigned int num, void *data,
					 gfp_t gfp);
int mango_virtio_net_virtqueue_add_inbuf_ctx(
	struct mango_virtio_net_virtqueue *vq, struct scatterlist *sg,
	unsigned int num, void *data, void *ctx, gfp_t gfp);

#endif
