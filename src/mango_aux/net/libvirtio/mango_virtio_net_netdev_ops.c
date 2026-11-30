// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/net/virtio_net.c
 * Copyright 2007 Rusty Russell <rusty@rustcorp.com.au> IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/skbuff.h>
#include <linux/string.h>
#include <linux/seqlock.h>
#include <net/dst.h>

#include <mango_compat/netdev.h>
#include <mango_compat/u64_stats.h>

#include "mango_virtio_net_netdev_ops.h"
#include "mango_virtio_net_virtqueue.h"
#include "port_api.h"

static void
mango_virtio_net_disable_queue_pair(struct mango_virtio_net_priv *priv,
				    int qp_index)
{
	mango_virtio_net_napi_tx_disable(
		&priv->tx_virtqs[qp_index].common.napi);
	napi_disable(&priv->rx_virtqs[qp_index].common.napi);
}

static void
mango_virtio_net_enable_queue_pair(struct mango_virtio_net_priv *priv,
				   int qp_index)
{
	mango_virtio_net_napi_enable(priv->rx_virtqs[qp_index].common.vq,
				     &priv->rx_virtqs[qp_index].common.napi);
	netdev_tx_reset_queue(netdev_get_tx_queue(priv->netdev, qp_index));
	mango_virtio_net_napi_tx_enable(priv,
					priv->tx_virtqs[qp_index].common.vq,
					&priv->tx_virtqs[qp_index].common.napi);
}

int mango_virtio_net_open_netdev(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	int i;

	mutex_lock(&priv->netdev_lock);
	if (priv->netdev_up) {
		mutex_unlock(&priv->netdev_lock);
		return 0;
	}

	mango_virtio_net_enable_delayed_refill(priv);

	for (i = 0; i < priv->queue_pairs; i++) {
		if (i < MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS) {
			if (!mango_virtio_net_try_fill_recv(
				    priv, &priv->rx_virtqs[i], GFP_KERNEL))
				schedule_delayed_work(&priv->refill, 0);
		}

		mango_virtio_net_enable_queue_pair(priv, i);
	}

	netif_tx_start_all_queues(dev);
	mango_virtio_net_link_start(priv);

	mango_virtio_net_ring_check_start(priv);

	priv->netdev_up = true;
	mutex_unlock(&priv->netdev_lock);

	return 0;
}

int mango_virtio_net_stop_netdev(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	int i;

	mango_virtio_net_link_stop(priv);
	mango_virtio_net_ring_check_stop(priv);

	mutex_lock(&priv->netdev_lock);
	if (!priv->netdev_up) {
		mutex_unlock(&priv->netdev_lock);
		return 0;
	}

	netif_carrier_off(dev);
	netif_tx_stop_all_queues(dev);

	mango_virtio_net_disable_delayed_refill(priv);
	cancel_delayed_work_sync(&priv->refill);

	for (i = 0; i < priv->queue_pairs; i++)
		mango_virtio_net_disable_queue_pair(priv, i);

	priv->netdev_up = false;
	mutex_unlock(&priv->netdev_lock);

	return 0;
}

static inline int
mango_virtio_net_virtio_net_hdr_from_skb(const struct sk_buff *skb,
					 struct virtio_net_hdr *hdr,
					 bool has_data_valid, int vlan_hlen)
{
	memset(hdr, 0, sizeof(*hdr));

	if (skb_is_gso(skb)) {
		struct skb_shared_info *sinfo = skb_shinfo(skb);

		hdr->hdr_len = skb_headlen(skb);
		hdr->gso_size = sinfo->gso_size;

		if (sinfo->gso_type & SKB_GSO_TCPV4)
			hdr->gso_type = VIRTIO_NET_HDR_GSO_TCPV4;
		else if (sinfo->gso_type & SKB_GSO_TCPV6)
			hdr->gso_type = VIRTIO_NET_HDR_GSO_TCPV6;
		else
			return -EINVAL;

		if (sinfo->gso_type & SKB_GSO_TCP_ECN)
			hdr->gso_type |= VIRTIO_NET_HDR_GSO_ECN;
	} else {
		hdr->gso_type = VIRTIO_NET_HDR_GSO_NONE;
	}

	if (skb->ip_summed == CHECKSUM_PARTIAL) {
		hdr->flags = VIRTIO_NET_HDR_F_NEEDS_CSUM;
		hdr->csum_start = skb_checksum_start_offset(skb) + vlan_hlen;
		hdr->csum_offset = skb->csum_offset;
	} else if (has_data_valid && skb->ip_summed == CHECKSUM_UNNECESSARY) {
		hdr->flags = VIRTIO_NET_HDR_F_DATA_VALID;
	}

	return 0;
}

static int mango_virtio_net_xmit_skb(struct mango_virtio_net_tx_virtqueue *txq,
				     struct sk_buff *skb, bool orphan)
{
	struct virtio_net_hdr_mrg_rxbuf *hdr;
	struct mango_virtio_net_priv *priv = txq->common.vq->priv;
	int num_sg;
	unsigned hdr_len = priv->hdr_len;
	bool can_push;

	can_push = priv->any_header_sg &&
		   !((unsigned long)skb->data & (__alignof__(*hdr) - 1)) &&
		   !skb_header_cloned(skb) && skb_headroom(skb) >= hdr_len;

	if (can_push)
		hdr = (struct virtio_net_hdr_mrg_rxbuf *)(skb->data - hdr_len);
	else
		hdr = mango_virtio_net_skb_vnet_hdr(skb);

	if (mango_virtio_net_virtio_net_hdr_from_skb(skb, &hdr->hdr, false, 0))
		return -EPROTO;

	if (priv->mergeable_rx_bufs)
		hdr->num_buffers = 0;

	sg_init_table(txq->common.sg,
		      skb_shinfo(skb)->nr_frags +
			      (can_push || hdr_len == 0 ? 1 : 2));

	if (can_push) {
		__skb_push(skb, hdr_len);
		num_sg = skb_to_sgvec(skb, txq->common.sg, 0, skb->len);
		if (unlikely(num_sg < 0))
			return num_sg;
		__skb_pull(skb, hdr_len);
	} else if (hdr_len == 0) {
		num_sg = skb_to_sgvec(skb, txq->common.sg, 0, skb->len);
		if (unlikely(num_sg < 0))
			return num_sg;
	} else {
		sg_set_buf(txq->common.sg, hdr, hdr_len);
		num_sg = skb_to_sgvec(skb, txq->common.sg + 1, 0, skb->len);
		if (unlikely(num_sg < 0))
			return num_sg;
		num_sg++;
	}

	return mango_virtio_net_virtqueue_add_outbuf(txq->common.vq,
						     txq->common.sg, num_sg,
						     skb_to_ptr(skb, orphan),
						     GFP_ATOMIC);
}

static void
__check_sq_full_and_disable(struct mango_virtio_net_priv *priv,
			    struct mango_virtio_net_tx_virtqueue *txq,
			    struct net_device *dev, int qnum)
{
	if (CHECK_VQ_ENOUGH(txq->common.vq->num_free))
		return;

	netif_tx_stop_queue(netdev_get_tx_queue(dev, qnum));

	if (txq->common.napi.weight) {
		if (unlikely(!mango_virtio_net_virtqueue_enable_cb_delayed(
			    txq->common.vq)))
			mango_virtio_net_napi_schedule(&txq->common.napi,
						       txq->common.vq);
	} else if (unlikely(!mango_virtio_net_virtqueue_enable_cb_delayed(
			   txq->common.vq))) {
		mango_virtio_net_free_old_tx_skbs(txq, false);
		if (CHECK_VQ_ENOUGH(txq->common.vq->num_free)) {
			netif_start_subqueue(dev, qnum);
			mango_virtio_net_virtqueue_disable_cb(txq->common.vq);
		}
	}
}

netdev_tx_t mango_virtio_net_start_xmit_frame(struct sk_buff *skb,
					      struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	int qnum = skb_get_queue_mapping(skb);
	struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[qnum];
	int err;
	struct netdev_queue *net_txq = netdev_get_tx_queue(dev, qnum);
	bool xmit_more = netdev_xmit_more();
	bool use_napi = txq->common.napi.weight;
	bool kick;

	do {
		if (use_napi)
			mango_virtio_net_virtqueue_disable_cb(txq->common.vq);

		mango_virtio_net_free_old_tx_skbs(txq, false);
	} while (use_napi && !xmit_more &&
		 unlikely(!mango_virtio_net_virtqueue_enable_cb_delayed(
			 txq->common.vq)));

	skb_tx_timestamp(skb);

	err = mango_virtio_net_xmit_skb(txq, skb, !use_napi);
	if (unlikely(err)) {
		dev->stats.tx_fifo_errors++;
		if (net_ratelimit())
			dev_warn(&dev->dev, "TX queue (%d) failed: %d\n", qnum,
				 err);
		dev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}

	if (!use_napi) {
		skb_orphan(skb);
		skb_dst_drop(skb);
		nf_reset_ct(skb);
	}

	__check_sq_full_and_disable(priv, txq, dev, qnum);

	if (priv->use_bql && use_napi)
		kick = __netdev_tx_sent_queue(net_txq, skb->len, xmit_more);
	else
		kick = !xmit_more || netif_xmit_stopped(net_txq);

	if (kick && mango_virtio_net_virtqueue_kick_prepare(txq->common.vq)) {
		u64_stats_update_begin(&txq->stats.syncp);
		priv->dev_ops->notify_hw(priv, true, txq->common.index);
		txq->stats.kicks++;
		u64_stats_update_end(&txq->stats.syncp);
	}

	if (use_napi && kick &&
	    unlikely(!mango_virtio_net_virtqueue_enable_cb_delayed(
		    txq->common.vq)))
		mango_virtio_net_napi_schedule(&txq->common.napi,
					       txq->common.vq);

	return NETDEV_TX_OK;
}

u16 mango_virtio_net_select_queue(struct net_device *dev, struct sk_buff *skb,
				  struct net_device *sb_dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	if (priv->dev_ops->select_queue)
		return priv->dev_ops->select_queue(priv, skb);

	return netdev_pick_tx(dev, skb, sb_dev);
}

int mango_virtio_net_set_mac_address(struct net_device *dev, void *addr)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct sockaddr *saddr = addr;
	u8 *dev_addr = saddr->sa_data;
	if (!is_valid_ether_addr(saddr->sa_data))
		return -EADDRNOTAVAIL;

	if (dev->reg_state == NETREG_REGISTERED)
		netdev_info(dev, "Set MAC address to %pM\n", dev_addr);

	mango_compat_dev_addr_set_bytes(dev, dev_addr, dev->addr_len);

	mango_virtio_net_notify_mac_address(priv, (unsigned long)dev_addr);
	memcpy(priv->macaddr, dev_addr, dev->addr_len);

	return 0;
}

int mango_virtio_net_change_mtu(struct net_device *dev, int new_mtu)
{
	dev->mtu = new_mtu;

	netdev_info(dev, "Set MTU Size to %d\n", new_mtu);
	return 0;
}

static const struct {
	u16 field;
	bool drv;
} mango_virtio_net_port_errors[] = {
	{ offsetof(struct rtnl_link_stats64, rx_errors), true },
	{ offsetof(struct rtnl_link_stats64, tx_errors), true },
	{ offsetof(struct rtnl_link_stats64, rx_length_errors), true },
	{ offsetof(struct rtnl_link_stats64, rx_crc_errors), false },
	{ offsetof(struct rtnl_link_stats64, tx_aborted_errors), false },
};

static void mango_virtio_net_port_stats64(struct mango_virtio_net_priv *priv,
					  struct rtnl_link_stats64 *stats)
{
	struct mango_mgmt_port *p = priv->mgmt_port;
	struct rtnl_link_stats64 mac = {};
	unsigned int i;

	p->ops->get_stats64(p, &mac);
	for (i = 0; i < ARRAY_SIZE(mango_virtio_net_port_errors); i++) {
		u16 f = mango_virtio_net_port_errors[i].field;
		u64 *out = (u64 *)((u8 *)stats + f);

		*out = *(u64 *)((u8 *)&mac + f) +
		       (mango_virtio_net_port_errors[i].drv ? *out : 0);
	}
}

void mango_virtio_net_get_stats64(struct net_device *dev,
				  struct rtnl_link_stats64 *stats)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	unsigned int start;
	int i;

	memset(stats, 0, sizeof(*stats));

	for (i = 0; i < priv->queue_pairs; i++) {
		u64 tpackets, tbytes, terrors, rpackets, rbytes, rdrops;
		struct mango_virtio_net_rx_virtqueue *rxq = &priv->rx_virtqs[i];
		struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[i];

		do {
			start = mango_compat_u64_stats_fetch_begin(
				&txq->stats.syncp);
			tpackets = txq->stats.packets;
			tbytes = txq->stats.bytes;
			terrors = txq->stats.tx_timeouts;
		} while (mango_compat_u64_stats_fetch_retry(&txq->stats.syncp,
							    start));

		do {
			start = mango_compat_u64_stats_fetch_begin(
				&rxq->stats.syncp);
			rpackets = rxq->stats.packets;
			rbytes = rxq->stats.bytes;
			rdrops = rxq->stats.drops;
		} while (mango_compat_u64_stats_fetch_retry(&rxq->stats.syncp,
							    start));

		stats->rx_packets += rpackets;
		stats->tx_packets += tpackets;
		stats->rx_bytes += rbytes;
		stats->tx_bytes += tbytes;
		stats->rx_dropped += rdrops;
		stats->tx_errors += terrors;
	}

	stats->tx_dropped = dev->stats.tx_dropped;
	stats->tx_fifo_errors = dev->stats.tx_fifo_errors;
	stats->rx_length_errors = dev->stats.rx_length_errors;
	stats->rx_frame_errors = dev->stats.rx_frame_errors;

	stats->tx_errors += stats->tx_aborted_errors +
			    stats->tx_carrier_errors + stats->tx_fifo_errors +
			    stats->tx_heartbeat_errors +
			    stats->tx_window_errors;
	stats->rx_errors += stats->rx_length_errors + stats->rx_over_errors +
			    stats->rx_crc_errors + stats->rx_frame_errors +
			    stats->rx_fifo_errors + stats->rx_missed_errors;

	if (priv->mgmt_port)
		mango_virtio_net_port_stats64(priv, stats);
}

#ifdef MANGO_COMPAT_HAS_NDO_GET_DEVLINK_PORT
struct devlink_port *mango_virtio_net_get_devlink_port(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	return &priv->port->devlink_port;
}
#endif

int mango_virtio_net_dev_state_fmt(struct mango_virtio_net_priv *priv,
				   char *buf, size_t size)
{
	unsigned int drv_xoff = 0, stack_xoff = 0, broken = 0;
	unsigned int i, nvq = 0, num_free_min = UINT_MAX;
	u64 tx_timeouts = 0;
	int len;

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[i];
		struct netdev_queue *net_txq =
			netdev_get_tx_queue(priv->netdev, i);

		drv_xoff += test_bit(__QUEUE_STATE_DRV_XOFF, &net_txq->state);
		stack_xoff +=
			test_bit(__QUEUE_STATE_STACK_XOFF, &net_txq->state);
		tx_timeouts += txq->stats.tx_timeouts;
		num_free_min = min(num_free_min,
				   (unsigned int)txq->common.vq->num_free);

		nvq += 2;
		broken +=
			to_mango_virtio_net_vvq(txq->common.vq)->broken ? 1 : 0;
		broken += to_mango_virtio_net_vvq(priv->rx_virtqs[i].common.vq)
					  ->broken
				  ? 1
				  : 0;
	}

	len = scnprintf(
		buf, size,
		"qp %u carrier %d drv_xoff %u/%u stack_xoff %u/%u broken %u/%u num_free_min %u tx_timeouts %llu",
		priv->queue_pairs, netif_carrier_ok(priv->netdev) ? 1 : 0,
		drv_xoff, priv->queue_pairs, stack_xoff, priv->queue_pairs,
		broken, nvq, num_free_min == UINT_MAX ? 0 : num_free_min,
		tx_timeouts);

	return len;
}

void mango_virtio_net_tx_timeout(struct net_device *dev, unsigned int index)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[index];
	struct netdev_queue *net_txq = netdev_get_tx_queue(dev, index);

	u64_stats_update_begin(&txq->stats.syncp);
	txq->stats.tx_timeouts++;
	u64_stats_update_end(&txq->stats.syncp);

	netdev_err(
		dev,
		"TX timeout on queue: %u, vq: 0x%x, name: %s, %u usecs ago\n",
		index, txq->common.vq->index,
		txq->common.vq->name ? txq->common.vq->name : "(unknown)",
		jiffies_to_usecs(jiffies - READ_ONCE(net_txq->trans_start)));

	mango_virtio_net_report_fatal(
		priv, "TX watchdog timeout: datapath not making progress");
}

const struct net_device_ops mango_virtio_net_netdev_ops = {
	.ndo_open = mango_virtio_net_open_netdev,
	.ndo_stop = mango_virtio_net_stop_netdev,
	.ndo_get_stats64 = mango_virtio_net_get_stats64,
	.ndo_tx_timeout = mango_virtio_net_tx_timeout,
	.ndo_start_xmit = mango_virtio_net_start_xmit_frame,
	.ndo_select_queue = mango_virtio_net_select_queue,
	.ndo_set_mac_address = mango_virtio_net_set_mac_address,
	.ndo_change_mtu = mango_virtio_net_change_mtu,
#ifdef MANGO_COMPAT_HAS_NDO_GET_DEVLINK_PORT
	.ndo_get_devlink_port = mango_virtio_net_get_devlink_port,
#endif
};
