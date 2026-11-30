// SPDX-License-Identifier: GPL-2.0
/*
 * Parts derived from the Linux kernel's drivers/net/virtio_net.c
 * Copyright 2007 Rusty Russell <rusty@rustcorp.com.au> IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#include <net.h>
#include <export.h>
#include <mango_res.h>
#include <mango_regmap.h>

#include <linux/virtio.h>
#include <linux/virtio_ring.h>
#include <linux/printk.h>
#include <linux/cpu.h>
#include <linux/delay.h>
#include <linux/inet.h>
#include <linux/inetdevice.h>
#include <linux/topology.h>
#include <linux/reciprocal_div.h>
#include <linux/hashtable.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/dmi.h>
#include <linux/jhash.h>
#include <net/flow_dissector.h>

#include <mango_compat/interrupt.h>

#include "mango_virtio_net.h"
#include "mango_virtio_net_virtqueue.h"
#include "mango_virtio_net_devlink.h"
#include "mango_virtio_net_netdev_ops.h"

#include "bnic.h"
#include "bnic_regmap/common.h"
#include <mango_shell.h>

#include <port_api.h>

static void bnic_virtio_report_fatal(struct mango_virtio_net_priv *virtio,
				     const char *reason);

#define BNIC_FLOW_BUCKET_BITS 10
#define BNIC_FLOW_BUCKETS (1 << BNIC_FLOW_BUCKET_BITS)
#define BNIC_FLOW_MAX_ENTRIES 8192
#define BNIC_FLOW_IDLE_TIMEOUT (3 * HZ)
#define BNIC_FLOW_GC_PERIOD (1 * HZ)
#define BNIC_FLOW_GC_BUDGET 1024

#define TO_BNIC_PRIV(net) ((struct bnic_priv *)net->handle)

extern const struct net_device_ops mango_virtio_net_netdev_ops;

struct bnic_flow_entry {
	u32 key;
	u16 qidx;
	unsigned long last_used;
	struct hlist_node node;
};

struct bnic_coalesce_state {
	u32 rx_usecs;
	u32 rx_frames;
	u32 tx_usecs;
	u32 tx_frames;
};

struct bnic_priv;
static void bnic_coalesce_apply_initial(struct bnic_priv *priv);

struct bnic_priv {
	struct mango_core_dev *core;
	struct device *dev;

	struct mango_virtio_net_priv *virtio;

	struct bnic_regmap regmap;

	struct notifier_block inetaddr_nb;
	struct notifier_block netdev_nb;
	bool mac_logged;

	u32 version;
	bnic_feature feature;
	bnic_config conf_dev;
	bnic_config conf_drv;
	u32 max_virtqueue_pairs;
	u32 max_mtu;

	u32 func_id;
	u32 hw_port;
	struct mango_mgmt_port *port;
	bool claimed;

	u32 next_hw_vq_id;

	struct bnic_coalesce_state coalesce;

	struct list_head *irq_vq_list;

	spinlock_t flow_lock;
	struct hlist_head flow_buckets[BNIC_FLOW_BUCKETS];
	u16 txq_flow_count[MANGO_VIRTIO_NET_MAX_TX_QUEUE];
	u32 flow_entries;
	struct delayed_work flow_gc;
	u32 flow_gc_cursor;
};

static inline u32 bnic_flow_hash_from_skb(struct sk_buff *skb)
{
	u32 h = skb_get_hash(skb);
	if (unlikely(!h)) {
		struct flow_keys keys;
		if (skb_flow_dissect_flow_keys(skb, &keys, 0))
			h = flow_hash_from_keys(&keys);
		else
			h = (u32)(unsigned long)skb;
	}
	return h;
}

static inline u32 bnic_flow_bucket_idx(u32 flow_hash)
{
	return flow_hash & (BNIC_FLOW_BUCKETS - 1);
}

static inline struct bnic_flow_entry *
bnic_flow_find_locked(struct bnic_priv *priv, u32 bkt, u32 flow_hash)
{
	struct bnic_flow_entry *e;
	hlist_for_each_entry (e, &priv->flow_buckets[bkt], node) {
		if (e->key == flow_hash)
			return e;
	}
	return NULL;
}

static inline bool bnic_flow_try_evict_expired_locked(struct bnic_priv *priv,
						      u32 bkt,
						      unsigned long now)
{
	struct bnic_flow_entry *victim;
	struct hlist_node *tmp;

	hlist_for_each_entry_safe (victim, tmp, &priv->flow_buckets[bkt],
				   node) {
		if (time_after(now,
			       victim->last_used + BNIC_FLOW_IDLE_TIMEOUT)) {
			hlist_del(&victim->node);
			if (victim->qidx < MANGO_VIRTIO_NET_MAX_TX_QUEUE &&
			    priv->txq_flow_count[victim->qidx] > 0)
				priv->txq_flow_count[victim->qidx]--;
			kfree(victim);
			if (priv->flow_entries)
				priv->flow_entries--;
			return true;
		}
	}
	return false;
}

static inline u16 bnic_pick_least_loaded_locked(struct bnic_priv *priv,
						u16 qcount, u16 start)
{
	u16 global_min = priv->txq_flow_count[0];
	u16 i;

	for (i = 1; i < qcount; ++i)
		if (priv->txq_flow_count[i] < global_min)
			global_min = priv->txq_flow_count[i];

	for (i = 0; i < qcount; ++i) {
		u16 j = (start + i) % qcount;
		if (priv->txq_flow_count[j] == global_min)
			return j;
	}
	return 0;
}

static inline void bnic_flow_gc_start(struct bnic_priv *priv)
{
	if (delayed_work_pending(&priv->flow_gc))
		mod_delayed_work(system_wq, &priv->flow_gc,
				 BNIC_FLOW_GC_PERIOD);
	else
		queue_delayed_work(system_wq, &priv->flow_gc,
				   BNIC_FLOW_GC_PERIOD);
}

static inline void bnic_flow_gc_stop(struct bnic_priv *priv)
{
	cancel_delayed_work_sync(&priv->flow_gc);
}

static inline void bnic_virtio_notify_hw(struct mango_virtio_net_priv *virtio,
					 bool is_tx, u16 index)
{
	struct bnic_priv *priv = virtio->user_data;
	int hw_vq_id = is_tx ? BNIC_TX_HW_VQ_ID(virtio, index >> 1)
			     : BNIC_RX_HW_VQ_ID(virtio, index >> 1);

	bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_NOTIFY, hw_vq_id,
				1);
}

static inline int bnic_virtio_vq2txq(struct mango_virtio_net_virtqueue *vq)
{
	return (vq->index - 1) / 2;
}

static inline int bnic_virtio_vq2rxq(struct mango_virtio_net_virtqueue *vq)
{
	return vq->index / 2;
}

static void bnic_flow_gc_work(struct work_struct *work)
{
	struct delayed_work *dwork = to_delayed_work(work);
	struct bnic_priv *priv = container_of(dwork, struct bnic_priv, flow_gc);
	unsigned long now = jiffies;
	u32 scanned = 0;
	u32 b = READ_ONCE(priv->flow_gc_cursor) % BNIC_FLOW_BUCKETS;

	spin_lock_bh(&priv->flow_lock);
	for (; scanned < BNIC_FLOW_GC_BUDGET; scanned++) {
		struct bnic_flow_entry *e;
		struct hlist_node *tmp;
		struct hlist_head *head = &priv->flow_buckets[b];

		hlist_for_each_entry_safe (e, tmp, head, node) {
			if (time_after(now,
				       e->last_used + BNIC_FLOW_IDLE_TIMEOUT)) {
				hlist_del(&e->node);
				if (e->qidx < MANGO_VIRTIO_NET_MAX_TX_QUEUE &&
				    priv->txq_flow_count[e->qidx] > 0)
					priv->txq_flow_count[e->qidx]--;
				kfree(e);
				if (priv->flow_entries)
					priv->flow_entries--;
			}
		}

		b = (b + 1) & (BNIC_FLOW_BUCKETS - 1);
	}
	WRITE_ONCE(priv->flow_gc_cursor, b);
	spin_unlock_bh(&priv->flow_lock);

	mod_delayed_work(system_wq, &priv->flow_gc, BNIC_FLOW_GC_PERIOD);
}

static void bnic_flow_map_init(struct bnic_priv *priv)
{
	int i;

	spin_lock_init(&priv->flow_lock);
	for (i = 0; i < BNIC_FLOW_BUCKETS; ++i)
		INIT_HLIST_HEAD(&priv->flow_buckets[i]);
	memset(priv->txq_flow_count, 0, sizeof(priv->txq_flow_count));
	priv->flow_entries = 0;
	priv->flow_gc_cursor = 0;

	INIT_DELAYED_WORK(&priv->flow_gc, bnic_flow_gc_work);
}

static void bnic_flow_map_clear(struct bnic_priv *priv)
{
	unsigned int b;
	struct bnic_flow_entry *e;
	struct hlist_node *tmp;

	bnic_flow_gc_stop(priv);

	spin_lock_bh(&priv->flow_lock);
	for (b = 0; b < BNIC_FLOW_BUCKETS; ++b) {
		hlist_for_each_entry_safe (e, tmp, &priv->flow_buckets[b],
					   node) {
			hlist_del(&e->node);
			kfree(e);
		}
	}
	memset(priv->txq_flow_count, 0, sizeof(priv->txq_flow_count));
	priv->flow_entries = 0;
	spin_unlock_bh(&priv->flow_lock);
}

static u16 bnic_virtio_select_queue(struct mango_virtio_net_priv *virtio,
				    struct sk_buff *skb)
{
	struct bnic_priv *priv = virtio->user_data;
	struct bnic_flow_entry *e;

	u16 tx_qcount = priv->max_virtqueue_pairs;
	u16 qidx, start_idx;
	u32 bkt, flow_hash;

	if (unlikely(tx_qcount <= 1))
		return 0;

	flow_hash = bnic_flow_hash_from_skb(skb);

	bkt = bnic_flow_bucket_idx(flow_hash);

	spin_lock_bh(&priv->flow_lock);
	e = bnic_flow_find_locked(priv, bkt, flow_hash);
	if (e) {
		qidx = e->qidx;
		e->last_used = jiffies;
		goto out_found;
	}

	start_idx = reciprocal_scale(flow_hash ^ 0x85ebca6b, tx_qcount);
	qidx = bnic_pick_least_loaded_locked(priv, tx_qcount, start_idx);
	e = kzalloc(sizeof(*e), GFP_ATOMIC);
	if (likely(e) && priv->flow_entries < BNIC_FLOW_MAX_ENTRIES) {
		e->key = flow_hash;
		e->qidx = qidx;
		e->last_used = jiffies;
		hlist_add_head(&e->node, &priv->flow_buckets[bkt]);
		priv->txq_flow_count[qidx]++;
		priv->flow_entries++;
	} else if (e) {
		if (!bnic_flow_try_evict_expired_locked(priv, bkt, jiffies)) {
			kfree(e);
			qidx = reciprocal_scale(flow_hash, tx_qcount);
		} else {
			e->key = flow_hash;
			e->qidx = qidx;
			e->last_used = jiffies;
			hlist_add_head(&e->node, &priv->flow_buckets[bkt]);
			priv->txq_flow_count[qidx]++;
		}
	} else {
		qidx = reciprocal_scale(flow_hash, tx_qcount);
	}

out_found:
	spin_unlock_bh(&priv->flow_lock);
	return qidx;
}

static int bnic_set_hw_info(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;

	virtio->features = BNIC_VIRTIO_NET_FEATURES;
	if (priv->conf_dev.mrg_rxbuf & priv->conf_drv.mrg_rxbuf)
		virtio->features |= (1ULL << VIRTIO_NET_F_MRG_RXBUF);

	if (!priv->conf_dev.tso_enable)
		virtio->features &= ~((1ULL << VIRTIO_NET_F_HOST_TSO4) |
				      (1ULL << VIRTIO_NET_F_HOST_TSO6));

	if (!priv->conf_dev.tx_checksum)
		virtio->features &= ~(1ULL << VIRTIO_NET_F_CSUM);
	if (!priv->conf_dev.rx_checksum)
		virtio->features &= ~(1ULL << VIRTIO_NET_F_GUEST_CSUM);

	virtio->queue_pairs = priv->max_virtqueue_pairs;
	virtio->queue_align = 0x40;
	virtio->queue_size = BNIC_VIRTQUEUE_SIZE;
	virtio->queue_num = virtio->queue_pairs * 2;

	return 0;
}

static int bnic_vring_create_vqs(struct bnic_priv *priv, unsigned int nvqs,
				 struct mango_virtio_net_virtqueue *vqs[],
				 const char *const names[], const bool *ctx,
				 struct irq_affinity *desc)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;

	int i, ret;

	if (nvqs > MANGO_VIRTIO_NET_MAX_QUEUE_PAIRS * 2) {
		dev_err(priv->dev, "Requested too many virtqueues: %u\n", nvqs);
		return -EINVAL;
	}

	for (i = 0; i < nvqs; ++i) {
		struct mango_virtio_net_vring_virtqueue *vvq;

		if (!names[i]) {
			dev_err(priv->dev,
				"Virtqueue name is NULL for index %d\n", i);
			ret = -EINVAL;
			goto error;
		}

		vqs[i] = mango_virtio_net_vring_create_virtqueue_packed(
			virtio, (u32)i, virtio->queue_size, virtio->queue_align,
			true, ctx ? ctx[i] : false, NULL, names[i]);
		vvq = to_mango_virtio_net_vvq(vqs[i]);
		if (core->verbose) {
			dev_info(priv->dev, "Ring's VA=%p | PA=%llx",
				 vvq->packed.vring.desc,
				 vvq->packed.ring_dma_addr);
		}
		if (!vqs[i]) {
			dev_err(priv->dev, "Failed to create virtqueue %d\n",
				i);
			ret = -ENOMEM;
			goto error;
		}

		virtio->vring_info[i].desc =
			mango_virtio_net_virtqueue_get_desc_addr_packed(vqs[i]);
		virtio->vring_info[i].size =
			mango_virtio_net_virtqueue_get_vring_size(vqs[i]);

		if (i % 2 == 0) {
			virtio->rx_virtqs[i / 2].common.vq = vqs[i];
			virtio->rx_virtqs[i / 2].common.index = i;
			if (core->verbose)
				dev_info(
					priv->dev,
					"Assigned virtqueue %d to RX queue %d\n",
					i, i / 2);
		} else {
			virtio->tx_virtqs[i / 2].common.vq = vqs[i];
			virtio->tx_virtqs[i / 2].common.index = i;
			if (core->verbose)
				dev_info(
					priv->dev,
					"Assigned virtqueue %d to TX queue %d\n",
					i, i / 2);
		}
	}

	return 0;

error:
	mango_virtio_net_free_vqs(virtio);

	return ret;
}

static int bnic_create_vqs(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_virtio_net_virtqueue **vqs;
	const char **names;
	int ret = -ENOMEM;
	int total_vqs;
	bool *ctx;
	u16 i;

	total_vqs = virtio->queue_pairs * 2;

	vqs = kcalloc(total_vqs, sizeof(*vqs), GFP_KERNEL);
	if (!vqs)
		goto err_vq;

	names = kmalloc_array(total_vqs, sizeof(*names), GFP_KERNEL);
	if (!names)
		goto err_names;

	if (!virtio->big_packets || virtio->mergeable_rx_bufs) {
		ctx = kcalloc(total_vqs, sizeof(*ctx), GFP_KERNEL);
		if (!ctx)
			goto err_ctx;
	} else {
		ctx = NULL;
	}

	for (i = 0; i < virtio->queue_pairs; i++) {
		sprintf(virtio->rx_virtqs[i].common.name, "mango-rx.%u", i);
		sprintf(virtio->tx_virtqs[i].common.name, "mango-tx.%u", i);

		names[i * 2] = virtio->rx_virtqs[i].common.name;
		names[i * 2 + 1] = virtio->tx_virtqs[i].common.name;
		if (ctx)
			ctx[i * 2] = true;
	}

	ret = bnic_vring_create_vqs(priv, total_vqs, vqs, names, ctx, NULL);
	if (ret)
		goto err_find;

	for (i = 0; i < virtio->queue_pairs; i++) {
		virtio->rx_virtqs[i].common.vq = vqs[2 * i];
		virtio->rx_virtqs[i].min_buf_len =
			mango_virtio_net_mergeable_min_buf_len(
				virtio, virtio->rx_virtqs[i].common.vq);
		virtio->tx_virtqs[i].common.vq = vqs[2 * i + 1];
	}

	dev_info(priv->dev, "BNIC's number of virtqueues: %d\n", total_vqs);

err_find:
	kfree(ctx);
err_ctx:
	kfree(names);
err_names:
	kfree(vqs);
err_vq:
	return ret;
}

static int bnic_issue_hw_vq_ids(struct bnic_priv *priv, int queue_num)
{
	int next_hw_vq_id = priv->next_hw_vq_id;

	if (next_hw_vq_id + queue_num > MAX_HW_VQ_IDS) {
		return -ENOSPC;
	}

	priv->next_hw_vq_id += queue_num;

	return next_hw_vq_id;
}

static int bnic_set_hw_vq_ids(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;

	int base_hw_vq_id, i;

	base_hw_vq_id = bnic_issue_hw_vq_ids(priv, virtio->queue_num);
	if (base_hw_vq_id < 0) {
		dev_err(priv->dev,
			"Not enough HW VQ IDs available for %d queues",
			virtio->queue_num);
		return -ENOSPC;
	}

	for (i = 0; i < virtio->queue_pairs; i++) {
		virtio->rx_virtqs[i].common.vq->hw_vq_id =
			base_hw_vq_id + 2 * i;
		virtio->tx_virtqs[i].common.vq->hw_vq_id =
			base_hw_vq_id + 2 * i + 1;
	}

	return 0;
}

static int bnic_set_affinity(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	cpumask_var_t queue_mask;
	cpumask_var_t node_online_mask;
	cpumask_var_t *vector_masks = NULL;
	int i, j, irq;
	int dev_node, node_cpus, base_per_queue, extra_queues;
	int num_vecs = virtio->irq_num_vecs;
	int total_pairs = virtio->queue_pairs;
	int total_queues = total_pairs * 2;

	if (!zalloc_cpumask_var(&queue_mask, GFP_KERNEL))
		return -EINVAL;
	if (!zalloc_cpumask_var(&node_online_mask, GFP_KERNEL)) {
		free_cpumask_var(queue_mask);
		return -EINVAL;
	}

	if (num_vecs > 0) {
		priv->irq_vq_list = kcalloc(
			num_vecs, sizeof(*priv->irq_vq_list), GFP_KERNEL);
		if (!priv->irq_vq_list) {
			free_cpumask_var(node_online_mask);
			free_cpumask_var(queue_mask);
			return -ENOMEM;
		}
		for (i = 0; i < num_vecs; i++)
			INIT_LIST_HEAD(&priv->irq_vq_list[i]);

		vector_masks =
			kcalloc(num_vecs, sizeof(*vector_masks), GFP_KERNEL);
		if (!vector_masks) {
			kfree(priv->irq_vq_list);
			priv->irq_vq_list = NULL;
			free_cpumask_var(node_online_mask);
			free_cpumask_var(queue_mask);
			return -ENOMEM;
		}
		for (i = 0; i < num_vecs; i++) {
			if (!zalloc_cpumask_var(&vector_masks[i], GFP_KERNEL)) {
				while (--i >= 0)
					free_cpumask_var(vector_masks[i]);
				kfree(vector_masks);
				kfree(priv->irq_vq_list);
				priv->irq_vq_list = NULL;
				free_cpumask_var(node_online_mask);
				free_cpumask_var(queue_mask);
				return -ENOMEM;
			}
		}
	}

	dev_node = dev_to_node(virtio->dev);
	if (dev_node < 0)
		dev_node = numa_node_id();
	cpumask_and(node_online_mask, cpumask_of_node(dev_node),
		    cpu_online_mask);
	if (cpumask_empty(node_online_mask))
		cpumask_copy(node_online_mask, cpu_online_mask);

	node_cpus = cpumask_weight(node_online_mask);
	base_per_queue = max(1, node_cpus / max(1, total_queues));
	extra_queues =
		node_cpus >= total_queues ? (node_cpus % total_queues) : 0;

	if (core->verbose) {
		dev_info(
			virtio->dev,
			"Setting affinity: IRQs=%d, Qs=%d, NUMA=%d, NUMA_CPUs=%d, cpus/q=%d(+%d)\n",
			num_vecs, total_queues, dev_node, node_cpus,
			base_per_queue, extra_queues);
	}

	for (i = 0; i < total_pairs; i++) {
		int rx_queue_index = 2 * i;
		int tx_queue_index = rx_queue_index + 1;
		int rx_vector_index, tx_vector_index;
		int rx_base, rx_group_size, tx_base, tx_group_size;

		rx_vector_index = num_vecs > 0 ? i % num_vecs : 0;
		tx_vector_index =
			num_vecs > 0 ? (i + num_vecs / 2) % num_vecs : 0;

		rx_base = rx_queue_index * base_per_queue;
		rx_group_size = base_per_queue +
				(rx_queue_index < extra_queues ? 1 : 0);
		cpumask_clear(queue_mask);
		for (j = 0; j < rx_group_size; j++) {
			int cpu = cpumask_local_spread(rx_base + j, dev_node);
			if (cpu >= 0)
				cpumask_set_cpu(cpu, queue_mask);
		}
		if (num_vecs > 0)
			cpumask_or(vector_masks[rx_vector_index],
				   vector_masks[rx_vector_index], queue_mask);

		virtio->rx_virtqs[i].common.vector_index =
			virtio->irq_vec_start + rx_vector_index;
		list_add_tail(&virtio->rx_virtqs[i].common.irq_node,
			      &priv->irq_vq_list[rx_vector_index]);

		tx_base = tx_queue_index * base_per_queue;
		tx_group_size = base_per_queue +
				(tx_queue_index < extra_queues ? 1 : 0);
		cpumask_clear(queue_mask);
		for (j = 0; j < tx_group_size; j++) {
			int cpu = cpumask_local_spread(tx_base + j, dev_node);
			if (cpu >= 0)
				cpumask_set_cpu(cpu, queue_mask);
		}

		if (num_vecs > 0)
			cpumask_or(vector_masks[tx_vector_index],
				   vector_masks[tx_vector_index], queue_mask);

		virtio->tx_virtqs[i].common.vector_index =
			virtio->irq_vec_start + tx_vector_index;
		list_add_tail(&virtio->tx_virtqs[i].common.irq_node,
			      &priv->irq_vq_list[tx_vector_index]);

		__netif_set_xps_queue(virtio->netdev, cpumask_bits(queue_mask),
				      i, XPS_CPUS);

		if (core->verbose) {
			dev_info(
				virtio->dev,
				"[VQP CONFIG] QP %d: RXq=%d (vec %d), TXq=%d (vec %d), NUMA=%d\n",
				i, rx_queue_index,
				virtio->irq_vec_start + rx_vector_index,
				tx_queue_index,
				virtio->irq_vec_start + tx_vector_index,
				dev_node);
		}
	}

	for (i = 0; i < num_vecs; i++) {
		irq = virtio->irq_vector_map[i];
		if (irq < 0)
			continue;
		mango_compat_irq_set_affinity_and_hint(irq, vector_masks[i]);
		if (core->verbose) {
			dev_info(
				virtio->dev,
				"[IRQ CONFIG] Vector=%d IRQ=%d, NUMA=%d, CPU Mask=%*pbl\n",
				virtio->irq_vec_start + i, irq, dev_node,
				cpumask_pr_args(vector_masks[i]));
		}
	}

	virtio->affinity_hint_set = true;

	for (i = 0; i < num_vecs; i++)
		free_cpumask_var(vector_masks[i]);
	kfree(vector_masks);
	free_cpumask_var(node_online_mask);
	free_cpumask_var(queue_mask);
	return 0;
}

static int bnic_init_vqs(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int ret;

	if (!virtio || !virtio->netdev) {
		pr_err("Invalid virtio priv structure\n");
		return -EINVAL;
	}

	ret = mango_virtio_net_alloc_vqs(virtio);
	if (ret) {
		pr_err("Failed to allocate Virtqueues\n");
		return ret;
	}

	ret = bnic_create_vqs(priv);
	if (ret) {
		pr_err("Failed to create Virtqueues\n");
		goto free_vqs;
	}

	ret = bnic_set_hw_vq_ids(priv);
	if (ret) {
		pr_err("Failed to set hw vq ids to Virtqueues");
		goto free_vqs;
	}

	cpus_read_lock();
	ret = bnic_set_affinity(priv);
	cpus_read_unlock();

	if (ret) {
		pr_err("Failed to set affinity\n");
		goto free_vqs;
	}

	return 0;

free_vqs:
	if (virtio->rx_virtqs)
		mango_virtio_net_free_vqs(virtio);
	return ret;
}

static u32 bnic_get_qdma_cfg(struct bnic_priv *priv, u32 h2c_qid, u32 c2h_qid,
			     u32 prefetch_tag)
{
	const struct bnic_vqe_words *w = bnic_regmap_vqe_words(&priv->regmap);

	return bnic_vqe_field(&w->h2c_qid, h2c_qid) |
	       bnic_vqe_field(&w->c2h_qid, c2h_qid) |
	       bnic_vqe_field(&w->pfch_tag, prefetch_tag);
}

static int bnic_enable_dma(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	struct mango_shell_dma_attach q;
	u32 qdma_cfg, tag;
	int i, ret;

	ret = mango_core_slot_dma_attach(core, MANGO_AUX_NET, 0, &q);
	if (ret < 0) {
		dev_err(priv->dev,
			"Failed to attach the BaseNIC queue pair (%d)", ret);
		return ret;
	}

	tag = mango_shell_dma_tag_field(&q);
	qdma_cfg = bnic_get_qdma_cfg(priv, q.h2c_qid, q.c2h_qid, tag);

	for (i = 0; i < virtio->queue_pairs; ++i) {
		int rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		int tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_QDMA,
					rx_hw_vq_id, qdma_cfg);
		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_QDMA,
					tx_hw_vq_id, qdma_cfg);
	}

	if (core->verbose) {
		dev_info(
			priv->dev,
			"[QUEUE CONFIG] QDMA register of VQ: H2C_QID = %d, C2H_QID = %d, PFETCH_TAG = %u",
			q.h2c_qid, q.c2h_qid, tag);
	}

	return 0;
}

static void bnic_init_settings(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	const struct mango_shell_slot *slot =
		mango_core_slot(priv->core, MANGO_AUX_NET);

	virtio->speed = slot && slot->link_speed_mbps ? slot->link_speed_mbps
						      : SPEED_100000;

	virtio->duplex = DUPLEX_FULL;
	virtio->net_port = PORT_OTHER;
}

static const char *bnic_fallback_mac(struct bnic_priv *priv, u8 *addr)
{
	const char *uuid = dmi_get_system_info(DMI_PRODUCT_UUID);
	struct device *dev = priv->core->dev;
	const char *name = dev ? dev_name(dev) : NULL;
	u32 h[2];

	if (!uuid || !name) {
		eth_random_addr(addr);
		return "random";
	}

	h[0] = jhash(uuid, strlen(uuid), jhash(name, strlen(name), 0));
	h[1] = jhash(uuid, strlen(uuid), h[0]);
	memcpy(addr, h, ETH_ALEN);
	addr[0] &= 0xfe;
	addr[0] |= 0x02;
	return "local";
}

static void bnic_set_macaddr(struct bnic_priv *priv)
{
	struct net_device *netdev = priv->virtio->netdev;
	struct mango_core_dev *core = priv->core;
	const struct net_device_ops *ops = &mango_virtio_net_netdev_ops;
	struct sockaddr saddr = {};
	u8 port[ETH_ALEN];
	const char *kind;
	int err = 0;

	if (mango_core_port_mac_addr(core, port)) {
		memcpy(saddr.sa_data, port, ETH_ALEN);
		err = ops->ndo_set_mac_address(netdev, &saddr);
		if (!err)
			return;
	}

	kind = bnic_fallback_mac(priv, (u8 *)saddr.sa_data);
	if (err)
		dev_warn(core->dev,
			 "port MAC %pM rejected (%d), using %s %pM\n", port,
			 err, kind, saddr.sa_data);
	else
		dev_warn(core->dev, "no card MAC, using %s %pM\n", kind,
			 saddr.sa_data);
	ops->ndo_set_mac_address(netdev, &saddr);
	netdev->addr_assign_type = NET_ADDR_SET;
}

static void bnic_set_vring_addresses(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	int i, rx_vq_index, tx_vq_index, rx_hw_vq_id, tx_hw_vq_id;
	u64 desc_addr;
	int desc_lo, desc_hi;

	for (i = 0; i < virtio->queue_pairs; i++) {
		rx_vq_index = 2 * i;
		tx_vq_index = 2 * i + 1;
		rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		desc_addr = virtio->vring_info[rx_vq_index].desc;
		desc_lo = (int)(desc_addr & 0xFFFFFFFF);
		desc_hi = (int)((desc_addr >> 32) & 0xFFFFFFFF);

		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_LOW, rx_hw_vq_id,
					desc_lo);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_HIGH,
					rx_hw_vq_id, desc_hi);

		if (core->verbose) {
			dev_info(
				priv->dev,
				"[QUEUE CONFIG] RX[%d]: DESC addr=0x%llx, LO=0x%x, HI=0x%x",
				rx_vq_index, desc_addr, desc_lo, desc_hi);
		}

		desc_addr = virtio->vring_info[tx_vq_index].desc;
		desc_lo = (int)(desc_addr & 0xFFFFFFFF);
		desc_hi = (int)((desc_addr >> 32) & 0xFFFFFFFF);

		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_LOW, tx_hw_vq_id,
					desc_lo);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_HIGH,
					tx_hw_vq_id, desc_hi);

		if (core->verbose) {
			dev_info(
				priv->dev,
				"[QUEUE CONFIG] TX[%d]: DESC addr=0x%llx, LO=0x%x, HI=0x%x",
				tx_vq_index, desc_addr, desc_lo, desc_hi);
		}
	}

	if (core->verbose) {
		dev_info(
			priv->dev,
			"VRING DESC addresses successfully set in RX-TX alternating order");
	}
}

static void bnic_set_cycles_per_usec(struct bnic_priv *priv)
{
	const struct mango_shell_slot *slot =
		mango_core_slot(priv->core, MANGO_AUX_NET);
	u32 cycles = slot ? slot->clock_hz / 1000000 : 0;

	if (cycles)
		bnic_regmap_write(&priv->regmap, BNIC_REG_CYCLES_PER_USEC,
				  cycles);
}

static void bnic_set_shell_info(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	const struct mango_shell_slot *slot =
		mango_core_slot(core, MANGO_AUX_NET);
	const struct bnic_vqe_words *w = bnic_regmap_vqe_words(&priv->regmap);
	u32 flow_id = 0, func_id = 0, word;
	int i;

	if (slot)
		func_id = slot->route.func_id;
	word = bnic_vqe_field(&w->flow_id, flow_id) |
	       bnic_vqe_field(&w->func_id, func_id);

	for (i = 0; i < virtio->queue_pairs; ++i) {
		int rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		int tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_SHELL,
					rx_hw_vq_id, word);
		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_SHELL,
					tx_hw_vq_id, word);
	}

	if (core->verbose) {
		dev_info(
			priv->dev,
			"[SHELL CONFIG] flow_id=0x%x func_id=0x%x (word 0x%08x)",
			flow_id, func_id, word);
	}
}

static void bnic_hw_queue_init(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	int i;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		int rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		int tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_SIZE,
					rx_hw_vq_id, BNIC_VIRTQUEUE_SIZE);

		if (core->verbose) {
			dev_info(
				priv->dev,
				"[QUEUE CONFIG] Set queue size of VQ[%d] to %d",
				rx_hw_vq_id, BNIC_VIRTQUEUE_SIZE);
		}

		bnic_regmap_write_index(&priv->regmap, BNIC_REG_VQE_SIZE,
					tx_hw_vq_id, BNIC_VIRTQUEUE_SIZE);

		if (core->verbose) {
			dev_info(
				priv->dev,
				"[QUEUE CONFIG] Set queue size of VQ[%d] to %d",
				tx_hw_vq_id, BNIC_VIRTQUEUE_SIZE);
		}

		virtio->tx_virtqs[i].common.enable = 1;
		virtio->rx_virtqs[i].common.enable = 1;
	}
}

static int bnic_set_devlink(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_virtio_net_port *port;
	int ret = 0;

	BUG_ON(!virtio);

	port = mango_virtio_net_nic_devlink_alloc(virtio->devlink_dev);
	if (!port) {
		pr_err("Failed to allocate devlink\n");
		return -ENOMEM;
	}

	port->devlink = priv_to_devlink(port);
	port->dev = virtio->devlink_dev;
	port->priv = virtio;
	if (!priv->port && virtio->core && mango_core_use_pcie(virtio->core))
		port->port_num = mango_core_get_func_id(virtio->core);
	else
		port->port_num = priv->hw_port;

	virtio->port = port;

	dev_dbg(priv->dev, "PF: netdev=%s, port=%p, virtio=%p, devlink=%p",
		virtio->netdev->name, port, virtio, port->devlink);

	ret = mango_virtio_net_devlink_register(port, virtio->netdev);
	if (ret)
		goto free_devlink;

	return 0;

free_devlink:
	mango_virtio_net_devlink_free(port);
	return ret;
}

static int bnic_wait_for_rx_idle(struct bnic_priv *priv,
				 unsigned int timeout_us)
{
	return bnic_regmap_poll(&priv->regmap, BNIC_REG_RX_PKT_DROP_STATUS, 1,
				1, timeout_us);
}

#define BNIC_UNLOAD_TX_STALL_US (200 * 1000)
#define BNIC_UNLOAD_TX_MAX_US (10 * 1000 * 1000)

static bool bnic_tx_all_idle(void *ctx)
{
	struct bnic_priv *priv = ctx;
	struct mango_virtio_net_priv *const virtio = priv->virtio;
	int i;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		struct mango_virtio_net_vring_virtqueue *const vvq =
			to_mango_virtio_net_vvq(virtio->tx_virtqs[i].common.vq);

		if (vvq->packed.next_avail_idx !=
		    (vvq->last_used_idx &
		     ~(-(1 << VRING_PACKED_EVENT_F_WRAP_CTR))))
			return false;
	}
	return true;
}

static u32 bnic_tx_used_sum(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *const virtio = priv->virtio;
	u32 sum = 0;
	int i;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		struct mango_virtio_net_vring_virtqueue *vvq =
			to_mango_virtio_net_vvq(virtio->tx_virtqs[i].common.vq);

		sum += READ_ONCE(vvq->last_used_idx);
	}
	return sum;
}

struct bnic_tx_drain {
	struct bnic_priv *priv;
	ktime_t last_progress;
	u32 used_sum;
	bool stalled;
};

static void bnic_tx_reap_no_napi(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *const virtio = priv->virtio;
	int i;

	if (!virtio->netdev || mango_core_failed(priv->core))
		return;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		struct mango_virtio_net_tx_virtqueue *txq =
			&virtio->tx_virtqs[i];
		struct netdev_queue *net_txq;

		if (txq->common.napi.weight)
			continue;
		net_txq = netdev_get_tx_queue(
			virtio->netdev, bnic_virtio_vq2txq(txq->common.vq));
		__netif_tx_lock_bh(net_txq);
		mango_virtio_net_free_old_tx_skbs(txq, false);
		__netif_tx_unlock_bh(net_txq);
	}
}

static bool bnic_tx_drained_or_stalled(void *ctx)
{
	struct bnic_tx_drain *d = ctx;
	u32 used_sum;

	bnic_tx_reap_no_napi(d->priv);

	if (bnic_tx_all_idle(d->priv))
		return true;

	used_sum = bnic_tx_used_sum(d->priv);
	if (used_sum != d->used_sum) {
		d->used_sum = used_sum;
		d->last_progress = ktime_get();
		return false;
	}

	d->stalled = ktime_us_delta(ktime_get(), d->last_progress) >
		     BNIC_UNLOAD_TX_STALL_US;
	return d->stalled;
}

static int bnic_wait_for_tx_drain(struct bnic_priv *priv)
{
	struct bnic_tx_drain d = {
		.priv = priv,
		.last_progress = ktime_get(),
		.used_sum = bnic_tx_used_sum(priv),
	};
	int rc;

	rc = mango_poll_until(priv->core, bnic_tx_drained_or_stalled, &d,
			      BNIC_UNLOAD_TX_MAX_US);
	if (!rc && d.stalled)
		rc = -ETIMEDOUT;
	return rc;
}

#define BNIC_IDLE_TIMEOUT_US (5 * 1000)

static void bnic_wait_for_idle_on_load(struct bnic_priv *priv)
{
	int rc;

	bnic_regmap_write(&priv->regmap, BNIC_REG_RX_PKT_DROP_CTRL, 1);

	rc = bnic_wait_for_rx_idle(priv, BNIC_IDLE_TIMEOUT_US);
	if (rc) {
		dev_err(priv->dev,
			"RX not idle on load (%d): RX_PKT_DROP_STATUS did not assert",
			rc);
		return;
	}

	dev_dbg(priv->dev, "Device is now idle (RX paths confirmed)");
}

static int bnic_wait_for_idle_on_unload(struct bnic_priv *priv)
{
	int rc;

	bnic_regmap_write(&priv->regmap, BNIC_REG_RX_PKT_DROP_CTRL, 1);

	rc = bnic_wait_for_rx_idle(priv, BNIC_IDLE_TIMEOUT_US);
	if (rc) {
		dev_err(priv->dev,
			"RX not idle on unload (%d): RX_PKT_DROP_STATUS did not assert",
			rc);
		return rc;
	}

	rc = bnic_wait_for_tx_drain(priv);
	if (rc) {
		dev_err(priv->dev,
			"TX not idle on unload (%d): a TX queue stayed busy",
			rc);
		return rc;
	}

	dev_dbg(priv->dev, "Device is now idle (RX and TX paths confirmed)");
	return 0;
}

static void bnic_forget_ip_address(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;

	if (!virtio)
		return;

	virtio->ipaddr = 0;
	virtio->submask = 0;
}

static int bnic_hw_reset(struct bnic_priv *priv)
{
	const struct mango_shell_slot *slot =
		mango_core_slot(priv->core, MANGO_AUX_NET);

	if (!slot || !slot->owns_reset)
		return 0;

	bnic_forget_ip_address(priv);

	return mango_core_reset_hw(priv->core, MANGO_AUX_NET);
}

static void bnic_disable_dma(struct bnic_priv *priv);

static int bnic_open_nic_device(struct bnic_priv *priv,
				mango_virtio_net_config_t *config)
{
	struct mango_core_dev *core = priv->core;
	struct mango_virtio_net_priv *virtio;
	bool use_tso, use_mrg, use_hdr;
	bool use_tx_csum, use_rx_csum;
	int i, ret;

	virtio = mango_virtio_net_alloc_netdev(config);
	if (virtio == NULL) {
		dev_err(core->dev, "Failed to alloc bnic virtio priv");
		return -ENOMEM;
	}

	if (!mango_core_slot_irq_range(core, MANGO_AUX_NET,
				       &virtio->irq_vec_start,
				       &virtio->irq_num_vecs)) {
		dev_err(core->dev,
			"Failed to get the IRQ range of BNIC device");
		free_netdev(virtio->netdev);
		return -EINVAL;
	}

	if (virtio->irq_num_vecs >= priv->max_virtqueue_pairs)
		virtio->irq_num_vecs = priv->max_virtqueue_pairs;

	virtio->irq_vec_end = virtio->irq_vec_start + virtio->irq_num_vecs;

	dev_info(core->dev, "BNIC's number of interrupts: %u",
		 virtio->irq_num_vecs);

	for (i = 0; i < virtio->irq_num_vecs; i++)
		virtio->irq_vector_map[i] = mango_core_get_irq(
			priv->core, virtio->irq_vec_start + i);

	use_tso = priv->conf_dev.tso_enable & priv->conf_drv.tso_enable;
	use_mrg = priv->conf_dev.mrg_rxbuf & priv->conf_drv.mrg_rxbuf;
	use_hdr = use_tso || use_mrg;

	use_tx_csum = priv->conf_dev.tx_checksum & priv->conf_drv.tx_checksum;
	use_rx_csum = priv->conf_dev.rx_checksum & priv->conf_drv.rx_checksum;

	virtio->enable_gso_by_default = use_tso;
	virtio->enable_tx_csum_by_default = use_tx_csum || use_tso;
	virtio->enable_rx_csum_by_default = use_rx_csum;
	virtio->tx_csum_ipv4_only = true;
	virtio->user_data = priv;
	virtio->report_fatal = bnic_virtio_report_fatal;

	priv->virtio = virtio;

	bnic_wait_for_idle_on_load(priv);

	ret = bnic_hw_reset(priv);
	if (ret) {
		pr_err("BaseNIC reset through the shell failed (%d)\n", ret);
		goto free_netdev;
	}

	ret = bnic_set_hw_info(priv);
	if (ret) {
		pr_err("Failed to init bnic virtio net device");
		goto free_netdev;
	}

	ret = bnic_init_vqs(priv);
	if (ret) {
		pr_err("Failed to initialize Virtqueues and NAPI\n");
		goto free_netdev;
	}

	if (virtio->features & ((1ULL << VIRTIO_NET_F_GUEST_TSO4) |
				(1ULL << VIRTIO_NET_F_GUEST_TSO6) |
				(1ULL << VIRTIO_NET_F_GUEST_ECN) |
				(1ULL << VIRTIO_NET_F_GUEST_UFO)))
		virtio->big_packets = true;

	virtio->mergeable_rx_bufs =
		(virtio->features & (1ULL << VIRTIO_NET_F_MRG_RXBUF));
	if (use_hdr) {
		virtio->hdr_len =
			(virtio->features & ((1ULL << VIRTIO_NET_F_MRG_RXBUF) |
					     (1ULL << VIRTIO_F_VERSION_1)))
				? sizeof(struct virtio_net_hdr_mrg_rxbuf)
				: sizeof(struct virtio_net_hdr);
		virtio->any_header_sg =
			(virtio->features & ((1ULL << VIRTIO_F_ANY_LAYOUT) |
					     (1ULL << VIRTIO_F_VERSION_1)));
	} else {
		virtio->hdr_len = 0;
		virtio->any_header_sg = false;
	}

	virtio->rx_hdr_len = virtio->hdr_len;

	if (virtio->any_header_sg)
		virtio->netdev->needed_headroom = virtio->hdr_len;

	virtio->netdev->min_mtu = ETH_ZLEN - ETH_HLEN;
	if (priv->max_mtu == VIRTIO_NET_JUMBO_MTU)
		virtio->netdev->max_mtu = VIRTIO_NET_JUMBO_MTU;
	else
		virtio->netdev->max_mtu = priv->max_mtu - ETH_HLEN;

	ret = bnic_enable_dma(priv);
	if (ret) {
		pr_err("Failed to enable DMA");
		goto free_virtqueue;
	}

	bnic_hw_queue_init(priv);
	bnic_set_vring_addresses(priv);
	bnic_set_shell_info(priv);
	bnic_set_cycles_per_usec(priv);

	bnic_coalesce_apply_initial(priv);

	ret = netif_set_real_num_tx_queues(virtio->netdev, virtio->queue_pairs);
	if (ret) {
		pr_err("Failed to allocate tx queues(max tx queue is %u but tried %u)",
		       virtio->netdev->num_tx_queues, virtio->queue_pairs);
		goto disable_dma;
	}
	ret = netif_set_real_num_rx_queues(virtio->netdev, virtio->queue_pairs);
	if (ret) {
		pr_err("Failed to allocate rx queues(max rx queue is %u but tried %u)",
		       virtio->netdev->num_rx_queues, virtio->queue_pairs);
		goto disable_dma;
	}

	bnic_init_settings(priv);

	ret = bnic_set_devlink(priv);
	if (ret) {
		pr_err("Failed to set devlink\n");
		goto disable_dma;
	}

	mango_virtio_net_setup_offload_features(virtio);
	bnic_set_macaddr(priv);
	rtnl_lock();

	ret = register_netdevice(virtio->netdev);
	if (ret) {
		pr_debug("Failed to register net device\n");
		rtnl_unlock();
		goto free_devlink;
	}
	if (priv->port) {
		ret = priv->port->ops->claim_control(priv->port,
						     virtio->netdev);
		if (ret)
			dev_warn(
				priv->dev,
				"hw_port %u: port settings held elsewhere (%d)",
				priv->hw_port, ret);
		priv->claimed = !ret;
	}
	rtnl_unlock();

	return 0;

free_devlink:
	mango_virtio_net_devlink_unregister(virtio->port);
	mango_virtio_net_devlink_free(virtio->port);

disable_dma:
	bnic_disable_dma(priv);

free_virtqueue:
	cancel_delayed_work_sync(&virtio->refill);
	mango_virtio_net_free_vqs(virtio);

free_netdev:
	kfree(priv->irq_vq_list);
	priv->irq_vq_list = NULL;
	netdev_reset_tc(virtio->netdev);
	free_netdev(virtio->netdev);
	priv->virtio = NULL;
	return ret;
}

static void bnic_disable_dma(struct bnic_priv *priv)
{
	mango_core_slot_dma_detach(priv->core, MANGO_AUX_NET, 0);
}

static void bnic_hw_queue_disable(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_core_dev *core = priv->core;
	int i;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		int rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		int tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_LOW, tx_hw_vq_id,
					0);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_HIGH,
					tx_hw_vq_id, 0);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_LOW, rx_hw_vq_id,
					0);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_DESC_ADDR_HIGH,
					rx_hw_vq_id, 0);

		if (core->verbose) {
			dev_info(priv->dev, "[QUEUE CONFIG] Disabled VQ[%d]",
				 tx_hw_vq_id);
			dev_info(priv->dev, "[QUEUE CONFIG] Disabled VQ[%d]",
				 rx_hw_vq_id);
		}
	}

	usleep_range(1000, 2000);
}

static void bnic_hw_queue_clear(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int i;

	for (i = 0; i < virtio->queue_pairs; i++) {
		virtio->tx_virtqs[i].common.enable = 0;
		virtio->rx_virtqs[i].common.enable = 0;
	}
}

static void bnic_datapath_free(void *p)
{
	struct mango_virtio_net_priv *virtio = p;

	mango_virtio_net_remove_vq_common(virtio);
	if (virtio->netdev)
		free_netdev(virtio->netdev);
}

static void bnic_close_nic_device(struct bnic_priv *priv,
				  struct mango_res *pool, bool not_idle)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	bool dma_unsafe = not_idle || mango_res_pool_dma_unsafe(pool);

	if (priv->claimed) {
		priv->port->ops->release_control(priv->port, virtio->netdev);
		priv->claimed = false;
	}
	if (virtio->netdev)
		unregister_netdev(virtio->netdev);

	mango_virtio_net_devlink_unregister(virtio->port);
	mango_virtio_net_devlink_free(virtio->port);

	if (!dma_unsafe)
		bnic_hw_queue_disable(priv);
	if (bnic_hw_reset(priv))
		pr_warn("BaseNIC reset through the shell at close failed; the next bind resets it\n");

	bnic_disable_dma(priv);
	bnic_hw_queue_clear(priv);

	if (!dma_unsafe)
		mango_virtio_net_remove_vq_common(virtio);

	kfree(priv->irq_vq_list);

	if (dma_unsafe) {
		if (!mango_res_dma_quarantine_ptr(
			    pool, virtio, bnic_datapath_free, "bnic-datapath"))
			dev_err(priv->dev,
				"BNIC: could not quarantine datapath -- leaking it to avoid a DMA-after-free\n");
	} else if (virtio->netdev) {
		free_netdev(virtio->netdev);
		priv->virtio = NULL;
	}
}

static irqreturn_t bnic_vq_intr_handler(int index, void *data)
{
	struct bnic_priv *priv = data;
	struct mango_virtio_net_priv *virtio;
	struct mango_virtio_net_queue *common;
	struct mango_virtio_net_virtqueue *vq;
	struct napi_struct *napi;
	bool handled = false;
	int vidx;

	BUG_ON(!priv);

	virtio = priv->virtio;
	if (unlikely(!virtio))
		return IRQ_NONE;
	vidx = index - virtio->irq_vec_start;

	if (unlikely(vidx < 0 || vidx >= virtio->irq_num_vecs)) {
		dev_err(priv->dev, "Unsupported vector idx %d", vidx);
		return IRQ_NONE;
	}

	list_for_each_entry (common, &priv->irq_vq_list[vidx], irq_node) {
		if (common->index % 2 == 0) {
			vq = common->vq;
			if (vq && mango_virtio_net_virtqueue_more_used(vq)) {
				mango_virtio_net_napi_schedule(&common->napi,
							       vq);
				handled = true;
			}
			continue;
		}

		vq = common->vq;
		if (vq && mango_virtio_net_virtqueue_more_used(vq)) {
			mango_virtio_net_virtqueue_disable_cb(vq);
			napi = &common->napi;
			if (napi->weight)
				mango_virtio_net_napi_schedule(napi, vq);
			else
				netif_wake_subqueue(virtio->netdev,
						    bnic_virtio_vq2txq(vq));
			handled = true;
		}
	}

	return handled ? IRQ_HANDLED : IRQ_NONE;
}

static void bnic_enable_interrupt(struct bnic_priv *priv)
{
	struct mango_core_dev *core = priv->core;
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int i, rx_hw_vq_id, tx_hw_vq_id;

	for (i = virtio->irq_vec_start; i < virtio->irq_vec_end; i++)
		mango_core_set_intr_handler(core, i, bnic_vq_intr_handler,
					    priv);

	for (i = 0; i < virtio->queue_pairs; ++i) {
		rx_hw_vq_id = BNIC_RX_HW_VQ_ID(virtio, i);
		tx_hw_vq_id = BNIC_TX_HW_VQ_ID(virtio, i);

		bnic_regmap_write_index(
			&priv->regmap, BNIC_REG_VQE_MSIX_VECTOR, rx_hw_vq_id,
			virtio->rx_virtqs[i].common.vector_index);

		if (core->verbose) {
			dev_info(priv->dev,
				 "Assigned MSI-X vector %u to RX queue #%d",
				 virtio->rx_virtqs[i].common.vector_index, i);
		}

		bnic_regmap_write_index(
			&priv->regmap, BNIC_REG_VQE_MSIX_VECTOR, tx_hw_vq_id,
			virtio->tx_virtqs[i].common.vector_index);

		if (core->verbose) {
			dev_info(priv->dev,
				 "Assigned MSI-X vector %u to TX queue #%d",
				 virtio->tx_virtqs[i].common.vector_index, i);
		}
	}
}

static void bnic_disable_interrupt(struct bnic_priv *priv)
{
	struct mango_core_dev *core = priv->core;
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int i;

	for (i = virtio->irq_vec_start; i < virtio->irq_vec_end; i++)
		mango_core_unregister_intr_handler(core, i,
						   bnic_vq_intr_handler, priv);
}

static void bnic_clear_affinity(struct bnic_priv *priv)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int i;

	if (!virtio->affinity_hint_set)
		return;

	for (i = 0; i < virtio->irq_num_vecs; i++) {
		int irq = virtio->irq_vector_map[i];

		if (irq >= 0)
			mango_compat_irq_update_affinity_hint(irq, NULL);
	}
	virtio->affinity_hint_set = false;
}

static void bnic_irq_quiesce(void *ptr)
{
	struct bnic_priv *priv = ptr;

	bnic_disable_interrupt(priv);
	bnic_clear_affinity(priv);
}

static const struct mango_res_ops bnic_irq_ops = {
	.quiesce = bnic_irq_quiesce,
};

static int bnic_netdev_notify(struct notifier_block *nb, unsigned long event,
			      void *arg)
{
	struct bnic_priv *priv = container_of(nb, struct bnic_priv, netdev_nb);
	struct net_device *netdev = netdev_notifier_info_to_dev(arg);

	if (!priv->virtio || priv->virtio->netdev != netdev || priv->mac_logged)
		return NOTIFY_DONE;

	switch (event) {
	case NETDEV_REGISTER:
		if (netdev->name_assign_type == NET_NAME_ENUM ||
		    netdev->name_assign_type == NET_NAME_UNKNOWN)
			return NOTIFY_DONE;
		break;
	case NETDEV_CHANGENAME:
	case NETDEV_UP:
		break;
	default:
		return NOTIFY_DONE;
	}

	netdev_info(netdev, "MAC address %pM\n", netdev->dev_addr);
	priv->mac_logged = true;
	return NOTIFY_OK;
}

static int bnic_inetaddr_notify(struct notifier_block *nb, unsigned long event,
				void *arg)
{
	struct bnic_priv *priv =
		container_of(nb, struct bnic_priv, inetaddr_nb);
	struct mango_virtio_net_priv *virtio;
	struct in_ifaddr *ifa = (struct in_ifaddr *)arg;
	struct net_device *netdev = ifa->ifa_dev ? ifa->ifa_dev->dev : NULL;

	if (!priv || !priv->virtio)
		return NOTIFY_DONE;

	virtio = priv->virtio;
	if (virtio->netdev != netdev)
		return NOTIFY_DONE;

	switch (event) {
	case NETDEV_UP:
		if (virtio->ipaddr != ifa->ifa_address) {
			netdev_info(netdev, "Set IP address to %pI4",
				    &ifa->ifa_address);
			mango_virtio_net_notify_ip_address(virtio,
							   ifa->ifa_address);
			virtio->ipaddr = ifa->ifa_address;
		}
		if (virtio->submask != ifa->ifa_mask) {
			netdev_info(netdev, "Set subnet mask to %pI4",
				    &ifa->ifa_mask);
			mango_virtio_net_notify_subnet_mask(virtio,
							    ifa->ifa_mask);
			virtio->submask = ifa->ifa_mask;
		}
		return NOTIFY_OK;
	case NETDEV_DOWN:
		if (virtio->ipaddr == ifa->ifa_address)
			virtio->ipaddr = 0;
		if (virtio->submask == ifa->ifa_mask)
			virtio->submask = 0;
		return NOTIFY_OK;
	default:
		return NOTIFY_DONE;
	}
}

static void bnic_init_driver_config(struct bnic_priv *priv)
{
	priv->conf_drv.tso_enable = 1;
	priv->conf_drv.rss_enable = 0;
	priv->conf_drv.mrg_rxbuf = 1;
	priv->conf_drv.tx_checksum = 1;
	priv->conf_drv.rx_checksum = 1;

	bnic_regmap_write(&priv->regmap, BNIC_REG_DRIVER_CONFIG,
			  priv->conf_drv.raw & BNIC_DRIVER_CONFIG_HW_MASK);
}

static void bnic_init_from_regmap(struct bnic_priv *priv)
{
	struct device *dev = priv->dev;
	struct bnic_regmap *regmap = &priv->regmap;

	bnic_init_driver_config(priv);

	priv->version = regmap->version;
	priv->feature.raw = bnic_regmap_read(regmap, BNIC_REG_FEATURE_MAP);
	priv->conf_dev.raw = bnic_regmap_read(regmap, BNIC_REG_DEVICE_CONFIG);
	priv->max_virtqueue_pairs =
		bnic_regmap_read(regmap, BNIC_REG_MAX_VIRTQUEUE_PAIRS);
	priv->max_mtu = bnic_regmap_read(regmap, BNIC_REG_MAX_MTU);

	dev_info(dev, "- VERSION: v%d.%d.%d", BNIC_VERSION_MAJOR(priv->version),
		 BNIC_VERSION_MINOR(priv->version),
		 BNIC_VERSION_PATCH(priv->version));
	dev_info(dev, "- FEATURE_MAP: 0x%x", priv->feature.raw);
	dev_info(dev, "- DEVICE_CONFIG: 0x%x", priv->conf_dev.raw);
	dev_info(dev, "  - TSO_ENABLE (%u) RSS_ENABLE (%u) MRG_RXBUF (%u)\n",
		 priv->conf_dev.tso_enable, priv->conf_dev.rss_enable,
		 priv->conf_dev.mrg_rxbuf);
	dev_info(dev, "  - TX_CHECKSUM (%u) RX_CHECKSUM (%u)\n",
		 priv->conf_dev.tx_checksum, priv->conf_dev.rx_checksum);
	dev_info(dev, "- DRIVER_CONFIG: 0x%x", priv->conf_drv.raw);
	dev_info(dev, "  - TSO_ENABLE (%u) RSS_ENABLE (%u) MRG_RXBUF (%u)\n",
		 priv->conf_drv.tso_enable, priv->conf_drv.rss_enable,
		 priv->conf_drv.mrg_rxbuf);
	dev_info(dev, "  - TX_CHECKSUM (%u) RX_CHECKSUM (%u)\n",
		 priv->conf_drv.tx_checksum, priv->conf_drv.rx_checksum);
	dev_info(dev, "- MAX_VIRTQUEUE_PAIRS: %u", priv->max_virtqueue_pairs);
	dev_info(dev, "- MTU: %u", priv->max_mtu);

	priv->func_id = mango_core_get_func_id(priv->core);
	priv->hw_port = mango_core_get_hw_port(priv->core);
}

static bool bnic_rss_is_enabled(struct mango_virtio_net_priv *virtio)
{
	struct bnic_priv *priv = virtio->user_data;

	return priv->conf_dev.rss_enable;
}

static u32 bnic_rss_get_indir_size(struct mango_virtio_net_priv *virtio)
{
	(void)virtio;
	return BNIC_RSS_INDIR_SIZE;
}

static u32 bnic_rss_get_key_size(struct mango_virtio_net_priv *virtio)
{
	(void)virtio;
	return BNIC_RSS_KEY_SIZE;
}

static int bnic_rss_get_indir(struct mango_virtio_net_priv *virtio, u32 *out,
			      u32 count)
{
	struct bnic_priv *priv = virtio->user_data;
	u32 i;

	if (count != BNIC_RSS_INDIR_SIZE)
		return -EINVAL;

	for (i = 0; i < BNIC_RSS_INDIR_SIZE; i++) {
		u32 entry = bnic_regmap_read_rss_indir(&priv->regmap, i);
		u32 rxring_idx = (entry & 0xffff) / 2;

		if (rxring_idx >= virtio->queue_pairs) {
			WARN_ONCE(
				1,
				"bnic: RSS indir entry %u VQID=0x%x out of range (queue_pairs=%u); clamping to 0\n",
				i, entry & 0xffff, virtio->queue_pairs);
			rxring_idx = 0;
		}
		out[i] = rxring_idx;
	}
	return 0;
}

static int bnic_rss_get_key(struct mango_virtio_net_priv *virtio, u8 *out,
			    u32 count)
{
	struct bnic_priv *priv = virtio->user_data;
	u32 i;

	if (count != BNIC_RSS_KEY_SIZE)
		return -EINVAL;

	for (i = 0; i < BNIC_RSS_KEY_SIZE / 4; i++) {
		u32 w = bnic_regmap_read_rss_key_word(&priv->regmap, i);

		put_unaligned_be32(w, &out[BNIC_RSS_KEY_SIZE - 4 * (i + 1)]);
	}
	return 0;
}

static struct mango_virtio_net_rss_ops bnic_rss_ops = {
	.is_enabled = bnic_rss_is_enabled,
	.get_indir_size = bnic_rss_get_indir_size,
	.get_key_size = bnic_rss_get_key_size,
	.get_indir = bnic_rss_get_indir,
	.get_key = bnic_rss_get_key,
};

static uint coalesce_rx_usecs = 32;
static uint coalesce_rx_frames = 0;
static uint coalesce_tx_usecs = 128;
static uint coalesce_tx_frames = 32;
module_param_named(coalesce_rx_usecs, coalesce_rx_usecs, uint, 0444);
MODULE_PARM_DESC(
	coalesce_rx_usecs,
	"Boot default for ethtool rx-usecs (0-200); 0 = dimension disabled");
module_param_named(coalesce_rx_frames, coalesce_rx_frames, uint, 0444);
MODULE_PARM_DESC(
	coalesce_rx_frames,
	"Boot default for ethtool rx-frames (0-128); 0 = dimension disabled");
module_param_named(coalesce_tx_usecs, coalesce_tx_usecs, uint, 0444);
MODULE_PARM_DESC(
	coalesce_tx_usecs,
	"Boot default for ethtool tx-usecs (0-200); 0 = dimension disabled");
module_param_named(coalesce_tx_frames, coalesce_tx_frames, uint, 0444);
MODULE_PARM_DESC(
	coalesce_tx_frames,
	"Boot default for ethtool tx-frames (0-128); 0 = dimension disabled");

static void bnic_coalesce_apply_direction(struct bnic_priv *priv, bool is_rx,
					  u32 usecs, u32 frames)
{
	struct mango_virtio_net_priv *virtio = priv->virtio;
	int i;

	for (i = 0; i < virtio->queue_pairs; ++i) {
		int hw_vq_id = is_rx ? BNIC_RX_HW_VQ_ID(virtio, i)
				     : BNIC_TX_HW_VQ_ID(virtio, i);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_IRQ_MAX_USECS, hw_vq_id,
					usecs);
		bnic_regmap_write_index(&priv->regmap,
					BNIC_REG_VQE_IRQ_MAX_PKTS, hw_vq_id,
					frames);
	}
}

static void bnic_coalesce_apply_initial(struct bnic_priv *priv)
{
	priv->coalesce.rx_usecs =
		min_t(u32, coalesce_rx_usecs, BNIC_COALESCE_USECS_MAX);
	priv->coalesce.rx_frames =
		min_t(u32, coalesce_rx_frames, BNIC_COALESCE_FRAMES_MAX);
	priv->coalesce.tx_usecs =
		min_t(u32, coalesce_tx_usecs, BNIC_COALESCE_USECS_MAX);
	priv->coalesce.tx_frames =
		min_t(u32, coalesce_tx_frames, BNIC_COALESCE_FRAMES_MAX);

	bnic_coalesce_apply_direction(priv, true, priv->coalesce.rx_usecs,
				      priv->coalesce.rx_frames);
	bnic_coalesce_apply_direction(priv, false, priv->coalesce.tx_usecs,
				      priv->coalesce.tx_frames);
}

static int bnic_coalesce_get(struct mango_virtio_net_priv *virtio,
			     struct ethtool_coalesce *ec)
{
	struct bnic_priv *priv = virtio->user_data;

	ec->rx_coalesce_usecs = priv->coalesce.rx_usecs;
	ec->rx_max_coalesced_frames = priv->coalesce.rx_frames;
	ec->tx_coalesce_usecs = priv->coalesce.tx_usecs;
	ec->tx_max_coalesced_frames = priv->coalesce.tx_frames;
	return 0;
}

static int bnic_coalesce_set(struct mango_virtio_net_priv *virtio,
			     const struct ethtool_coalesce *ec)
{
	struct bnic_priv *priv = virtio->user_data;

	if (ec->rx_coalesce_usecs > BNIC_COALESCE_USECS_MAX ||
	    ec->tx_coalesce_usecs > BNIC_COALESCE_USECS_MAX ||
	    ec->rx_max_coalesced_frames > BNIC_COALESCE_FRAMES_MAX ||
	    ec->tx_max_coalesced_frames > BNIC_COALESCE_FRAMES_MAX)
		return -EINVAL;

	priv->coalesce.rx_usecs = ec->rx_coalesce_usecs;
	priv->coalesce.rx_frames = ec->rx_max_coalesced_frames;
	priv->coalesce.tx_usecs = ec->tx_coalesce_usecs;
	priv->coalesce.tx_frames = ec->tx_max_coalesced_frames;

	bnic_coalesce_apply_direction(priv, true, priv->coalesce.rx_usecs,
				      priv->coalesce.rx_frames);
	bnic_coalesce_apply_direction(priv, false, priv->coalesce.tx_usecs,
				      priv->coalesce.tx_frames);
	return 0;
}

static struct mango_virtio_net_coalesce_ops bnic_coalesce_ops = {
	.get = bnic_coalesce_get,
	.set = bnic_coalesce_set,
};

struct mango_virtio_net_dev_specific_ops bnic_virtio_ops = {
	.notify_hw = bnic_virtio_notify_hw,
	.vq2rxq = bnic_virtio_vq2rxq,
	.vq2txq = bnic_virtio_vq2txq,
	.select_queue = bnic_virtio_select_queue,
	.rss_ops = &bnic_rss_ops,
	.coalesce_ops = &bnic_coalesce_ops,
};

int bnic_open_device(struct mango_net_dev *net)
{
	struct mango_core_dev *core = net->core;
	mango_virtio_net_config_t config = { 0 };
	struct bnic_priv *priv;
	int err;

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->core = core;
	priv->dev = core->dev;

	err = bnic_regmap_init(core, &priv->regmap);
	if (err) {
		kfree(priv);
		return err;
	}

	bnic_init_from_regmap(priv);

	priv->port = mango_mgmt_port_get(mango_core_get_mgmt_addr(core),
					 priv->hw_port);
	if (IS_ERR(priv->port)) {
		dev_info(
			core->dev,
			"hw_port %u: no management port (%ld), host counters only",
			priv->hw_port, PTR_ERR(priv->port));
		priv->port = NULL;
	}

	config.dev = core->dev;
	config.devlink_dev = &net->aux->adev.dev;
	config.devlink_parent = mango_core_get_devlink(core);
	config.core = core;
	config.use_bql = true;
	config.dev_ops = &bnic_virtio_ops;
	config.mgmt_port = priv->port;

	err = bnic_open_nic_device(priv, &config);
	if (err) {
		dev_err(core->dev, "Failed to open NIC device");
		mango_mgmt_port_put(priv->port);
		kfree(priv);
		return err;
	}

	net->ndev = priv->virtio->netdev;
	net->handle = (unsigned long)priv;

	bnic_enable_interrupt(priv);

	{
		struct mango_res *pool = mango_core_res_pool(net->aux);

		if (pool && !mango_res_track(pool, "bnic-irq", 0, priv,
					     &bnic_irq_ops, "vq-intr")) {
			dev_err(core->dev,
				"Failed to track bnic IRQ registration");
			bnic_disable_interrupt(priv);
			bnic_close_nic_device(priv, pool, false);
			mango_mgmt_port_put(priv->port);
			net->handle = 0;
			net->ndev = NULL;
			kfree(priv);
			return -ENOMEM;
		}

		if (mango_core_caution())
			dev_warn(
				core->dev,
				"BNIC opening while the stack is under caution — preferring conservative paths");
	}

	priv->inetaddr_nb.notifier_call = bnic_inetaddr_notify;
	register_inetaddr_notifier(&priv->inetaddr_nb);
	priv->netdev_nb.notifier_call = bnic_netdev_notify;
	register_netdevice_notifier(&priv->netdev_nb);

	bnic_flow_map_init(priv);

	bnic_regmap_write(&priv->regmap, BNIC_REG_RX_PKT_DROP_CTRL, 0);

	return 0;
}

void bnic_close_device(struct mango_net_dev *net)
{
	struct bnic_priv *priv = TO_BNIC_PRIV(net);
	struct mango_virtio_net_priv *const virtio = priv->virtio;
	struct mango_res *pool = mango_core_res_pool(net->aux);
	enum mango_res_reclaim_mode mode = MANGO_RECLAIM_ORDERLY;
	int rc, fence_rc;

	if (virtio && virtio->netdev && netif_running(virtio->netdev))
		netif_tx_disable(virtio->netdev);

	bnic_clear_affinity(priv);

	rc = bnic_wait_for_idle_on_unload(priv);
	if (rc && mango_core_failed(priv->core)) {
		mode = MANGO_RECLAIM_FORCED;
		fence_rc = mango_core_fence_dma(priv->core);
		if (!fence_rc) {
			dev_warn(
				priv->dev,
				"BNIC unbind: device faulted and not idle (%d); abandoning, DMA fenced\n",
				rc);
			mango_res_quarantine_drain_core(priv->core);
		} else {
			dev_warn(
				priv->dev,
				"BNIC unbind: device faulted and not idle (%d), DMA fence error %d; abandoning + quarantining datapath\n",
				rc, fence_rc);
			if (pool)
				mango_res_mark_dma_unsafe(pool);
		}
	} else if (rc) {
		dev_warn(
			priv->dev,
			"BNIC unbind: could not confirm idle (%d) but device is not faulted; resetting and retaining the datapath (link likely down)\n",
			rc);
	}

	unregister_netdevice_notifier(&priv->netdev_nb);
	unregister_inetaddr_notifier(&priv->inetaddr_nb);

	if (pool)
		mango_res_reclaim(pool, mode);
	else
		bnic_disable_interrupt(priv);

	bnic_close_nic_device(priv, pool, rc != 0);
	mango_mgmt_port_put(priv->port);

	bnic_flow_map_clear(priv);

	kfree(priv);
}

int bnic_config_sriov(struct mango_net_dev *net, int num_vfs)
{
	return 0;
}

int bnic_dump_qpair(struct mango_net_dev *net, uint32_t qid)
{
	struct bnic_priv *priv = TO_BNIC_PRIV(net);
	struct mango_virtio_net_priv *virtio = priv->virtio;
	struct mango_virtio_net_vring_virtqueue *vvq;
	struct mango_virtio_net_vring_packed_desc *desc;

	if (qid >= virtio->queue_pairs) {
		dev_err(net->dev, "BNIC qpair index should be less than %u",
			virtio->queue_pairs);
		return -ERANGE;
	}

	vvq = to_mango_virtio_net_vvq(virtio->rx_virtqs[qid].common.vq);
	desc = vvq->packed.vring.desc;

	dev_info(
		priv->dev,
		"RX-%u: VQ (%u) desc_addr (0x%llx) next_avail_idx (%u) last_used_idx (%u)",
		qid, vvq->vq.hw_vq_id, vvq->packed.ring_dma_addr,
		vvq->packed.next_avail_idx,
		vvq->last_used_idx & ~(-(1 << VRING_PACKED_EVENT_F_WRAP_CTR)));

	print_hex_dump(KERN_INFO, "", DUMP_PREFIX_OFFSET, 16, 1, (char *)desc,
		       vvq->packed.vring.num * sizeof(*desc), 0);

	vvq = to_mango_virtio_net_vvq(virtio->tx_virtqs[qid].common.vq);
	desc = vvq->packed.vring.desc;

	dev_info(
		priv->dev,
		"TX-%u: VQ (%u) desc_addr (0x%llx) next_avail_idx (%u) last_used_idx (%u)",
		qid, vvq->vq.hw_vq_id, vvq->packed.ring_dma_addr,
		vvq->packed.next_avail_idx,
		vvq->last_used_idx & ~(-(1 << VRING_PACKED_EVENT_F_WRAP_CTR)));

	print_hex_dump(KERN_INFO, "", DUMP_PREFIX_OFFSET, 16, 1, (char *)desc,
		       vvq->packed.vring.num * sizeof(*desc), 0);

	return 0;
}

static void bnic_virtio_report_fatal(struct mango_virtio_net_priv *virtio,
				     const char *reason)
{
	struct bnic_priv *priv = virtio->user_data;

	if (priv && priv->core)
		mango_core_report_failure(priv->core, MANGO_AUX_NET, 0, reason);
}

void bnic_quiesce_fatal(struct mango_net_dev *net)
{
	struct bnic_priv *priv = TO_BNIC_PRIV(net);
	struct mango_virtio_net_priv *virtio = priv->virtio;
	char state[MANGO_VIRTIO_NET_DEV_STATE_LEN];
	int i;

	if (!virtio || !virtio->netdev)
		return;

	mango_virtio_net_dev_state_fmt(virtio, state, sizeof(state));
	dev_err(priv->dev, "BNIC: backend fatal -- state: %s", state);
	dev_err(priv->dev,
		"BNIC: backend fatal — quiescing datapath (carrier off, TX stopped, vqs broken)");

	netif_carrier_off(virtio->netdev);
	netif_tx_disable(virtio->netdev);

	for (i = 0; i < virtio->queue_pairs; i++) {
		to_mango_virtio_net_vvq(virtio->rx_virtqs[i].common.vq)->broken =
			true;
		to_mango_virtio_net_vvq(virtio->tx_virtqs[i].common.vq)->broken =
			true;
	}
}
