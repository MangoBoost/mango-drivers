/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_MPIPE_NETDEV_H_
#define _MANGO_MGMT_MPIPE_NETDEV_H_

#include <linux/atomic.h>
#include <linux/llist.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "nat.h"

struct mango_mgmt_dev;

#define MANGO_MGMT_MPIPE_NETDEV_MTU 9000

#define MPIPE_RX_SKB_POOL_SIZE 8

#define ENCODE_M_MAX 15

struct mango_mgmt_mpipe_netdev_priv {
	struct mango_mgmt_dev *mgmt_dev;

	struct llist_head tx_llist;
	struct task_struct *tx_thread;
	wait_queue_head_t tx_wq;
	unsigned long __percpu *encode_bitset_pcpu;
	size_t tx_avail;

	bool tx_softirq_dirty;

	struct llist_head rx_llist;
	struct llist_node *rx_pending;
	struct task_struct *rx_thread;
	wait_queue_head_t rx_wq;
	struct napi_struct rx_napi;
	size_t rx_avail;

	bool rx_softirq_dirty;

	struct sk_buff *rx_skb;
	u32 rx_frame_key;
	size_t rx_payload_words;
	bool rx_draining;

	struct sk_buff *rx_skb_pool[MPIPE_RX_SKB_POOL_SIZE];
	int rx_skb_pool_count;

	struct mutex workers_lock;
	bool quiesced;
	bool restart_pending;

	atomic_long_t tx_words;
	atomic_long_t rx_words;
	atomic_long_t rx_resyncs;

	bool is_soc;
	struct mango_mgmt_mpipe_nat nat;
	struct work_struct nat_ip_change_work;
};

static inline bool mango_mgmt_link_ready(struct mango_mgmt_mpipe_nat *nat,
					 struct net_device *ndev)
{
	return netif_running(ndev) && mango_mgmt_nat_ready(nat);
}

int mango_mgmt_mpipe_init(struct mango_mgmt_dev *dev);
void mango_mgmt_mpipe_exit(struct mango_mgmt_dev *dev);

void mango_mgmt_mpipe_quiesce(struct mango_mgmt_dev *dev);
int mango_mgmt_mpipe_resume(struct mango_mgmt_dev *dev);

int mango_mgmt_mpipe_fill(struct mango_mgmt_dev *dev, bool tx, size_t *fill);

struct net_device *mango_mgmt_mpipe_get_netdev(struct mango_mgmt_dev *dev);

int mango_mgmt_mpipe_nat_set_soc_ip(struct mango_mgmt_dev *dev,
				    __be32 new_soc_ext);

int mango_mgmt_mpipe_netdev_init_notifiers(void);
void mango_mgmt_mpipe_netdev_exit_notifiers(void);

#endif
