// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/net/virtio_net.c
 * Copyright 2007 Rusty Russell <rusty@rustcorp.com.au> IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_VIRTIO_NET_H_
#define _MANGO_VIRTIO_NET_H_

#include <linux/types.h>
#include <linux/virtio_config.h>
#include <linux/virtio_net.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/average.h>
#include <linux/scatterlist.h>
#include <linux/ethtool.h>
#include <linux/devlink.h>
#include <linux/pci.h>
#include <linux/atomic.h>
#include <net/devlink.h>

#include "mango_page_alloc.h"

struct mango_core_dev;
struct mango_mgmt_port;

#define MANGO_VRITIO_NET_DRIVER_NAME "mango_virtio_net_custom_pf"
#define MANGO_VRITIO_NET_DRIVER_VERSION "1.0.0"

#define MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS 256
#define MANGO_VIRTIO_NET_MAX_NAME 40
#define MANGO_VIRTIO_NET_MAX_RX_QUEUE 32
#define MANGO_VIRTIO_NET_MAX_TX_QUEUE 32
#define VIRTIO_NET_NO_JUMBO_MTU 1500
#define VIRTIO_NET_JUMBO_MTU 9000

#define MAX_IRQ_VECS (64)

#define MANGO_VIRTIO_COMMON_FEATURES                                           \
	((1ULL << VIRTIO_F_ANY_LAYOUT) | (1ULL << VIRTIO_F_VERSION_1) |        \
	 (1ULL << VIRTIO_F_ORDER_PLATFORM))

#define CHECK_VQ_ENOUGH(num_free) (num_free >= 2 + MAX_SKB_FRAGS)

#define VIRTIO_ORPHAN_FLAG BIT(1)

static inline bool is_orphan_skb(void *ptr)
{
	return (unsigned long)ptr & VIRTIO_ORPHAN_FLAG;
}

static inline void *skb_to_ptr(struct sk_buff *skb, bool orphan)
{
	return (void *)((unsigned long)skb | (orphan ? VIRTIO_ORPHAN_FLAG : 0));
}

static inline struct sk_buff *ptr_to_skb(void *ptr)
{
	return (struct sk_buff *)((unsigned long)ptr & ~VIRTIO_ORPHAN_FLAG);
}

DECLARE_EWMA(pkt_len, 0, 64)

struct mango_vring_info {
	u64 desc;
	u16 size;
};
struct mango_virtio_net_stat_desc {
	char desc[ETH_GSTRING_LEN];
	size_t offset;
};

struct mango_virtio_net_tx_free_stats {
	u64 packets;
	u64 bytes;
	u64 napi_packets;
	u64 napi_bytes;
};

struct mango_virtio_net_tx_stats {
	struct u64_stats_sync syncp;
	u64 packets;
	u64 bytes;
	u64 kicks;
	u64 tx_timeouts;
};

struct mango_virtio_net_rx_stats {
	struct u64_stats_sync syncp;
	u64 packets;
	u64 bytes;
	u64 drops;
	u64 kicks;
	u64 csum_sw_verify;
};

#define MANGO_TX_STAT(prefix, m) offsetof(struct mango_##prefix##_tx_stats, m)
#define MANGO_RX_STAT(prefix, m) offsetof(struct mango_##prefix##_rx_stats, m)

static const struct mango_virtio_net_stat_desc
	mango_virtio_net_tx_stats_desc[] = {
		{ "packets", MANGO_TX_STAT(virtio_net, packets) },
		{ "bytes", MANGO_TX_STAT(virtio_net, bytes) },
		{ "kicks", MANGO_TX_STAT(virtio_net, kicks) }
	};

static const struct mango_virtio_net_stat_desc
	mango_virtio_net_rx_stats_desc[] = {
		{ "packets", MANGO_RX_STAT(virtio_net, packets) },
		{ "bytes", MANGO_RX_STAT(virtio_net, bytes) },
		{ "drops", MANGO_RX_STAT(virtio_net, drops) },
		{ "kicks", MANGO_RX_STAT(virtio_net, kicks) },
		{ "csum_sw_verify", MANGO_RX_STAT(virtio_net, csum_sw_verify) }
	};

#define MANGO_VIRTIO_NET_TX_STATS_LEN ARRAY_SIZE(mango_virtio_net_tx_stats_desc)
#define MANGO_VIRTIO_NET_RX_STATS_LEN ARRAY_SIZE(mango_virtio_net_rx_stats_desc)

#define MANGO_VIRTIO_NET_RX_FILL_STATS_LEN 2

struct mango_virtio_net_queue {
	struct mango_virtio_net_virtqueue *vq;
	struct napi_struct napi;
	struct list_head irq_node;

	u16 index;
	u32 enable : 1;
	u32 vector_index;

	char name[MANGO_VIRTIO_NET_MAX_NAME];

	struct scatterlist sg[MAX_SKB_FRAGS + 2];
};

struct mango_virtio_net_rx_fill {
	u64 starve_events;
};

struct mango_virtio_net_rx_virtqueue {
	struct mango_virtio_net_queue common;

	struct mango_virtio_net_rx_stats stats;

	struct page *pages;
	struct mango_page_alloc *pa;

	struct ewma_pkt_len mrg_avg_pkt_len;
	unsigned int min_buf_len;

	struct mango_virtio_net_rx_fill fill;
};

struct mango_virtio_net_tx_virtqueue {
	struct mango_virtio_net_queue common;

	struct mango_virtio_net_tx_stats stats;
};

enum mango_virtio_net_link_report {
	MANGO_VIRTIO_NET_LINK_NONE,
	MANGO_VIRTIO_NET_LINK_DOWN,
	MANGO_VIRTIO_NET_LINK_UNKNOWN,
	MANGO_VIRTIO_NET_LINK_UP,
};

struct mango_virtio_net_priv {
	struct net_device *netdev;
	struct device *dev;
	struct device *devlink_dev;
	struct devlink *devlink_parent;
	struct mango_core_dev *core;

	struct mango_virtio_net_rx_virtqueue *rx_virtqs;
	struct mango_virtio_net_tx_virtqueue *tx_virtqs;
	struct mango_vring_info *vring_info;
	struct mango_virtio_net_port *port;
	struct mango_virtio_net_dev_specific_ops *dev_ops;

	u64 features;

	u32 queue_num;
	u32 queue_size;
	u32 queue_align;
	u32 queue_pairs;

	u32 rx_fill_target;

	bool affinity_hint_set;
	int irq_vector_map[MAX_IRQ_VECS];
	u16 irq_num_vecs;
	u16 irq_vec_start;
	u16 irq_vec_end;

	u8 hdr_len;
	u8 rx_hdr_len;

	bool any_header_sg;

	bool mergeable_rx_bufs;
	bool big_packets;

	struct delayed_work refill;
	bool refill_enabled;
	spinlock_t refill_lock;

	struct delayed_work link_work;
	enum mango_virtio_net_link_report link_reported;

	struct delayed_work ring_check;
	int ring_hole[MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS];

	struct mutex netdev_lock;
	bool netdev_up;

	u8 duplex;
	u32 speed;
	u8 net_port;

	struct list_head mango_vqs;
	spinlock_t mango_vqs_list_lock;

	bool use_bql;

	struct mutex event_lock;

	bool enable_gso_by_default;
	bool enable_tx_csum_by_default;
	bool enable_rx_csum_by_default;

	bool tx_csum_ipv4_only;

	unsigned long ipaddr;
	unsigned long submask;
	u8 macaddr[6];

	struct list_head event_ipaddr;
	struct list_head event_submask;
	struct list_head event_macaddr;

	void *user_data;

	struct mango_mgmt_port *mgmt_port;

	void (*report_fatal)(struct mango_virtio_net_priv *priv,
			     const char *reason);
	atomic_t fatal_reported;
};

static inline void
mango_virtio_net_report_fatal(struct mango_virtio_net_priv *priv,
			      const char *reason)
{
	if (!priv || !priv->report_fatal)
		return;
	if (atomic_xchg(&priv->fatal_reported, 1))
		return;
	priv->report_fatal(priv, reason);
}

#define MANGO_VIRTIO_NET_DEV_STATE_LEN 192

int mango_virtio_net_dev_state_fmt(struct mango_virtio_net_priv *priv,
				   char *buf, size_t size);

struct mango_virtio_net_port {
	u16 port_num;

	struct device *dev;
	struct mango_virtio_net_priv *priv;
	struct devlink *devlink;
	struct devlink_port devlink_port;
};

struct mango_virtio_net_padded_vnet_hdr {
	struct virtio_net_hdr_mrg_rxbuf hdr;
	char padding[4];
};

typedef struct mango_virtio_net_config {
	struct device *dev;
	struct device *devlink_dev;
	struct devlink *devlink_parent;
	struct mango_core_dev *core;
	bool use_bql;
	struct mango_virtio_net_dev_specific_ops *dev_ops;
	struct mango_mgmt_port *mgmt_port;
} mango_virtio_net_config_t;

struct mango_virtio_net_rss_ops {
	bool (*is_enabled)(struct mango_virtio_net_priv *priv);
	u32 (*get_indir_size)(struct mango_virtio_net_priv *priv);
	u32 (*get_key_size)(struct mango_virtio_net_priv *priv);
	int (*get_indir)(struct mango_virtio_net_priv *priv, u32 *out,
			 u32 count);
	int (*get_key)(struct mango_virtio_net_priv *priv, u8 *out, u32 count);
};

struct mango_virtio_net_coalesce_ops {
	int (*get)(struct mango_virtio_net_priv *priv,
		   struct ethtool_coalesce *ec);
	int (*set)(struct mango_virtio_net_priv *priv,
		   const struct ethtool_coalesce *ec);
};

struct mango_virtio_net_dev_specific_ops {
	void (*notify_hw)(struct mango_virtio_net_priv *, bool, u16);
	int (*vq2rxq)(struct mango_virtio_net_virtqueue *);
	int (*vq2txq)(struct mango_virtio_net_virtqueue *);
	u16 (*select_queue)(struct mango_virtio_net_priv *, struct sk_buff *);

	struct mango_virtio_net_rss_ops *rss_ops;

	struct mango_virtio_net_coalesce_ops *coalesce_ops;
};

static inline bool mango_virtio_net_has_port(struct mango_virtio_net_priv *priv)
{
	return priv->mgmt_port;
}

static inline struct mango_core_dev *
priv_get_core(struct mango_virtio_net_priv *priv)
{
	return priv ? priv->core : NULL;
}

void mango_virtio_net_free_old_tx_skbs(
	struct mango_virtio_net_tx_virtqueue *txq, bool in_napi);

void mango_virtio_net_napi_schedule(struct napi_struct *napi,
				    struct mango_virtio_net_virtqueue *vq);
void mango_virtio_net_napi_enable(struct mango_virtio_net_virtqueue *vq,
				  struct napi_struct *napi);
void mango_virtio_net_napi_tx_enable(struct mango_virtio_net_priv *priv,
				     struct mango_virtio_net_virtqueue *vq,
				     struct napi_struct *napi);
void mango_virtio_net_napi_tx_disable(struct napi_struct *napi);

struct virtio_net_hdr_mrg_rxbuf *
mango_virtio_net_skb_vnet_hdr(struct sk_buff *skb);

void mango_virtio_net_enable_delayed_refill(struct mango_virtio_net_priv *priv);
void mango_virtio_net_disable_delayed_refill(struct mango_virtio_net_priv *priv);

void mango_virtio_net_link_start(struct mango_virtio_net_priv *priv);
void mango_virtio_net_link_stop(struct mango_virtio_net_priv *priv);
void mango_virtio_net_ring_check_start(struct mango_virtio_net_priv *priv);
void mango_virtio_net_ring_check_stop(struct mango_virtio_net_priv *priv);
bool mango_virtio_net_try_fill_recv(struct mango_virtio_net_priv *priv,
				    struct mango_virtio_net_rx_virtqueue *rxq,
				    gfp_t gfp);

void mango_virtio_net_set_ethtool_ops(struct net_device *netdev);

void mango_virtio_net_start(struct mango_virtio_net_priv *priv);
void mango_virtio_net_stop(struct mango_virtio_net_priv *priv);

unsigned int
mango_virtio_net_mergeable_min_buf_len(struct mango_virtio_net_priv *priv,
				       struct mango_virtio_net_virtqueue *vq);
int mango_virtio_net_alloc_vqs(struct mango_virtio_net_priv *priv);
void mango_virtio_net_free_vqs(struct mango_virtio_net_priv *priv);
struct mango_virtio_net_priv *
mango_virtio_net_alloc_netdev(struct mango_virtio_net_config *config);
void mango_virtio_net_remove_vq_common(struct mango_virtio_net_priv *priv);
void mango_virtio_net_free_unused_bufs(struct mango_virtio_net_priv *priv);

enum mango_virtio_net_event_type {
	MANGO_VIRTIO_NET_EVENT_TYPE_NONE = 0,
	MANGO_VIRTIO_NET_EVENT_TYPE_IPADDR,
	MANGO_VIRTIO_NET_EVENT_TYPE_SUBMASK,
	MANGO_VIRTIO_NET_EVENT_TYPE_MACADDR,
};

typedef void (*mango_virtio_net_event_fn)(void *, unsigned long);

struct mango_virtio_net_event {
	enum mango_virtio_net_event_type type;
	struct list_head node;
	mango_virtio_net_event_fn fn;
	void *data;
};

void mango_virtio_net_register_event(struct mango_virtio_net_priv *priv,
				     enum mango_virtio_net_event_type type,
				     void *data, mango_virtio_net_event_fn fn);
void mango_virtio_net_unregister_event(struct mango_virtio_net_priv *priv,
				       enum mango_virtio_net_event_type type,
				       void *data);
void mango_virtio_net_notify_ip_address(struct mango_virtio_net_priv *priv,
					unsigned long addr);
void mango_virtio_net_notify_subnet_mask(struct mango_virtio_net_priv *priv,
					 unsigned long addr);
void mango_virtio_net_notify_mac_address(struct mango_virtio_net_priv *priv,
					 unsigned long addr);
void mango_virtio_net_setup_offload_features(struct mango_virtio_net_priv *priv);

#endif
