// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/net/virtio_net.c
 * Copyright 2007 Rusty Russell <rusty@rustcorp.com.au> IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/types.h>
#include <linux/errno.h>
#include <linux/printk.h>
#include <linux/rtnetlink.h>
#include <linux/skbuff.h>
#include <linux/virtio.h>
#include <linux/virtio_ring.h>
#include <linux/netdevice.h>
#include <linux/cpu.h>
#include <linux/ethtool.h>
#include <linux/if_vlan.h>
#include <linux/ip.h>
#include <net/route.h>

#include <mango_compat/interrupt.h>
#include <mango_compat/netdev.h>

#include "mango_virtio_net.h"
#include "mango_virtio_net_virtqueue.h"
#include "mango_virtio_net_devlink.h"
#include "mango_virtio_net_netdev_ops.h"
#include "export.h"
#include "port_api.h"

#define GOOD_PACKET_LEN (ETH_HLEN + VLAN_HLEN + ETH_DATA_LEN)
#define GOOD_COPY_LEN 128
#define MRG_CTX_HEADER_SHIFT 22
#define VIRTNET_RX_PAD (NET_IP_ALIGN + NET_SKB_PAD)

static int napi_weight = NAPI_POLL_WEIGHT;

static int napi_weight_set(const char *val, const struct kernel_param *kp)
{
	int n, ret;

	ret = kstrtoint(val, 0, &n);
	if (ret)
		return ret;
	if (n < 0)
		return -EINVAL;

	*(int *)kp->arg = n;
	return 0;
}

static const struct kernel_param_ops napi_weight_ops = {
	.set = napi_weight_set,
	.get = param_get_int,
};

module_param_cb(napi_weight, &napi_weight_ops, &napi_weight, 0444);
MODULE_PARM_DESC(napi_weight, "TX NAPI weight, not negative (0 = no TX NAPI)");

static bool napi_tx = true;
module_param(napi_tx, bool, 0644);

#define RX_FILL_MIN 64

static uint rx_fill_default = 1024;
module_param(rx_fill_default, uint, 0444);
MODULE_PARM_DESC(
	rx_fill_default,
	"Initial per-device posted-RX-buffer cap at probe (0 = fill whole ring); runtime-settable via sysfs");

extern const struct net_device_ops mango_virtio_net_netdev_ops;

struct virtio_net_hdr_mrg_rxbuf *
mango_virtio_net_skb_vnet_hdr(struct sk_buff *skb)
{
	return (struct virtio_net_hdr_mrg_rxbuf *)skb->cb;
}

static void
mango_virtio_net_give_pages(struct mango_virtio_net_rx_virtqueue *rxq,
			    struct page *page)
{
	struct page *end;

	for (end = page; end->private; end = (struct page *)end->private)
		;
	end->private = (unsigned long)rxq->pages;
	rxq->pages = page;
}

static struct page *
mango_virtio_net_get_a_page(struct mango_virtio_net_rx_virtqueue *rxq,
			    gfp_t gfp_mask)
{
	struct page *page = rxq->pages;

	if (page) {
		rxq->pages = (struct page *)page->private;
		page->private = 0;
	} else {
		page = alloc_page(gfp_mask);
	}

	return page;
}

static void *mango_virtio_net_mergeable_len_to_ctx(unsigned int truesize,
						   unsigned int headroom)
{
	return (void *)(unsigned long)((headroom << MRG_CTX_HEADER_SHIFT) |
				       truesize);
}

static unsigned int mango_virtio_net_mergeable_ctx_to_headroom(void *mrg_ctx)
{
	return (unsigned long)mrg_ctx >> MRG_CTX_HEADER_SHIFT;
}

static unsigned int mango_virtio_net_mergeable_ctx_to_truesize(void *mrg_ctx)
{
	return (unsigned long)mrg_ctx & ((1 << MRG_CTX_HEADER_SHIFT) - 1);
}

static unsigned int mango_virtio_net_get_mergeable_buf_len(
	struct mango_virtio_net_rx_virtqueue *rxq,
	struct ewma_pkt_len *avg_pkt_len, unsigned int room)
{
	const size_t hdr_len = sizeof(struct virtio_net_hdr_mrg_rxbuf);
	unsigned int len;

	if (room)
		return PAGE_SIZE - room;

	len = hdr_len + clamp_t(unsigned int, ewma_pkt_len_read(avg_pkt_len),
				rxq->min_buf_len, PAGE_SIZE - hdr_len);

	return ALIGN(len, L1_CACHE_BYTES);
}

static void mango_virtio_net_clear_affinity(struct mango_virtio_net_priv *priv)
{
	int i, irq, max_vectors;

	if (!priv->affinity_hint_set) {
		pr_debug("Affinity not set, skipping clear operation.\n");
		return;
	}

	max_vectors = priv->irq_num_vecs;
	for (i = 0; i < priv->queue_num; i++) {
		int vector_index = i % max_vectors;

		irq = priv->irq_vector_map[vector_index];
		if (irq < 0) {
			pr_err("Invalid IRQ vector index %d, skipping affinity clear.\n",
			       vector_index);
			continue;
		}

		pr_debug("Clearing affinity for IRQ %d (vector index %d)\n",
			 irq, vector_index);
		mango_compat_irq_update_affinity_hint(irq, NULL);
	}

	priv->affinity_hint_set = false;
	pr_debug("IRQ affinity cleared successfully.\n");
}

void mango_virtio_net_free_vqs(struct mango_virtio_net_priv *priv)
{
	int i;

	mango_virtio_net_clear_affinity(priv);

	for (i = 0; i < priv->queue_pairs; i++) {
		__netif_napi_del(&priv->rx_virtqs[i].common.napi);
		__netif_napi_del(&priv->tx_virtqs[i].common.napi);
		if (priv->tx_virtqs[i].common.vq) {
			pr_debug("Freeing TX queue %d virtqueue\n", i);
			mango_virtio_net_vring_del_virtqueue(
				priv->tx_virtqs[i].common.vq);
			priv->tx_virtqs[i].common.vq = NULL;
		}

		if (priv->rx_virtqs[i].common.vq) {
			pr_debug("Freeing RX queue %d virtqueue\n", i);
			mango_virtio_net_vring_del_virtqueue(
				priv->rx_virtqs[i].common.vq);
			priv->rx_virtqs[i].common.vq = NULL;
		}

		mango_page_alloc_destroy(priv->rx_virtqs[i].pa);
		priv->rx_virtqs[i].pa = NULL;
	}

	kfree(priv->tx_virtqs);
	kfree(priv->rx_virtqs);
	kfree(priv->vring_info);

	priv->tx_virtqs = NULL;
	priv->rx_virtqs = NULL;
	priv->vring_info = NULL;

	pr_debug("Virtqueues successfully disabled\n");
}

static void __free_old_tx_skbs(struct mango_virtio_net_tx_virtqueue *txq,
			       struct netdev_queue *net_txq, bool in_napi,
			       struct mango_virtio_net_tx_free_stats *stats)
{
	unsigned int len;
	void *ptr;

	while ((ptr = mango_virtio_net_virtqueue_get_buf(txq->common.vq,
							 &len)) != NULL) {
		struct sk_buff *skb = ptr_to_skb(ptr);

		if (is_orphan_skb(ptr)) {
			stats->packets++;
			stats->bytes += skb->len;
		} else {
			stats->napi_packets++;
			stats->napi_bytes += skb->len;
		}

		napi_consume_skb(skb, in_napi);
	}
}

void mango_virtio_net_free_old_tx_skbs(
	struct mango_virtio_net_tx_virtqueue *txq, bool in_napi)
{
	struct mango_virtio_net_tx_free_stats stats = { 0 };
	struct mango_virtio_net_priv *priv = txq->common.vq->priv;
	unsigned int index = priv->dev_ops->vq2rxq(txq->common.vq);
	struct netdev_queue *net_txq = netdev_get_tx_queue(priv->netdev, index);

	__free_old_tx_skbs(txq, net_txq, in_napi, &stats);

	if (!stats.packets && !stats.napi_packets)
		return;

	if (priv->use_bql) {
		netdev_tx_completed_queue(net_txq, stats.napi_packets,
					  stats.napi_bytes);
	}

	u64_stats_update_begin(&txq->stats.syncp);
	txq->stats.bytes += stats.bytes + stats.napi_bytes;
	txq->stats.packets += stats.packets + stats.napi_packets;
	u64_stats_update_end(&txq->stats.syncp);
}

void mango_virtio_net_enable_delayed_refill(struct mango_virtio_net_priv *priv)
{
	spin_lock_bh(&priv->refill_lock);
	priv->refill_enabled = true;
	spin_unlock_bh(&priv->refill_lock);

	pr_debug("Delayed refill enabled.\n");
}

void mango_virtio_net_disable_delayed_refill(struct mango_virtio_net_priv *priv)
{
	spin_lock_bh(&priv->refill_lock);
	priv->refill_enabled = false;
	spin_unlock_bh(&priv->refill_lock);

	pr_debug("Delayed refill disabled.\n");
}

void mango_virtio_net_napi_tx_disable(struct napi_struct *napi)
{
	if (napi->weight)
		napi_disable(napi);
}

void mango_virtio_net_napi_schedule(struct napi_struct *napi,
				    struct mango_virtio_net_virtqueue *vq)
{
	if (napi_schedule_prep(napi)) {
		mango_virtio_net_virtqueue_disable_cb(vq);
		__napi_schedule(napi);
	}
}

void mango_virtio_net_napi_enable(struct mango_virtio_net_virtqueue *vq,
				  struct napi_struct *napi)
{
	napi_enable(napi);

	local_bh_disable();
	mango_virtio_net_napi_schedule(napi, vq);
	local_bh_enable();
}

void mango_virtio_net_napi_tx_enable(struct mango_virtio_net_priv *priv,
				     struct mango_virtio_net_virtqueue *vq,
				     struct napi_struct *napi)
{
	if (!napi->weight)
		return;

	if (!priv->affinity_hint_set) {
		napi->weight = 0;
		return;
	}

	return mango_virtio_net_napi_enable(vq, napi);
}

static struct sk_buff *
mango_virtio_net_page_to_skb(struct mango_virtio_net_priv *priv,
			     struct mango_virtio_net_rx_virtqueue *rxq,
			     struct page *page, unsigned int offset,
			     unsigned int len, unsigned int truesize,
			     unsigned int metasize, unsigned int headroom)
{
	struct sk_buff *skb;
	struct virtio_net_hdr_mrg_rxbuf *hdr;
	unsigned int copy, hdr_len, hdr_padded_len;
	struct page *page_to_free = NULL;
	int tailroom, shinfo_size;
	char *p, *hdr_p, *buf;

	p = page_address(page) + offset;
	hdr_p = p;

	hdr_len = priv->rx_hdr_len;

	if (priv->mergeable_rx_bufs)
		hdr_padded_len = hdr_len;
	else
		hdr_padded_len =
			sizeof(struct mango_virtio_net_padded_vnet_hdr);

	truesize = headroom ? PAGE_SIZE : truesize;
	tailroom = truesize - len - headroom - (hdr_padded_len - hdr_len);
	buf = p - headroom;

	len -= hdr_len;
	offset += hdr_padded_len;
	p += hdr_padded_len;

	shinfo_size = SKB_DATA_ALIGN(sizeof(struct skb_shared_info));

	if (!NET_IP_ALIGN && len > GOOD_COPY_LEN && tailroom >= shinfo_size) {
		skb = build_skb(buf, truesize);
		if (unlikely(!skb))
			return NULL;

		skb_reserve(skb, p - buf);
		skb_put(skb, len);

		if (priv->big_packets) {
			page = (struct page *)page->private;
			if (page)
				mango_virtio_net_give_pages(rxq, page);
		}

		goto ok;
	}

	skb = napi_alloc_skb(&rxq->common.napi, GOOD_COPY_LEN);
	if (unlikely(!skb))
		return NULL;

	if (len <= skb_tailroom(skb))
		copy = len;
	else
		copy = ETH_HLEN + metasize;

	skb_put_data(skb, p, copy);

	len -= copy;
	offset += copy;

	if (priv->mergeable_rx_bufs) {
		if (len)
			skb_add_rx_frag(skb, 0, page, offset, len, truesize);
		else
			page_to_free = page;

		goto ok;
	}

	if (unlikely(len > MAX_SKB_FRAGS * PAGE_SIZE)) {
		net_dbg_ratelimited("%s: Too much data received\n",
				    skb->dev->name);
		dev_kfree_skb(skb);
		return NULL;
	}

	BUG_ON(offset >= PAGE_SIZE);

	while (len) {
		unsigned int frag_size = min((unsigned)PAGE_SIZE - offset, len);
		skb_add_rx_frag(skb, skb_shinfo(skb)->nr_frags, page, offset,
				frag_size, truesize);
		len -= frag_size;
		page = (struct page *)page->private;
		offset = 0;
	}

	if (page)
		mango_virtio_net_give_pages(rxq, page);

ok:
	hdr = mango_virtio_net_skb_vnet_hdr(skb);
	memcpy(hdr, hdr_p, hdr_len);

	if (page_to_free)
		mango_page_alloc_put_page(rxq->pa, page_to_free, false);

	if (metasize) {
		__skb_pull(skb, metasize);
		skb_metadata_set(skb, metasize);
	}

	return skb;
}

static struct sk_buff *mango_virtio_net_receive_small(
	struct net_device *dev, struct mango_virtio_net_priv *priv,
	struct mango_virtio_net_rx_virtqueue *rxq, void *buf, void *ctx,
	unsigned int len, struct mango_virtio_net_rx_stats *stats)
{
	struct sk_buff *skb;
	unsigned int headroom;
	unsigned int buflen;
	struct page *page = virt_to_head_page(buf);

	len -= priv->rx_hdr_len;
	stats->bytes += len;

	if (unlikely(len > GOOD_PACKET_LEN)) {
		pr_debug("%s: RX error: length %u exceeds max size %d\n",
			 dev->name, len, GOOD_PACKET_LEN);
		dev->stats.rx_length_errors++;
		goto err;
	}

	headroom = priv->rx_hdr_len + VIRTNET_RX_PAD;
	buflen = SKB_DATA_ALIGN(GOOD_PACKET_LEN + headroom) +
		 SKB_DATA_ALIGN(sizeof(struct skb_shared_info));

	skb = build_skb(buf, buflen);
	if (!skb)
		goto err;

	skb_reserve(skb, headroom);
	skb_put(skb, len);

	buf += VIRTNET_RX_PAD;
	memcpy(mango_virtio_net_skb_vnet_hdr(skb), buf, priv->hdr_len);

	mango_page_alloc_skb_mark_for_recycle(skb);
	return skb;

err:
	stats->drops++;
	mango_page_alloc_put_page(rxq->pa, page, true);
	return NULL;
}

static struct sk_buff *mango_virtio_net_receive_big(
	struct net_device *dev, struct mango_virtio_net_priv *priv,
	struct mango_virtio_net_rx_virtqueue *rxq, void *buf, unsigned int len,
	struct mango_virtio_net_rx_stats *stats)
{
	struct page *page = buf;
	struct sk_buff *skb;

	if (unlikely(len > (MAX_SKB_FRAGS + 1) * PAGE_SIZE)) {
		pr_debug("%s: RX error: oversize big-pkt len=%u\n", dev->name,
			 len);
		dev->stats.rx_length_errors++;
		goto err;
	}

	skb = mango_virtio_net_page_to_skb(priv, rxq, page, 0, len, PAGE_SIZE,
					   0, 0);

	stats->bytes += len - priv->hdr_len;

	if (unlikely(!skb))
		goto err;

	return skb;

err:
	stats->drops++;
	mango_virtio_net_give_pages(rxq, page);
	return NULL;
}

static struct sk_buff *mango_virtio_net_receive_mergeable(
	struct net_device *dev, struct mango_virtio_net_priv *priv,
	struct mango_virtio_net_rx_virtqueue *rxq, void *buf, void *ctx,
	unsigned int len, struct mango_virtio_net_rx_stats *stats)
{
	struct virtio_net_hdr_mrg_rxbuf *hdr = buf;
	u16 num_buf = hdr->num_buffers;
	struct page *page = virt_to_head_page(buf);
	int offset = buf - page_address(page);
	struct sk_buff *head_skb, *curr_skb;
	unsigned int truesize = mango_virtio_net_mergeable_ctx_to_truesize(ctx);
	unsigned int headroom = mango_virtio_net_mergeable_ctx_to_headroom(ctx);
	int metasize = 0;

	head_skb = NULL;
	stats->bytes += len - priv->hdr_len;

	if (unlikely(len > truesize)) {
		pr_debug("%s: RX error: length %u exceeds truesize %lu\n",
			 dev->name, len, (unsigned long)ctx);
		dev->stats.rx_length_errors++;
		goto err_skb;
	}

	head_skb = mango_virtio_net_page_to_skb(priv, rxq, page, offset, len,
						truesize, metasize, headroom);
	curr_skb = head_skb;

	if (unlikely(!curr_skb))
		goto err_skb;

	mango_page_alloc_skb_mark_for_recycle(head_skb);

	while (--num_buf) {
		int num_skb_frags;

		buf = mango_virtio_net_virtqueue_get_buf_ctx(rxq->common.vq,
							     &len, &ctx);
		if (unlikely(!buf)) {
			pr_debug("%s: RX error: %d buffers out of %d missing\n",
				 dev->name, num_buf, hdr->num_buffers);
			dev->stats.rx_length_errors++;
			goto err_buf;
		}

		stats->bytes += len;
		page = virt_to_head_page(buf);
		truesize = mango_virtio_net_mergeable_ctx_to_truesize(ctx);

		if (unlikely(len > truesize)) {
			pr_debug(
				"%s: RX error: length %u exceeds truesize %lu\n",
				dev->name, len, (unsigned long)ctx);
			dev->stats.rx_length_errors++;
			goto err_skb;
		}

		num_skb_frags = skb_shinfo(curr_skb)->nr_frags;

		if (unlikely(num_skb_frags == MAX_SKB_FRAGS)) {
			struct sk_buff *nskb = alloc_skb(0, GFP_ATOMIC);
			if (unlikely(!nskb))
				goto err_skb;

			mango_page_alloc_skb_mark_for_recycle(nskb);

			if (curr_skb == head_skb)
				skb_shinfo(curr_skb)->frag_list = nskb;
			else
				curr_skb->next = nskb;

			curr_skb = nskb;
			head_skb->truesize += nskb->truesize;
			num_skb_frags = 0;
		}

		if (curr_skb != head_skb) {
			head_skb->data_len += len;
			head_skb->len += len;
			head_skb->truesize += truesize;
		}

		offset = buf - page_address(page);

		if (skb_can_coalesce(curr_skb, num_skb_frags, page, offset)) {
			mango_page_alloc_put_page(rxq->pa, page, true);
			skb_coalesce_rx_frag(curr_skb, num_skb_frags - 1, len,
					     truesize);
		} else {
			skb_add_rx_frag(curr_skb, num_skb_frags, page, offset,
					len, truesize);
		}
	}

	ewma_pkt_len_add(&rxq->mrg_avg_pkt_len, head_skb->len);
	return head_skb;

err_skb:
	mango_page_alloc_put_page(rxq->pa, page, true);
	while (num_buf-- > 1) {
		buf = mango_virtio_net_virtqueue_get_buf(rxq->common.vq, &len);
		if (unlikely(!buf)) {
			if (net_ratelimit())
				netdev_warn(dev,
					    "RX error: %d buffers missing\n",
					    num_buf);
			break;
		}
		stats->bytes += len;
		page = virt_to_head_page(buf);
		mango_page_alloc_put_page(rxq->pa, page, true);
	}

err_buf:
	stats->drops++;
	dev_kfree_skb(head_skb);
	return NULL;
}

static void
mango_virtio_net_rx_check_padded_frame(struct sk_buff *skb,
				       struct mango_virtio_net_rx_stats *stats)
{
	const struct iphdr *iph;
	struct iphdr _iph;
	unsigned int tot_len;

	if (skb->ip_summed != CHECKSUM_UNNECESSARY ||
	    skb->protocol != htons(ETH_P_IP))
		return;

	iph = skb_header_pointer(skb, 0, sizeof(_iph), &_iph);
	if (!iph)
		return;

	tot_len = ntohs(iph->tot_len);
	if (tot_len < sizeof(_iph) || skb->len <= tot_len)
		return;

	skb->ip_summed = CHECKSUM_NONE;
	stats->csum_sw_verify++;
}

static void
mango_virtio_net_process_rx_buf(struct mango_virtio_net_priv *priv,
				struct mango_virtio_net_rx_virtqueue *rxq,
				void *buf, unsigned int len, void *ctx,
				struct mango_virtio_net_rx_stats *stats)
{
	struct net_device *dev = priv->netdev;
	struct sk_buff *skb;
	struct virtio_net_hdr_mrg_rxbuf *hdr;

	if (unlikely(len < priv->hdr_len + ETH_HLEN)) {
		pr_debug("%s: Short packet received (length: %u)\n", dev->name,
			 len);
		dev->stats.rx_length_errors++;

		if (priv->big_packets)
			mango_virtio_net_give_pages(rxq, buf);
		else
			mango_page_alloc_put_page(rxq->pa,
						  virt_to_head_page(buf), true);

		return;
	}

	if (priv->mergeable_rx_bufs)
		skb = mango_virtio_net_receive_mergeable(dev, priv, rxq, buf,
							 ctx, len, stats);
	else if (priv->big_packets)
		skb = mango_virtio_net_receive_big(dev, priv, rxq, buf, len,
						   stats);
	else
		skb = mango_virtio_net_receive_small(dev, priv, rxq, buf, ctx,
						     len, stats);

	if (unlikely(!skb))
		return;

	hdr = mango_virtio_net_skb_vnet_hdr(skb);
	if (hdr->hdr.flags & VIRTIO_NET_HDR_F_DATA_VALID)
		skb->ip_summed = CHECKSUM_UNNECESSARY;

	if (virtio_net_hdr_to_skb(skb, &hdr->hdr, true)) {
		net_warn_ratelimited("%s: Bad GSO - Type: %u, Size: %u\n",
				     dev->name, hdr->hdr.gso_type,
				     hdr->hdr.gso_size);
		goto frame_err;
	}

	skb_record_rx_queue(skb, priv->dev_ops->vq2rxq(rxq->common.vq));

	skb->protocol = eth_type_trans(skb, dev);
	pr_debug("Received skb - Protocol: 0x%04x, Length: %u, Type: %u\n",
		 ntohs(skb->protocol), skb->len, skb->pkt_type);

	mango_virtio_net_rx_check_padded_frame(skb, stats);

	napi_gro_receive(&rxq->common.napi, skb);
	return;

frame_err:
	dev->stats.rx_frame_errors++;
	dev_kfree_skb(skb);
}

static int
mango_virtio_net_add_recvbuf_small(struct mango_virtio_net_priv *priv,
				   struct mango_virtio_net_rx_virtqueue *rxq,
				   gfp_t gfp)
{
	unsigned int pool_offset;
	struct page *page;
	char *buf;
	unsigned int headroom = 0;
	void *ctx = (void *)(unsigned long)headroom;
	int len =
		priv->rx_hdr_len + VIRTNET_RX_PAD + GOOD_PACKET_LEN + headroom;
	int err;

	len = SKB_DATA_ALIGN(len) +
	      SKB_DATA_ALIGN(sizeof(struct skb_shared_info));

	page = mango_page_alloc_frag(rxq->pa, &pool_offset, len, gfp);
	if (unlikely(!page))
		return -ENOMEM;

	buf = page_address(page) + pool_offset;

	sg_init_one(rxq->common.sg, buf + VIRTNET_RX_PAD + headroom,
		    priv->rx_hdr_len + GOOD_PACKET_LEN);

	err = mango_virtio_net_virtqueue_add_inbuf_ctx(
		rxq->common.vq, rxq->common.sg, 1, buf, ctx, gfp);

	if (err < 0)
		mango_page_alloc_put_page(rxq->pa, virt_to_head_page(buf),
					  false);

	return err;
}

static int
mango_virtio_net_add_recvbuf_big(struct mango_virtio_net_priv *priv,
				 struct mango_virtio_net_rx_virtqueue *rxq,
				 gfp_t gfp)
{
	struct page *first, *list = NULL;
	char *p;
	int i, err, offset;

	sg_init_table(rxq->common.sg, MAX_SKB_FRAGS + 2);

	for (i = MAX_SKB_FRAGS + 1; i > 1; --i) {
		first = mango_virtio_net_get_a_page(rxq, gfp);
		if (!first) {
			if (list)
				mango_virtio_net_give_pages(rxq, list);
			return -ENOMEM;
		}

		sg_set_buf(&rxq->common.sg[i], page_address(first), PAGE_SIZE);

		first->private = (unsigned long)list;
		list = first;
	}

	first = mango_virtio_net_get_a_page(rxq, gfp);
	if (!first) {
		mango_virtio_net_give_pages(rxq, list);
		return -ENOMEM;
	}

	p = page_address(first);

	sg_set_buf(&rxq->common.sg[0], p, priv->hdr_len);
	offset = sizeof(struct mango_virtio_net_padded_vnet_hdr);
	sg_set_buf(&rxq->common.sg[1], p + offset, PAGE_SIZE - offset);

	first->private = (unsigned long)list;

	err = mango_virtio_net_virtqueue_add_inbuf(
		rxq->common.vq, rxq->common.sg, MAX_SKB_FRAGS + 2, first, gfp);

	if (err < 0)
		mango_virtio_net_give_pages(rxq, first);

	return err;
}

static int mango_virtio_net_add_recvbuf_mergeable(
	struct mango_virtio_net_priv *priv,
	struct mango_virtio_net_rx_virtqueue *rxq, gfp_t gfp)
{
	unsigned int headroom = 0;
	unsigned int tailroom = SKB_DATA_ALIGN(sizeof(struct skb_shared_info));
	unsigned int room = SKB_DATA_ALIGN(headroom + tailroom);
	unsigned int pool_offset;
	struct page *page;
	char *buf;
	void *ctx;
	int err;
	unsigned int len;

	len = mango_virtio_net_get_mergeable_buf_len(rxq, &rxq->mrg_avg_pkt_len,
						     room);

	page = mango_page_alloc_frag(rxq->pa, &pool_offset, len + room, gfp);
	if (unlikely(!page))
		return -ENOMEM;

	buf = page_address(page) + pool_offset;
	buf += headroom;

	sg_init_one(rxq->common.sg, buf, len);
	ctx = mango_virtio_net_mergeable_len_to_ctx(len + room, headroom);

	err = mango_virtio_net_virtqueue_add_inbuf_ctx(
		rxq->common.vq, rxq->common.sg, 1, buf, ctx, gfp);

	if (err < 0)
		mango_page_alloc_put_page(rxq->pa, virt_to_head_page(buf),
					  false);

	return err;
}

static void
mango_virtio_net_rx_fill_observe(struct mango_virtio_net_rx_virtqueue *rxq,
				 u32 reaped, u32 budget, u32 target)
{
	if (reaped >= budget && target > 0 && reaped >= target)
		rxq->fill.starve_events++;
}

static ssize_t rx_fill_target_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	struct mango_virtio_net_priv *priv = netdev_priv(to_net_dev(dev));

	return scnprintf(buf, PAGE_SIZE, "%u\n",
			 READ_ONCE(priv->rx_fill_target));
}

static ssize_t rx_fill_target_store(struct device *dev,
				    struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct mango_virtio_net_priv *priv = netdev_priv(to_net_dev(dev));
	u32 val;

	if (kstrtou32(buf, 0, &val))
		return -EINVAL;

	if (val == 0 || val > priv->queue_size)
		val = priv->queue_size;
	else if (val < RX_FILL_MIN)
		val = RX_FILL_MIN;

	WRITE_ONCE(priv->rx_fill_target, val);
	return (ssize_t)count;
}

static DEVICE_ATTR_RW(rx_fill_target);

static struct attribute *mango_virtio_net_sysfs_attrs[] = {
	&dev_attr_rx_fill_target.attr,
	NULL,
};

static const struct attribute_group mango_virtio_net_sysfs_group = {
	.attrs = mango_virtio_net_sysfs_attrs,
};

bool mango_virtio_net_try_fill_recv(struct mango_virtio_net_priv *priv,
				    struct mango_virtio_net_rx_virtqueue *rxq,
				    gfp_t gfp)
{
	int err;
	bool oom;
	unsigned int ring_size =
		mango_virtio_net_virtqueue_get_vring_size(rxq->common.vq);
	u32 target = READ_ONCE(priv->rx_fill_target);

	if (target == 0 || target > ring_size)
		target = ring_size;

	do {
		if (priv->mergeable_rx_bufs) {
			err = mango_virtio_net_add_recvbuf_mergeable(priv, rxq,
								     gfp);
		} else if (priv->big_packets) {
			err = mango_virtio_net_add_recvbuf_big(priv, rxq, gfp);
		} else {
			err = mango_virtio_net_add_recvbuf_small(priv, rxq,
								 gfp);
		}

		oom = (err == -ENOMEM);
		if (err)
			break;

	} while (rxq->common.vq->num_free &&
		 (ring_size - rxq->common.vq->num_free) < target);

	if (mango_virtio_net_virtqueue_kick_prepare(rxq->common.vq)) {
		unsigned long flags;
		flags = u64_stats_update_begin_irqsave(&rxq->stats.syncp);

		priv->dev_ops->notify_hw(priv, false, rxq->common.index);
		rxq->stats.kicks++;
		u64_stats_update_end_irqrestore(&rxq->stats.syncp, flags);
	}

	return !oom;
}

static void mango_virtio_net_refill_work(struct work_struct *work)
{
	struct mango_virtio_net_priv *priv =
		container_of(work, struct mango_virtio_net_priv, refill.work);

	bool still_empty;
	int i;

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_rx_virtqueue *rxq = &priv->rx_virtqs[i];

		napi_disable(&rxq->common.napi);

		still_empty =
			!mango_virtio_net_try_fill_recv(priv, rxq, GFP_KERNEL);

		mango_virtio_net_napi_enable(rxq->common.vq, &rxq->common.napi);

		if (still_empty)
			schedule_delayed_work(&priv->refill, HZ / 2);
	}
}

static bool mango_virtio_net_carrier_allowed(struct mango_virtio_net_priv *priv)
{
	return !priv->core || !mango_core_failed(priv->core);
}

static void mango_virtio_net_carrier_on(struct mango_virtio_net_priv *priv)
{
	if (!mango_virtio_net_carrier_allowed(priv))
		return;
	netif_carrier_on(priv->netdev);
	if (!mango_virtio_net_carrier_allowed(priv))
		netif_carrier_off(priv->netdev);
}

static void mango_virtio_net_link_work(struct work_struct *work)
{
	struct mango_virtio_net_priv *priv = container_of(
		work, struct mango_virtio_net_priv, link_work.work);
	struct mango_mgmt_port *p = priv->mgmt_port;
	struct net_device *netdev = priv->netdev;
	enum mango_virtio_net_link_report report;
	u32 mbps = 0;
	int rv = 0;
	bool up;

	if (!netif_running(netdev))
		return;

	if (mango_virtio_net_carrier_allowed(priv))
		rv = p->ops->get_carrier(p, &mbps);
	up = rv != 0;

	if (up != netif_carrier_ok(netdev)) {
		if (up)
			mango_virtio_net_carrier_on(priv);
		else
			netif_carrier_off(netdev);
	}

	report = !netif_carrier_ok(netdev) ? MANGO_VIRTIO_NET_LINK_DOWN
		 : rv < 0		   ? MANGO_VIRTIO_NET_LINK_UNKNOWN
					   : MANGO_VIRTIO_NET_LINK_UP;
	if (report != priv->link_reported) {
		priv->link_reported = report;
		if (report == MANGO_VIRTIO_NET_LINK_DOWN)
			netdev_info(netdev, "Link down\n");
		else if (report == MANGO_VIRTIO_NET_LINK_UNKNOWN)
			netdev_info(
				netdev,
				"No link reading (%pe), carrier follows the administrative state\n",
				ERR_PTR(rv));
		else if (mbps)
			netdev_info(netdev, "Link up, %u Mbps\n", mbps);
		else
			netdev_info(netdev, "Link up\n");
	}

	schedule_delayed_work(&priv->link_work, HZ);
}

void mango_virtio_net_link_start(struct mango_virtio_net_priv *priv)
{
	if (!mango_virtio_net_has_port(priv)) {
		mango_virtio_net_carrier_on(priv);
		return;
	}

	priv->link_reported = MANGO_VIRTIO_NET_LINK_NONE;
	schedule_delayed_work(&priv->link_work, 0);
}

void mango_virtio_net_link_stop(struct mango_virtio_net_priv *priv)
{
	if (!mango_virtio_net_has_port(priv))
		return;

	cancel_delayed_work_sync(&priv->link_work);
}

static void mango_virtio_net_ring_check_work(struct work_struct *work)
{
	struct mango_virtio_net_priv *priv = container_of(
		work, struct mango_virtio_net_priv, ring_check.work);
	int i, hole;

	if (!netif_running(priv->netdev))
		return;

	for (i = 0;
	     i < priv->queue_pairs && i < MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS;
	     i++) {
		hole = mango_virtio_net_virtqueue_ring_hole(
			priv->rx_virtqs[i].common.vq);
		if (hole >= 0 && hole == priv->ring_hole[i]) {
			netdev_err(
				priv->netdev,
				"RX queue %d: ring hole at %u, device is past it\n",
				i,
				hole & ~(1 << VRING_PACKED_EVENT_F_WRAP_CTR));
			mango_virtio_net_report_fatal(priv, "RX ring hole");
			return;
		}
		priv->ring_hole[i] = hole;
	}

	schedule_delayed_work(&priv->ring_check, HZ);
}

void mango_virtio_net_ring_check_start(struct mango_virtio_net_priv *priv)
{
	int i;

	for (i = 0; i < MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS; i++)
		priv->ring_hole[i] = -1;

	schedule_delayed_work(&priv->ring_check, HZ);
}

void mango_virtio_net_ring_check_stop(struct mango_virtio_net_priv *priv)
{
	cancel_delayed_work_sync(&priv->ring_check);
}

static int mango_virtio_net_receive(struct mango_virtio_net_rx_virtqueue *rxq,
				    int budget)
{
	struct mango_virtio_net_priv *priv = rxq->common.vq->priv;
	struct mango_virtio_net_rx_stats stats = {};
	unsigned int len;
	void *buf;
	int i;
	int received;
	unsigned int ring_size, target, posted;
	if (!priv->big_packets || priv->mergeable_rx_bufs) {
		void *ctx;

		while (stats.packets < budget &&
		       (buf = mango_virtio_net_virtqueue_get_buf_ctx(
				rxq->common.vq, &len, &ctx))) {
			mango_virtio_net_process_rx_buf(priv, rxq, buf, len,
							ctx, &stats);
			stats.packets++;
		}
	} else {
		while (stats.packets < budget &&
		       (buf = mango_virtio_net_virtqueue_get_buf(
				rxq->common.vq, &len)) != NULL) {
			mango_virtio_net_process_rx_buf(priv, rxq, buf, len,
							NULL, &stats);
			stats.packets++;
		}
	}

	received = stats.packets;

	ring_size = mango_virtio_net_virtqueue_get_vring_size(rxq->common.vq);
	target = READ_ONCE(priv->rx_fill_target);
	if (target == 0 || target > ring_size)
		target = ring_size;

	if (budget > 0)
		mango_virtio_net_rx_fill_observe(rxq, stats.packets,
						 (u32)budget, target);

	posted = ring_size - rxq->common.vq->num_free;
	if (posted == 0 ||
	    posted + (min_t(unsigned int, (unsigned int)budget, target) / 2) <=
		    target) {
		if (!mango_virtio_net_try_fill_recv(priv, rxq, GFP_ATOMIC))
			received = budget;
	}

	u64_stats_update_begin(&rxq->stats.syncp);
	for (i = 0; i < MANGO_VIRTIO_NET_RX_STATS_LEN; i++) {
		size_t offset = mango_virtio_net_rx_stats_desc[i].offset;
		u64 *item;

		item = (u64 *)((u8 *)&rxq->stats + offset);
		*item += *(u64 *)((u8 *)&stats + offset);
	}
	u64_stats_update_end(&rxq->stats.syncp);

	return received;
}

static void
mango_virtio_net_napi_complete(struct napi_struct *napi,
			       struct mango_virtio_net_virtqueue *vq,
			       int processed)
{
	int opaque;

	opaque = mango_virtio_net_virtqueue_enable_cb_prepare(vq);
	if (napi_complete_done(napi, processed)) {
		if (unlikely(mango_virtio_net_virtqueue_poll(vq, opaque)))
			mango_virtio_net_napi_schedule(napi, vq);
	} else {
		mango_virtio_net_virtqueue_disable_cb(vq);
	}
}

static void mango_virtio_net_clean_tx(struct mango_virtio_net_rx_virtqueue *rxq,
				      int budget)
{
	struct mango_virtio_net_priv *priv = rxq->common.vq->priv;
	unsigned int index = priv->dev_ops->vq2rxq(rxq->common.vq);
	struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[index];
	struct netdev_queue *net_txq = netdev_get_tx_queue(priv->netdev, index);

	if (!txq->common.napi.weight)
		return;

	if (__netif_tx_trylock(net_txq)) {
		do {
			mango_virtio_net_virtqueue_disable_cb(txq->common.vq);
			mango_virtio_net_free_old_tx_skbs(txq, !!budget);
		} while (unlikely(!mango_virtio_net_virtqueue_enable_cb_delayed(
			txq->common.vq)));

		if (CHECK_VQ_ENOUGH(txq->common.vq->num_free))
			netif_tx_wake_queue(net_txq);

		__netif_tx_unlock(net_txq);
	}
}

static int mango_virtio_net_poll_rx(struct napi_struct *napi, int budget)
{
	struct mango_virtio_net_rx_virtqueue *rxq = container_of(
		napi, struct mango_virtio_net_rx_virtqueue, common.napi);
	unsigned int received_packets = 0;

	mango_virtio_net_clean_tx(rxq, budget);

	received_packets = mango_virtio_net_receive(rxq, budget);

	if (received_packets < budget)
		mango_virtio_net_napi_complete(napi, rxq->common.vq,
					       received_packets);

	return received_packets;
}

static int mango_virtio_net_poll_tx(struct napi_struct *napi, int budget)
{
	struct mango_virtio_net_tx_virtqueue *txq = container_of(
		napi, struct mango_virtio_net_tx_virtqueue, common.napi);
	struct mango_virtio_net_priv *priv = txq->common.vq->priv;
	unsigned int index = priv->dev_ops->vq2txq(txq->common.vq);
	struct netdev_queue *net_txq;
	int opaque;
	bool done;

	net_txq = netdev_get_tx_queue(priv->netdev, index);
	__netif_tx_lock(net_txq, raw_smp_processor_id());

	mango_virtio_net_virtqueue_disable_cb(txq->common.vq);

	mango_virtio_net_free_old_tx_skbs(txq, !!budget);

	if (CHECK_VQ_ENOUGH(txq->common.vq->num_free))
		netif_tx_wake_queue(net_txq);

	opaque = mango_virtio_net_virtqueue_enable_cb_prepare(txq->common.vq);

	done = napi_complete_done(napi, 0);

	if (!done)
		mango_virtio_net_virtqueue_disable_cb(txq->common.vq);

	__netif_tx_unlock(net_txq);

	if (done &&
	    unlikely(mango_virtio_net_virtqueue_poll(txq->common.vq, opaque))) {
		if (napi_schedule_prep(napi)) {
			__netif_tx_lock(net_txq, raw_smp_processor_id());
			mango_virtio_net_virtqueue_disable_cb(txq->common.vq);
			__netif_tx_unlock(net_txq);
			__napi_schedule(napi);
		}
	}

	return 0;
}

int mango_virtio_net_alloc_vqs(struct mango_virtio_net_priv *priv)
{
	u16 i;
	int ret = -ENOMEM;

	if (priv->queue_pairs == 0) {
		pr_err("Invalid queue_pairs: %u\n", priv->queue_pairs);
		return -EINVAL;
	}

	if (rx_fill_default == 0 || rx_fill_default > priv->queue_size)
		priv->rx_fill_target = priv->queue_size;
	else
		priv->rx_fill_target = max_t(u32, rx_fill_default, RX_FILL_MIN);

	priv->vring_info = kcalloc(priv->queue_pairs * 2,
				   sizeof(struct mango_vring_info), GFP_KERNEL);
	if (!priv->vring_info)
		return -ENOMEM;

	priv->rx_virtqs = kcalloc(priv->queue_pairs, sizeof(*priv->rx_virtqs),
				  GFP_KERNEL);
	if (!priv->rx_virtqs)
		goto free_vring_info;

	priv->tx_virtqs = kcalloc(priv->queue_pairs, sizeof(*priv->tx_virtqs),
				  GFP_KERNEL);
	if (!priv->tx_virtqs)
		goto free_rx_virtqs;

	INIT_DELAYED_WORK(&priv->refill, mango_virtio_net_refill_work);
	for (i = 0; i < priv->queue_pairs; i++) {
		int j;

		mango_compat_netif_napi_add(priv->netdev,
					    &priv->rx_virtqs[i].common.napi,
					    mango_virtio_net_poll_rx);
		mango_compat_netif_napi_add_tx_weight(
			priv->netdev, &priv->tx_virtqs[i].common.napi,
			mango_virtio_net_poll_tx, napi_tx ? napi_weight : 0);

		sg_init_table(priv->rx_virtqs[i].common.sg,
			      ARRAY_SIZE(priv->rx_virtqs[i].common.sg));
		ewma_pkt_len_init(&priv->rx_virtqs[i].mrg_avg_pkt_len);

		priv->rx_virtqs[i].fill.starve_events = 0;

		sg_init_table(priv->tx_virtqs[i].common.sg,
			      ARRAY_SIZE(priv->tx_virtqs[i].common.sg));

		u64_stats_init(&priv->rx_virtqs[i].stats.syncp);
		u64_stats_init(&priv->tx_virtqs[i].stats.syncp);

		if (!priv->big_packets) {
			priv->rx_virtqs[i].pa = mango_page_alloc_create(
				priv->queue_size, NUMA_NO_NODE);
			if (IS_ERR(priv->rx_virtqs[i].pa)) {
				ret = PTR_ERR(priv->rx_virtqs[i].pa);
				priv->rx_virtqs[i].pa = NULL;
				for (j = 0; j <= i; j++) {
					netif_napi_del(
						&priv->rx_virtqs[j].common.napi);
					netif_napi_del(
						&priv->tx_virtqs[j].common.napi);
					mango_page_alloc_destroy(
						priv->rx_virtqs[j].pa);
					priv->rx_virtqs[j].pa = NULL;
				}
				goto free_tx_virtqs;
			}
		}
	}

	return 0;

free_tx_virtqs:
	kfree(priv->tx_virtqs);
	priv->tx_virtqs = NULL;
free_rx_virtqs:
	kfree(priv->rx_virtqs);
	priv->rx_virtqs = NULL;
free_vring_info:
	kfree(priv->vring_info);
	priv->vring_info = NULL;
	return ret;
}

unsigned int
mango_virtio_net_mergeable_min_buf_len(struct mango_virtio_net_priv *priv,
				       struct mango_virtio_net_virtqueue *vq)
{
	const unsigned int hdr_len = sizeof(struct virtio_net_hdr_mrg_rxbuf);
	unsigned int rq_size = mango_virtio_net_virtqueue_get_vring_size(vq);
	unsigned int packet_len =
		priv->big_packets ? IP_MAX_MTU : priv->netdev->max_mtu;
	unsigned int buf_len = hdr_len + ETH_HLEN + VLAN_HLEN + packet_len;
	unsigned int min_buf_len = DIV_ROUND_UP(buf_len, rq_size);

	return max(max(min_buf_len, hdr_len) - hdr_len,
		   (unsigned int)GOOD_PACKET_LEN);
}

static void
_mango_virtio_net_free_receive_bufs(struct mango_virtio_net_priv *priv)
{
	int i;

	for (i = 0; i < priv->queue_pairs; i++) {
		while (priv->rx_virtqs[i].pages)
			__free_pages(mango_virtio_net_get_a_page(
					     &priv->rx_virtqs[i], GFP_KERNEL),
				     0);
	}
}

static void
mango_virtio_net_free_receive_bufs(struct mango_virtio_net_priv *priv)
{
	rtnl_lock();
	_mango_virtio_net_free_receive_bufs(priv);
	rtnl_unlock();
}

static void
mango_virtio_net_tx_free_unused_buf(struct mango_virtio_net_virtqueue *vq,
				    void *buf)
{
	dev_kfree_skb(ptr_to_skb(buf));
}

static void
mango_virtio_net_rx_free_unused_buf(struct mango_virtio_net_virtqueue *vq,
				    void *buf)
{
	struct mango_virtio_net_priv *priv = vq->priv;
	int i = priv->dev_ops->vq2rxq(vq);

	if (priv->big_packets)
		mango_virtio_net_give_pages(&priv->rx_virtqs[i], buf);
	else
		mango_page_alloc_put_page(priv->rx_virtqs[i].pa,
					  virt_to_head_page(buf), false);
}

void mango_virtio_net_free_unused_bufs(struct mango_virtio_net_priv *priv)
{
	void *buf;
	int i;

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_virtqueue *vq =
			priv->tx_virtqs[i].common.vq;
		while ((buf = mango_virtio_net_virtqueue_detach_unused_buf(
				vq)) != NULL)
			mango_virtio_net_tx_free_unused_buf(vq, buf);
		cond_resched();
	}

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_virtqueue *vq =
			priv->rx_virtqs[i].common.vq;
		while ((buf = mango_virtio_net_virtqueue_detach_unused_buf(
				vq)) != NULL)
			mango_virtio_net_rx_free_unused_buf(vq, buf);
		cond_resched();
	}
}

void mango_virtio_net_remove_vq_common(struct mango_virtio_net_priv *priv)
{
	cancel_delayed_work_sync(&priv->refill);

	mango_virtio_net_free_unused_bufs(priv);

	mango_virtio_net_free_receive_bufs(priv);

	mango_virtio_net_free_vqs(priv);
}

struct mango_virtio_net_priv *
mango_virtio_net_alloc_netdev(struct mango_virtio_net_config *config)
{
	struct mango_virtio_net_priv *priv;
	struct net_device *netdev;

	netdev =
		alloc_etherdev_mqs(sizeof(*priv), MANGO_VIRTIO_NET_MAX_TX_QUEUE,
				   MANGO_VIRTIO_NET_MAX_RX_QUEUE);
	if (!netdev) {
		pr_err("Failed to allocate etherdev\n");
		return NULL;
	}

	netdev->netdev_ops = &mango_virtio_net_netdev_ops;
	netif_carrier_off(netdev);

	priv = netdev_priv(netdev);
	memset(priv, 0, sizeof(struct mango_virtio_net_priv));

	mutex_init(&priv->netdev_lock);
	mutex_init(&priv->event_lock);

	INIT_DELAYED_WORK(&priv->link_work, mango_virtio_net_link_work);
	INIT_DELAYED_WORK(&priv->ring_check, mango_virtio_net_ring_check_work);

	INIT_LIST_HEAD(&priv->event_ipaddr);
	INIT_LIST_HEAD(&priv->event_submask);
	INIT_LIST_HEAD(&priv->event_macaddr);
	INIT_LIST_HEAD(&priv->mango_vqs);
	spin_lock_init(&priv->mango_vqs_list_lock);
	spin_lock_init(&priv->refill_lock);

	priv->dev = config->dev;
	priv->devlink_dev = config->devlink_dev ?: config->dev;
	priv->devlink_parent = config->devlink_parent;
	priv->core = config->core;
	priv->netdev = netdev;
	priv->use_bql = config->use_bql;
	priv->dev_ops = config->dev_ops;
	priv->mgmt_port = config->mgmt_port;

	SET_NETDEV_DEV(netdev, priv->dev);

	netdev->sysfs_groups[0] = &mango_virtio_net_sysfs_group;

	mango_virtio_net_set_ethtool_ops(netdev);

	return priv;
}

static inline bool
mango_virtio_net_has_feature(const struct mango_virtio_net_priv *priv,
			     unsigned int fbit)
{
	return priv->features & BIT_ULL(fbit);
}

void mango_virtio_net_setup_offload_features(struct mango_virtio_net_priv *priv)
{
	struct net_device *netdev = priv->netdev;
	netdev_features_t tx_csum_feat =
		priv->tx_csum_ipv4_only ? NETIF_F_IP_CSUM : NETIF_F_HW_CSUM;
	if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_CSUM)) {
		netdev->hw_features |= tx_csum_feat | NETIF_F_SG;
		if (priv->enable_tx_csum_by_default)
			netdev->features |= tx_csum_feat | NETIF_F_SG;
		else if (priv->mergeable_rx_bufs)
			netdev->features |= NETIF_F_SG;

		if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_GSO)) {
			netdev->hw_features |=
				NETIF_F_TSO | NETIF_F_TSO_ECN | NETIF_F_TSO6;
		}
		if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_HOST_TSO4))
			netdev->hw_features |= NETIF_F_TSO;
		if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_HOST_TSO6))
			netdev->hw_features |= NETIF_F_TSO6;
		if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_HOST_ECN))
			netdev->hw_features |= NETIF_F_TSO_ECN;

		netdev->features |= NETIF_F_GSO_ROBUST;

		if (priv->enable_gso_by_default)
			netdev->features |=
				netdev->hw_features & NETIF_F_ALL_TSO;
	}
	if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_GUEST_CSUM)) {
		netdev->hw_features |= NETIF_F_RXCSUM;
		if (priv->enable_rx_csum_by_default)
			netdev->features |= NETIF_F_RXCSUM;
	}
	if (mango_virtio_net_has_feature(priv, VIRTIO_NET_F_GUEST_TSO4) ||
	    mango_virtio_net_has_feature(priv, VIRTIO_NET_F_GUEST_TSO6))
		netdev->features |= NETIF_F_GRO_HW;
	if (mango_virtio_net_has_feature(priv,
					 VIRTIO_NET_F_CTRL_GUEST_OFFLOADS))
		netdev->hw_features |= NETIF_F_GRO_HW;
}
