// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitmap.h>
#include <linux/bitops.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/inetdevice.h>
#include <linux/ip.h>
#include <linux/kthread.h>
#include <linux/llist.h>
#include <linux/netdevice.h>
#include <linux/nmi.h>
#include <linux/percpu.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/tcp.h>
#include <linux/topology.h>
#include <linux/udp.h>

#include <linux/wait.h>
#include <net/checksum.h>
#if __has_include(<linux/unaligned.h>)
#include <linux/unaligned.h>
#else
#include <asm/unaligned.h>
#endif

#include <mango_compat/netdev.h>

#include "../dev.h"
#include "../transport/transport.h"
#include "hw.h"
#include "netdev.h"

#define MPIPE_TX_WAKE_FREE_SLOTS (MANGO_MGMT_MPIPE_QUEUE_SIZE / 4)

#define MPIPE_RX_WAKE_AVAIL_WORDS 1

#define MPIPE_TX_WAKE_TIMEOUT_JIFFIES max_t(long, 1, msecs_to_jiffies(1))

#define MPIPE_CARRIER_DOWN_JIFFIES (2 * HZ)

struct mpipe_skb_cb {
	u32 frame_key;
	struct llist_node ll;
};

#define MPIPE_SKB_CB(skb) ((struct mpipe_skb_cb *)(skb)->cb)

static inline struct sk_buff *mpipe_skb_from_ll_node(struct llist_node *node)
{
	struct mpipe_skb_cb *cb = container_of(node, struct mpipe_skb_cb, ll);

	return container_of((void *)cb, struct sk_buff, cb);
}

static inline size_t mpipe_encoded_size(struct sk_buff *skb)
{
	return (DIV_ROUND_UP(skb->len, 4) + 2) * sizeof(u32);
}

static void mpipe_pick_frame_key(struct mango_mgmt_mpipe_netdev_priv *priv,
				 struct sk_buff *skb)
{
	size_t nwords = DIV_ROUND_UP(skb->len, 4);
	size_t full = skb->len / 4;
	unsigned long *used = this_cpu_ptr(priv->encode_bitset_pcpu);
	size_t m, bits;
	u32 mask, gap;
	size_t i;
	bool aligned;

	if (unlikely(nwords == 0)) {
		MPIPE_SKB_CB(skb)->frame_key = 1;
		return;
	}

	m = fls(nwords);
	bits = 1UL << m;
	mask = (u32)(bits - 1);

	bitmap_zero(used, bits);

	aligned = !((unsigned long)skb->data & 3);
	if (likely(aligned)) {
		const u32 *words = (const u32 *)skb->data;

		for (i = 0; i < full; i++)
			__set_bit(words[i] & mask, used);
	} else {
		for (i = 0; i < full; i++)
			__set_bit(get_unaligned(
					  (const u32 *)(skb->data + i * 4)) &
					  mask,
				  used);
	}

	if (skb->len & 3) {
		u32 w = 0;

		memcpy(&w, skb->data + full * 4, skb->len & 3);
		__set_bit(w & mask, used);
	}

	gap = find_first_zero_bit(used, bits);

	MPIPE_SKB_CB(skb)->frame_key = (gap == 0) ? (u32)(1u << m) : gap;
}

static void mango_mgmt_mpipe_nat_fix_l4_csum(struct sk_buff *skb,
					     struct iphdr *iph, __be32 old_ip,
					     __be32 new_ip)
{
	__sum16 *csum;

	if (iph->protocol == IPPROTO_TCP) {
		csum = &tcp_hdr(skb)->check;
	} else if (iph->protocol == IPPROTO_UDP) {
		csum = &udp_hdr(skb)->check;
		if (!*csum)
			return;
	} else {
		return;
	}

	inet_proto_csum_replace4(csum, skb, old_ip, new_ip, true);
}

static bool mpipe_tx_nat(struct mango_mgmt_mpipe_netdev_priv *priv,
			 struct sk_buff *skb)
{
	long ext;
	struct iphdr *iph;
	__be32 soc_int, soc_ext, old_dst;

	if (priv->is_soc)
		return true;

	ext = atomic_long_read(&priv->nat.external);
	if (ext == MANGO_MGMT_IP_PAIR_UNSET ||
	    skb->protocol != htons(ETH_P_IP) || skb->len < sizeof(struct iphdr))
		return true;

	iph = (struct iphdr *)skb->data;
	soc_ext = nat_soc(ext);
	old_dst = iph->daddr;

	if (old_dst != soc_ext)
		return false;

	soc_int = (__force __be32)atomic_read(&priv->nat.soc_internal_ip);
	iph->daddr = soc_int;
	inet_proto_csum_replace4(&iph->check, skb, old_dst, soc_int, false);
	mango_mgmt_mpipe_nat_fix_l4_csum(skb, iph, old_dst, soc_int);
	return true;
}

static void mpipe_rx_nat(struct mango_mgmt_mpipe_netdev_priv *priv,
			 struct sk_buff *skb)
{
	long ext;
	struct iphdr *iph;
	__be32 soc_ext, old_src;

	if (priv->is_soc)
		return;

	ext = atomic_long_read(&priv->nat.external);
	if (ext == MANGO_MGMT_IP_PAIR_UNSET || skb->len < sizeof(struct iphdr))
		return;

	iph = (struct iphdr *)skb->data;
	soc_ext = nat_soc(ext);
	old_src = iph->saddr;

	if (old_src != (__force __be32)atomic_read(&priv->nat.soc_internal_ip))
		atomic_set(&priv->nat.soc_internal_ip, (__force int)old_src);

	skb_reset_network_header(skb);
	skb_set_transport_header(skb, iph->ihl * 4);

	iph->saddr = soc_ext;
	inet_proto_csum_replace4(&iph->check, skb, old_src, soc_ext, false);
	mango_mgmt_mpipe_nat_fix_l4_csum(skb, iph, old_src, soc_ext);
}

static netdev_tx_t mpipe_netdev_xmit(struct sk_buff *skb,
				     struct net_device *ndev)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

	if (unlikely(!skb->len || skb->len > MANGO_MGMT_MPIPE_NETDEV_MTU ||
		     skb->protocol == htons(ETH_P_IPV6)))
		goto drop;

	if (!mpipe_tx_nat(priv, skb))
		goto drop;

	mpipe_pick_frame_key(priv, skb);

	netdev_sent_queue(ndev, mpipe_encoded_size(skb));

	llist_add(&MPIPE_SKB_CB(skb)->ll, &priv->tx_llist);

	if (!netdev_xmit_more())
		wake_up(&priv->tx_wq);

	return NETDEV_TX_OK;

drop:
	skb_orphan(skb);
	dev_kfree_skb_any(skb);
	ndev->stats.tx_dropped++;
	return NETDEV_TX_OK;
}

static inline void mpipe_drain_pending_softirqs(bool *dirty)
{
	if (!*dirty)
		return;
	local_bh_disable();
	local_bh_enable();
	*dirty = false;
}

static int mpipe_wait_tx_space(struct mango_mgmt_mpipe_netdev_priv *priv,
			       struct net_device *ndev)
{
	unsigned long start = jiffies;
	long irq_baseline;
	int ret;

	irq_baseline = mango_mgmt_mpipe_hw_tx_irq_count(priv->mgmt_dev);

	mango_mgmt_mpipe_hw_enable_tx_irq(priv->mgmt_dev,
					  MPIPE_TX_WAKE_FREE_SLOTS);

	while (!kthread_should_stop()) {
		size_t avail;

		mpipe_drain_pending_softirqs(&priv->tx_softirq_dirty);

		avail = mango_mgmt_mpipe_hw_tx_available(priv->mgmt_dev);
		if (avail > 0) {
			priv->tx_avail = avail;
			ret = 0;
			goto out;
		}

		wait_event_interruptible_timeout(
			priv->tx_wq,
			kthread_should_stop() ||
				mango_mgmt_mpipe_hw_tx_irq_count(
					priv->mgmt_dev) != irq_baseline,
			HZ);

		if (kthread_should_stop()) {
			ret = -EINTR;
			goto out;
		}

		if (mango_mgmt_mpipe_hw_tx_irq_count(priv->mgmt_dev) !=
		    irq_baseline) {
			priv->tx_avail = MPIPE_TX_WAKE_FREE_SLOTS;
			ret = 0;
			goto out;
		}

		if (netif_carrier_ok(ndev) &&
		    time_after(jiffies, start + MPIPE_CARRIER_DOWN_JIFFIES))
			netif_carrier_off(ndev);
	}
	ret = -EINTR;

out:
	mango_mgmt_mpipe_hw_disable_tx_irq(priv->mgmt_dev);
	return ret;
}

static void mpipe_tx_emit_skb(struct mango_mgmt_mpipe_netdev_priv *priv,
			      struct net_device *ndev, struct sk_buff *skb)
{
	u32 key = MPIPE_SKB_CB(skb)->frame_key;
	const u8 *data = skb->data;
	size_t nwords = DIV_ROUND_UP(skb->len, 4);
	const size_t total_wire_words = nwords + 2;
	const bool aligned = !((unsigned long)data & 3);
	const size_t tail = skb->len & 3;
	u32 word;
	size_t pos = 0;

	while (pos < total_wire_words) {
		if (priv->tx_avail == 0) {
			priv->tx_avail = mango_mgmt_mpipe_hw_tx_available(
				priv->mgmt_dev);
			if (priv->tx_avail == 0) {
				if (mpipe_wait_tx_space(priv, ndev))
					goto err_shutdown;
				continue;
			}
		}

		while (priv->tx_avail > 0 && pos < total_wire_words) {
			u32 out;

			if (pos == 0) {
				out = key;
			} else if (pos <= nwords) {
				size_t wi = pos - 1;

				if (unlikely(tail && wi == nwords - 1)) {
					word = 0;
					memcpy(&word, data + wi * 4, tail);
				} else if (likely(aligned)) {
					word = ((const u32 *)data)[wi];
				} else {
					word = get_unaligned(
						(const u32 *)(data + wi * 4));
				}
				out = word ^ key;
			} else {
				out = 0;
			}

			mango_mgmt_mpipe_hw_send(priv->mgmt_dev, out);
			pos++;
			priv->tx_avail--;
		}
	}

	netdev_completed_queue(ndev, 1, total_wire_words * sizeof(u32));
	touch_softlockup_watchdog();
	priv->tx_softirq_dirty = true;
	atomic_long_add(pos, &priv->tx_words);
	ndev->stats.tx_packets++;
	ndev->stats.tx_bytes += skb->len;

	if (unlikely(!netif_carrier_ok(ndev)))
		netif_carrier_on(ndev);
	return;

err_shutdown:
	netdev_completed_queue(ndev, 1, total_wire_words * sizeof(u32));
	priv->tx_softirq_dirty = true;
	atomic_long_add(pos, &priv->tx_words);
}

static int mpipe_netdev_tx_thread(void *data)
{
	struct net_device *ndev = data;
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

	while (!kthread_should_stop()) {
		struct llist_node *node;

		node = llist_del_all(&priv->tx_llist);
		if (!node) {
			mpipe_drain_pending_softirqs(&priv->tx_softirq_dirty);

			wait_event_interruptible_timeout(
				priv->tx_wq,
				kthread_should_stop() ||
					!llist_empty(&priv->tx_llist),
				MPIPE_TX_WAKE_TIMEOUT_JIFFIES);
			if (kthread_should_stop())
				break;
			continue;
		}

		node = llist_reverse_order(node);

		while (node) {
			struct llist_node *next = node->next;
			struct sk_buff *skb = mpipe_skb_from_ll_node(node);

			mpipe_tx_emit_skb(priv, ndev, skb);
			skb_orphan(skb);
			dev_kfree_skb_any(skb);
			node = next;
		}
	}

	return 0;
}

static struct sk_buff *
mpipe_rx_alloc_skb(struct mango_mgmt_mpipe_netdev_priv *priv,
		   struct net_device *ndev)
{
	if (priv->rx_skb_pool_count > 0)
		return priv->rx_skb_pool[--priv->rx_skb_pool_count];
	return netdev_alloc_skb(ndev, MANGO_MGMT_MPIPE_NETDEV_MTU);
}

static void mpipe_rx_refill_pool(struct mango_mgmt_mpipe_netdev_priv *priv,
				 struct net_device *ndev)
{
	while (priv->rx_skb_pool_count < MPIPE_RX_SKB_POOL_SIZE) {
		struct sk_buff *skb =
			netdev_alloc_skb(ndev, MANGO_MGMT_MPIPE_NETDEV_MTU);

		if (!skb)
			break;
		priv->rx_skb_pool[priv->rx_skb_pool_count++] = skb;
	}
}

static struct sk_buff *
mpipe_rx_consume_word(struct mango_mgmt_mpipe_netdev_priv *priv,
		      struct net_device *ndev, u32 word)
{
	if (priv->rx_draining) {
		if (word == 0) {
			priv->rx_draining = false;
			atomic_long_inc(&priv->rx_resyncs);
		}
		return NULL;
	}

	if (!priv->rx_skb) {
		if (word == 0)
			return NULL;

		priv->rx_skb = mpipe_rx_alloc_skb(priv, ndev);
		if (!priv->rx_skb) {
			ndev->stats.rx_dropped++;
			priv->rx_draining = true;
			return NULL;
		}
		priv->rx_frame_key = word;
		priv->rx_payload_words = 0;
		return NULL;
	}

	if (word == 0) {
		struct sk_buff *skb = priv->rx_skb;
		u32 *payload = (u32 *)skb->data;
		size_t i;

		priv->rx_skb = NULL;

		for (i = 0; i < priv->rx_payload_words; i++)
			payload[i] ^= priv->rx_frame_key;

		ndev->stats.rx_packets++;
		ndev->stats.rx_bytes += skb->len;
		return skb;
	}

	if (priv->rx_payload_words * sizeof(u32) >=
	    MANGO_MGMT_MPIPE_NETDEV_MTU) {
		dev_kfree_skb_any(priv->rx_skb);
		priv->rx_skb = NULL;
		priv->rx_draining = true;
		return NULL;
	}

	skb_put_data(priv->rx_skb, &word, sizeof(word));
	priv->rx_payload_words++;
	return NULL;
}

static int mpipe_netdev_rx_thread(void *data)
{
	struct net_device *ndev = data;
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

	while (!kthread_should_stop()) {
		bool produced;

		if (priv->rx_avail == 0) {
			long baseline;

			mpipe_rx_refill_pool(priv, ndev);
			mpipe_drain_pending_softirqs(&priv->rx_softirq_dirty);

			baseline = mango_mgmt_mpipe_hw_rx_irq_count(
				priv->mgmt_dev);
			mango_mgmt_mpipe_hw_enable_rx_irq(
				priv->mgmt_dev, MPIPE_RX_WAKE_AVAIL_WORDS);

			priv->rx_avail = mango_mgmt_mpipe_hw_rx_available(
				priv->mgmt_dev);
			if (priv->rx_avail == 0) {
				wait_event_interruptible(
					priv->rx_wq,
					kthread_should_stop() ||
						mango_mgmt_mpipe_hw_rx_irq_count(
							priv->mgmt_dev) !=
							baseline);
			}

			mango_mgmt_mpipe_hw_disable_rx_irq(priv->mgmt_dev);
			if (kthread_should_stop())
				break;
			continue;
		}

		if (unlikely(!netif_carrier_ok(ndev)))
			netif_carrier_on(ndev);

		produced = false;
		while (priv->rx_avail > 0) {
			u32 word = mango_mgmt_mpipe_hw_recv(priv->mgmt_dev);
			struct sk_buff *skb;

			priv->rx_avail--;
			atomic_long_inc(&priv->rx_words);

			skb = mpipe_rx_consume_word(priv, ndev, word);
			if (skb) {
				llist_add(&MPIPE_SKB_CB(skb)->ll,
					  &priv->rx_llist);
				produced = true;
			}
		}

		if (produced) {
			napi_schedule(&priv->rx_napi);
			touch_softlockup_watchdog();
			priv->rx_softirq_dirty = true;
		}
	}

	return 0;
}

static int mpipe_rx_napi_poll(struct napi_struct *napi, int budget)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = container_of(
		napi, struct mango_mgmt_mpipe_netdev_priv, rx_napi);
	struct net_device *ndev = napi->dev;
	struct llist_node *node;
	int packets = 0;

	node = priv->rx_pending;
	priv->rx_pending = NULL;

	while (packets < budget) {
		struct llist_node *next;
		struct sk_buff *skb;

		if (!node) {
			node = llist_del_all(&priv->rx_llist);
			if (!node)
				break;
			node = llist_reverse_order(node);
		}

		next = node->next;
		skb = mpipe_skb_from_ll_node(node);

		if (skb->len >= sizeof(struct iphdr) &&
		    ((struct iphdr *)skb->data)->version == 6) {
			ndev->stats.rx_dropped++;
			dev_kfree_skb_any(skb);
			node = next;
			continue;
		}

		mpipe_rx_nat(priv, skb);
		skb->protocol = htons(ETH_P_IP);
		skb_reset_network_header(skb);
		skb->dev = ndev;
		skb->pkt_type = PACKET_HOST;

		napi_gro_receive(napi, skb);
		packets++;
		node = next;
	}

	priv->rx_pending = node;

	if (!node && llist_empty(&priv->rx_llist))
		napi_complete_done(napi, packets);

	return packets;
}

static void mango_mgmt_mpipe_tx_irq_cb(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;
	struct mango_mgmt_mpipe_netdev_priv *priv;

	if (!ndev)
		return;
	priv = netdev_priv(ndev);
	wake_up(&priv->tx_wq);
}

static void mango_mgmt_mpipe_rx_irq_cb(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;
	struct mango_mgmt_mpipe_netdev_priv *priv;

	if (!ndev)
		return;
	priv = netdev_priv(ndev);
	wake_up(&priv->rx_wq);
}

static const struct mango_mgmt_mpipe_hw_config mango_mgmt_mpipe_netdev_hw_cfg = {
	.tx_callback = mango_mgmt_mpipe_tx_irq_cb,
	.rx_callback = mango_mgmt_mpipe_rx_irq_cb,
};

static int mpipe_workers_start(struct net_device *ndev)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);
	int node = dev_to_node(priv->mgmt_dev->dev);
	struct task_struct *tx_thread, *rx_thread;
	int devid = priv->mgmt_dev->mgmt.devid;

	priv->tx_avail = 0;
	priv->rx_avail = 0;
	priv->rx_frame_key = 0;
	priv->rx_payload_words = 0;
	priv->rx_draining = false;

	tx_thread = kthread_create(mpipe_netdev_tx_thread, ndev,
				   "mango_mgmt_tx/%d", devid);
	if (IS_ERR(tx_thread))
		return PTR_ERR(tx_thread);
	rx_thread = kthread_create(mpipe_netdev_rx_thread, ndev,
				   "mango_mgmt_rx/%d", devid);
	if (IS_ERR(rx_thread)) {
		kthread_stop(tx_thread);
		return PTR_ERR(rx_thread);
	}
	priv->tx_thread = tx_thread;
	priv->rx_thread = rx_thread;

	if (node >= 0) {
		const struct cpumask *mask = cpumask_of_node(node);
		int cpu_tx = cpumask_first(mask);
		int cpu_rx = cpumask_next(cpu_tx, mask);

		if (cpu_rx >= nr_cpu_ids)
			cpu_rx = cpu_tx;
		kthread_bind(tx_thread, cpu_tx);
		kthread_bind(rx_thread, cpu_rx);
	}

	wake_up_process(tx_thread);
	wake_up_process(rx_thread);
	return 0;
}

static void mpipe_workers_stop(struct net_device *ndev, bool disable_irqs)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);
	unsigned int bytes = 0, pkts = 0;
	struct llist_node *node;

	if (priv->tx_thread) {
		kthread_stop(priv->tx_thread);
		priv->tx_thread = NULL;
	}
	node = llist_del_all(&priv->tx_llist);
	while (node) {
		struct llist_node *next = node->next;
		struct sk_buff *skb = mpipe_skb_from_ll_node(node);

		bytes += mpipe_encoded_size(skb);
		pkts++;
		skb_orphan(skb);
		dev_kfree_skb_any(skb);
		node = next;
	}
	if (pkts)
		netdev_completed_queue(ndev, pkts, bytes);

	if (disable_irqs) {
		mango_mgmt_mpipe_hw_disable_tx_irq(priv->mgmt_dev);
		mango_mgmt_mpipe_hw_disable_rx_irq(priv->mgmt_dev);
	}

	if (priv->rx_thread) {
		kthread_stop(priv->rx_thread);
		priv->rx_thread = NULL;
	}
	if (priv->rx_skb) {
		dev_kfree_skb(priv->rx_skb);
		priv->rx_skb = NULL;
	}
	priv->rx_draining = false;
}

static int mpipe_netdev_open(struct net_device *ndev)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);
	bool quiesced;
	int ret = 0;

	BUILD_BUG_ON((1 << ENCODE_M_MAX) <=
		     DIV_ROUND_UP(MANGO_MGMT_MPIPE_NETDEV_MTU, 4));

	init_llist_head(&priv->tx_llist);
	init_llist_head(&priv->rx_llist);
	priv->rx_pending = NULL;
	priv->rx_skb = NULL;
	priv->rx_skb_pool_count = 0;

	priv->encode_bitset_pcpu = __alloc_percpu_gfp(
		BITS_TO_LONGS(1UL << ENCODE_M_MAX) * sizeof(long),
		__alignof__(long), GFP_KERNEL);
	if (!priv->encode_bitset_pcpu)
		return -ENOMEM;

	mango_compat_netif_napi_add(ndev, &priv->rx_napi, mpipe_rx_napi_poll);
	napi_enable(&priv->rx_napi);

	mutex_lock(&priv->workers_lock);
	quiesced = priv->quiesced;
	if (quiesced)
		priv->restart_pending = true;
	else
		ret = mpipe_workers_start(ndev);
	mutex_unlock(&priv->workers_lock);
	if (ret)
		goto err_tx_thread;

	netif_carrier_on(ndev);
	if (!quiesced)
		netif_start_queue(ndev);
	return 0;

err_tx_thread:
	napi_disable(&priv->rx_napi);
	netif_napi_del(&priv->rx_napi);
	free_percpu(priv->encode_bitset_pcpu);
	priv->encode_bitset_pcpu = NULL;
	return ret;
}

static int mpipe_netdev_stop(struct net_device *ndev)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);
	struct llist_node *node;

	netif_tx_disable(ndev);

	mutex_lock(&priv->workers_lock);
	mpipe_workers_stop(ndev, !priv->quiesced);
	priv->restart_pending = false;
	mutex_unlock(&priv->workers_lock);

	napi_disable(&priv->rx_napi);
	node = priv->rx_pending;
	priv->rx_pending = NULL;
	while (node) {
		struct llist_node *next = node->next;

		dev_kfree_skb_any(mpipe_skb_from_ll_node(node));
		node = next;
	}
	node = llist_del_all(&priv->rx_llist);
	while (node) {
		struct llist_node *next = node->next;

		dev_kfree_skb_any(mpipe_skb_from_ll_node(node));
		node = next;
	}
	netif_napi_del(&priv->rx_napi);

	while (priv->rx_skb_pool_count > 0)
		dev_kfree_skb(priv->rx_skb_pool[--priv->rx_skb_pool_count]);

	free_percpu(priv->encode_bitset_pcpu);
	priv->encode_bitset_pcpu = NULL;
	netdev_reset_queue(ndev);

	cancel_work_sync(&priv->nat_ip_change_work);
	return 0;
}

static void mpipe_netdev_tx_timeout(struct net_device *ndev,
				    unsigned int txqueue)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

	netdev_warn(ndev, "TX timeout — kthread may be stalled\n");
	ndev->stats.tx_errors++;

	if (priv->tx_thread)
		wake_up(&priv->tx_wq);
}

static void mpipe_netdev_get_stats64(struct net_device *ndev,
				     struct rtnl_link_stats64 *stats)
{
	stats->tx_packets = ndev->stats.tx_packets;
	stats->tx_bytes = ndev->stats.tx_bytes;
	stats->tx_dropped = ndev->stats.tx_dropped;
	stats->tx_errors = ndev->stats.tx_errors;
	stats->rx_packets = ndev->stats.rx_packets;
	stats->rx_bytes = ndev->stats.rx_bytes;
	stats->rx_dropped = ndev->stats.rx_dropped;
}

static const struct net_device_ops mpipe_netdev_ops = {
	.ndo_open = mpipe_netdev_open,
	.ndo_stop = mpipe_netdev_stop,
	.ndo_start_xmit = mpipe_netdev_xmit,
	.ndo_get_stats64 = mpipe_netdev_get_stats64,
	.ndo_tx_timeout = mpipe_netdev_tx_timeout,
};

static void mango_mgmt_mpipe_nat_ip_change_work_fn(struct work_struct *work)
{
	struct mango_mgmt_mpipe_netdev_priv *priv = container_of(
		work, struct mango_mgmt_mpipe_netdev_priv, nat_ip_change_work);
	struct mango_mgmt_mpipe_nat *nat = &priv->nat;
	struct net_device *ndev = mango_mgmt_mpipe_get_netdev(priv->mgmt_dev);
	__be32 soc_ext = MANGO_MGMT_IP_UNSET;

	if (ndev && mango_mgmt_link_ready(nat, ndev))
		soc_ext = nat_soc(atomic_long_read(&nat->external));

	if (nat->on_ip_change)
		nat->on_ip_change(nat->on_ip_change_ctx, soc_ext);
}

static void mpipe_netdev_setup(struct net_device *ndev)
{
	ndev->netdev_ops = &mpipe_netdev_ops;
	ndev->type = ARPHRD_NONE;
	ndev->flags = IFF_POINTOPOINT | IFF_NOARP;
	ndev->mtu = MANGO_MGMT_MPIPE_NETDEV_MTU;
	ndev->min_mtu = ETH_MIN_MTU;
	ndev->max_mtu = MANGO_MGMT_MPIPE_NETDEV_MTU;
	ndev->hard_header_len = 0;
	ndev->addr_len = ETH_ALEN;
	ndev->tx_queue_len = 1000;
	ndev->watchdog_timeo = 5 * HZ;
	ndev->needs_free_netdev = true;

	ndev->features &= ~(NETIF_F_IP_CSUM | NETIF_F_HW_CSUM);
	ndev->hw_features &= ~(NETIF_F_IP_CSUM | NETIF_F_HW_CSUM);
}

static struct net_device *
mango_mgmt_mpipe_netdev_alloc(struct mango_mgmt_dev *mgmt_dev)
{
	struct net_device *ndev;
	struct mango_mgmt_mpipe_netdev_priv *priv;

	if (mango_mgmt_transport_is_soc_device(mgmt_dev)) {
		ndev = alloc_netdev(sizeof(struct mango_mgmt_mpipe_netdev_priv),
				    "mango_mgmt", NET_NAME_USER,
				    mpipe_netdev_setup);
	} else {
		char name[IFNAMSIZ];

		snprintf(name, sizeof(name), "mango_mgmt%d",
			 mgmt_dev->mgmt.devid);
		ndev = alloc_netdev(sizeof(struct mango_mgmt_mpipe_netdev_priv),
				    name, NET_NAME_USER, mpipe_netdev_setup);
	}
	if (!ndev)
		return NULL;

	priv = netdev_priv(ndev);
	priv->mgmt_dev = mgmt_dev;
	priv->is_soc = mango_mgmt_transport_is_soc_device(mgmt_dev);

	init_waitqueue_head(&priv->tx_wq);
	init_waitqueue_head(&priv->rx_wq);
	mutex_init(&priv->workers_lock);

	atomic_set(&priv->nat.soc_internal_ip, (__force int)htonl(0xC0A80A02u));
	atomic_long_set(&priv->nat.external, MANGO_MGMT_IP_PAIR_UNSET);
	init_waitqueue_head(&priv->nat.ready_wq);
	INIT_WORK(&priv->nat_ip_change_work,
		  mango_mgmt_mpipe_nat_ip_change_work_fn);

	if (mgmt_dev->transport->get_mgmt_addr_bin) {
		u8 hwaddr[MAX_ADDR_LEN] = {};
		int len;
		const u8 *bin =
			mgmt_dev->transport->get_mgmt_addr_bin(mgmt_dev, &len);

		memcpy(hwaddr, bin, min_t(int, len, MAX_ADDR_LEN));
		ndev->addr_len = MAX_ADDR_LEN;
		dev_addr_set(ndev, hwaddr);
		ndev->addr_len = len;
	} else {
		ndev->addr_len = 0;
	}

	SET_NETDEV_DEV(ndev, mgmt_dev->dev);

	return ndev;
}

static bool mango_mgmt_mpipe_is_our_netdev(struct net_device *ndev)
{
	return ndev->netdev_ops == &mpipe_netdev_ops;
}

static bool mango_mgmt_mpipe_peer_ip_ok(__be32 host, __be32 peer, __be32 mask,
					int prefixlen)
{
	if ((peer & mask) != (host & mask))
		return false;
	if (prefixlen < 31) {
		if ((peer & ~mask) == 0)
			return false;
		if ((peer & ~mask) == ~mask)
			return false;
	}
	return true;
}

static int mango_mgmt_mpipe_derive_peer_ip(__be32 host, __be32 mask,
					   int prefixlen, __be32 *peer_out)
{
	__be32 candidates[] = {
		htonl(ntohl(host) + 1),
		htonl(ntohl(host) - 1),
	};
	int i;

	for (i = 0; i < 2; i++) {
		__be32 peer = candidates[i];

		if (!mango_mgmt_mpipe_peer_ip_ok(host, peer, mask, prefixlen))
			continue;
		*peer_out = peer;
		return 0;
	}
	return -EINVAL;
}

int mango_mgmt_mpipe_nat_set_soc_ip(struct mango_mgmt_dev *dev,
				    __be32 new_soc_ext)
{
	struct net_device *ndev = mango_mgmt_mpipe_get_netdev(dev);
	struct mango_mgmt_mpipe_netdev_priv *priv;
	struct in_device *in_dev;
	const struct in_ifaddr *ifa;
	__be32 host_ip, mask = 0;
	long ext, new_ext;
	int prefixlen;

	if (!ndev)
		return -ENODEV;
	priv = netdev_priv(ndev);
	if (priv->is_soc)
		return -EOPNOTSUPP;

	ext = atomic_long_read(&priv->nat.external);
	if (ext == MANGO_MGMT_IP_PAIR_UNSET)
		return -ENXIO;
	host_ip = nat_host(ext);

	if (nat_soc(ext) == new_soc_ext)
		return 0;

	if (new_soc_ext == host_ip)
		return -EINVAL;

	rcu_read_lock();
	in_dev = __in_dev_get_rcu(ndev);
	if (in_dev) {
		in_dev_for_each_ifa_rcu (ifa, in_dev) {
			if (ifa->ifa_local == host_ip) {
				mask = ifa->ifa_mask;
				break;
			}
		}
	}
	rcu_read_unlock();
	if (!mask)
		return -ENXIO;

	prefixlen = inet_mask_len(mask);
	if (!mango_mgmt_mpipe_peer_ip_ok(host_ip, new_soc_ext, mask, prefixlen))
		return -EINVAL;

	new_ext = nat_pack(host_ip, new_soc_ext);

	if (atomic_long_cmpxchg(&priv->nat.external, ext, new_ext) != ext)
		return -EAGAIN;

	wake_up_all(&priv->nat.ready_wq);

	schedule_work(&priv->nat_ip_change_work);

	dev_info(priv->mgmt_dev->dev,
		 "mpipe NAT: soc_ext overridden to %pI4/%d via sysfs\n",
		 &new_soc_ext, prefixlen);
	return 0;
}

static int mango_mgmt_mpipe_inetaddr_validator(struct notifier_block *nb,
					       unsigned long event, void *ptr)
{
	struct in_validator_info *ivi = ptr;
	struct net_device *ndev = ivi->ivi_dev->dev;
	struct mango_mgmt_mpipe_netdev_priv *priv;
	__be32 host_ip, soc_int;

	if (!mango_mgmt_mpipe_is_our_netdev(ndev))
		return NOTIFY_DONE;

	priv = netdev_priv(ndev);

	if (priv->is_soc)
		return NOTIFY_DONE;

	host_ip = ivi->ivi_addr;

	soc_int = (__force __be32)atomic_read(&priv->nat.soc_internal_ip);
	if (host_ip == soc_int) {
		dev_warn(
			priv->mgmt_dev->dev,
			"mpipe: %pI4 rejected — collides with SoC internal IP (%pI4)\n",
			&host_ip, &soc_int);
		return notifier_from_errno(-EINVAL);
	}

	return NOTIFY_DONE;
}

static int mango_mgmt_mpipe_inetaddr_event(struct notifier_block *nb,
					   unsigned long event, void *ptr)
{
	struct in_ifaddr *ifa = ptr;
	struct net_device *ndev = ifa->ifa_dev->dev;
	struct mango_mgmt_mpipe_netdev_priv *priv;
	struct mango_mgmt_mpipe_nat *nat;

	if (!mango_mgmt_mpipe_is_our_netdev(ndev))
		return NOTIFY_DONE;

	priv = netdev_priv(ndev);

	if (priv->is_soc)
		return NOTIFY_DONE;

	nat = &priv->nat;

	if (event == NETDEV_UP) {
		__be32 host_ip = ifa->ifa_local;
		__be32 mask = ifa->ifa_mask;
		int prefixlen = inet_mask_len(mask);
		__be32 peer;

		if (mango_mgmt_mpipe_derive_peer_ip(host_ip, mask, prefixlen,
						    &peer) == 0) {
			long old_ext = atomic_long_read(&nat->external);
			long new_ext = nat_pack(host_ip, peer);

			atomic_long_set(&nat->external, new_ext);
			wake_up_all(&nat->ready_wq);
			dev_info(priv->mgmt_dev->dev,
				 "mpipe NAT: host=%pI4 soc_ext=%pI4/%d\n",
				 &host_ip, &peer, prefixlen);

			if (old_ext != new_ext)
				schedule_work(&priv->nat_ip_change_work);
		}
	} else if (event == NETDEV_DOWN) {
		atomic_long_set(&nat->external, MANGO_MGMT_IP_PAIR_UNSET);
		wake_up_all(&nat->ready_wq);
		dev_info(priv->mgmt_dev->dev, "mpipe NAT: IP removed\n");

		schedule_work(&priv->nat_ip_change_work);
	}

	return NOTIFY_DONE;
}

static int mango_mgmt_mpipe_netdev_event(struct notifier_block *nb,
					 unsigned long event, void *ptr)
{
	struct net_device *ndev = netdev_notifier_info_to_dev(ptr);
	struct mango_mgmt_mpipe_netdev_priv *priv;

	if (!mango_mgmt_mpipe_is_our_netdev(ndev))
		return NOTIFY_DONE;

	priv = netdev_priv(ndev);

	if (priv->is_soc)
		return NOTIFY_DONE;

	if (event == NETDEV_UP || event == NETDEV_DOWN)
		schedule_work(&priv->nat_ip_change_work);

	return NOTIFY_DONE;
}

static struct notifier_block mango_mgmt_mpipe_inetaddr_validator_nb = {
	.notifier_call = mango_mgmt_mpipe_inetaddr_validator,
};

static struct notifier_block mango_mgmt_mpipe_netdev_nb = {
	.notifier_call = mango_mgmt_mpipe_netdev_event,
};

static struct notifier_block mango_mgmt_mpipe_inetaddr_nb = {
	.notifier_call = mango_mgmt_mpipe_inetaddr_event,
};

int mango_mgmt_mpipe_netdev_init_notifiers(void)
{
	int ret;

	ret = register_inetaddr_validator_notifier(
		&mango_mgmt_mpipe_inetaddr_validator_nb);
	if (ret)
		return ret;

	ret = register_inetaddr_notifier(&mango_mgmt_mpipe_inetaddr_nb);
	if (ret) {
		unregister_inetaddr_validator_notifier(
			&mango_mgmt_mpipe_inetaddr_validator_nb);
		return ret;
	}

	ret = register_netdevice_notifier(&mango_mgmt_mpipe_netdev_nb);
	if (ret) {
		unregister_inetaddr_notifier(&mango_mgmt_mpipe_inetaddr_nb);
		unregister_inetaddr_validator_notifier(
			&mango_mgmt_mpipe_inetaddr_validator_nb);
		return ret;
	}

	return 0;
}

void mango_mgmt_mpipe_netdev_exit_notifiers(void)
{
	unregister_netdevice_notifier(&mango_mgmt_mpipe_netdev_nb);
	unregister_inetaddr_notifier(&mango_mgmt_mpipe_inetaddr_nb);
	unregister_inetaddr_validator_notifier(
		&mango_mgmt_mpipe_inetaddr_validator_nb);
}

static int mpipe_irq_start(struct mango_mgmt_dev *dev)
{
	if (dev->transport->irq_setup(dev) > 0)
		return 0;

	return mango_mgmt_mpipe_hw_poll_start(dev);
}

static void mpipe_irq_stop(struct mango_mgmt_dev *dev)
{
	mango_mgmt_mpipe_hw_poll_stop(dev);
	dev->transport->irq_teardown(dev);
}

int mango_mgmt_mpipe_init(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev;
	int ret;

	ret = mango_mgmt_mpipe_hw_init(dev, &mango_mgmt_mpipe_netdev_hw_cfg);
	if (ret < 0)
		return ret;

	ret = mpipe_irq_start(dev);
	if (ret)
		goto err_irq;

	ndev = mango_mgmt_mpipe_netdev_alloc(dev);
	if (!ndev) {
		dev_err(dev->dev, "MPIPE: failed to allocate netdev\n");
		ret = -ENOMEM;
		goto err_irq;
	}

	ret = register_netdev(ndev);
	if (ret) {
		dev_err(dev->dev, "MPIPE: failed to register netdev: %d\n",
			ret);
		free_netdev(ndev);
		goto err_irq;
	}

	dev->mgmt.netdev = ndev;

	dev_info(dev->dev, "MPIPE: netdev %s registered (down, no IP)\n",
		 ndev->name);
	return 0;

err_irq:
	mpipe_irq_stop(dev);
	mango_mgmt_mpipe_hw_exit(dev);
	return ret;
}

void mango_mgmt_mpipe_exit(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;

	if (!ndev)
		return;

	mpipe_irq_stop(dev);
	unregister_netdev(ndev);
	mango_mgmt_mpipe_hw_exit(dev);

	dev->mgmt.netdev = NULL;
}

void mango_mgmt_mpipe_quiesce(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;

	if (!dev->mgmt.hw)
		return;

	if (ndev) {
		struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

		netif_device_detach(ndev);
		mutex_lock(&priv->workers_lock);
		priv->quiesced = true;
		if (priv->tx_thread || priv->rx_thread) {
			mpipe_workers_stop(ndev, true);
			priv->restart_pending = true;
		}
		mutex_unlock(&priv->workers_lock);
	}
	mpipe_irq_stop(dev);
}

int mango_mgmt_mpipe_resume(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;
	int ret;

	if (!dev->mgmt.hw)
		return 0;

	ret = mpipe_irq_start(dev);
	if (ret)
		return ret;
	if (ndev) {
		struct mango_mgmt_mpipe_netdev_priv *priv = netdev_priv(ndev);

		mutex_lock(&priv->workers_lock);
		if (priv->restart_pending)
			ret = mpipe_workers_start(ndev);
		if (!ret) {
			priv->quiesced = false;
			priv->restart_pending = false;
		}
		mutex_unlock(&priv->workers_lock);
		if (ret) {
			mpipe_irq_stop(dev);
			return ret;
		}
		netif_device_attach(ndev);
	}
	return 0;
}

int mango_mgmt_mpipe_fill(struct mango_mgmt_dev *dev, bool tx, size_t *fill)
{
	struct net_device *ndev = dev->mgmt.netdev;
	struct mango_mgmt_mpipe_netdev_priv *priv;
	int ret = 0;

	if (!dev->mgmt.hw || !ndev)
		return -ENODEV;
	priv = netdev_priv(ndev);
	mutex_lock(&priv->workers_lock);
	if (priv->quiesced)
		ret = -EAGAIN;
	else
		*fill = tx ? mango_mgmt_mpipe_hw_tx_fill(dev)
			   : mango_mgmt_mpipe_hw_rx_fill(dev);
	mutex_unlock(&priv->workers_lock);
	return ret;
}

struct net_device *mango_mgmt_mpipe_get_netdev(struct mango_mgmt_dev *dev)
{
	return dev->mgmt.netdev;
}

struct mango_mgmt_mpipe_nat *
mango_mgmt_mpipe_get_nat(struct mango_mgmt_dev *dev)
{
	struct net_device *ndev = dev->mgmt.netdev;
	struct mango_mgmt_mpipe_netdev_priv *priv;

	if (!ndev)
		return NULL;
	priv = netdev_priv(ndev);
	return &priv->nat;
}
