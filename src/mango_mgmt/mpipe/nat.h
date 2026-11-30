/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_MPIPE_NAT_H_
#define _MANGO_MGMT_MPIPE_NAT_H_

#include <linux/types.h>
#include <linux/atomic.h>
#include <linux/wait.h>

#define MANGO_MGMT_IP_UNSET ((__force __be32)0xFFFFFFFFu)
#define MANGO_MGMT_IP_PAIR_UNSET (~0L)

struct mango_mgmt_mpipe_nat {
	atomic_t soc_internal_ip;
	atomic_long_t external;
	wait_queue_head_t ready_wq;

	void (*on_ip_change)(void *ctx, __be32 new_soc_ext);
	void *on_ip_change_ctx;
};

static inline long nat_pack(__be32 host, __be32 soc)
{
	return ((long)(__force u32)host << 32) | (__force u32)soc;
}

static inline __be32 nat_host(long pair)
{
	return (__force __be32)(u32)(pair >> 32);
}

static inline __be32 nat_soc(long pair)
{
	return (__force __be32)(u32)pair;
}

static inline bool mango_mgmt_nat_ready(struct mango_mgmt_mpipe_nat *nat)
{
	return atomic_long_read(&nat->external) != MANGO_MGMT_IP_PAIR_UNSET;
}

struct mango_mgmt_dev;
struct mango_mgmt_mpipe_nat *
mango_mgmt_mpipe_get_nat(struct mango_mgmt_dev *dev);

#endif
