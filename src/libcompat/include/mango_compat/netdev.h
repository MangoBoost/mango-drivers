/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_NETDEV_H_
#define _MANGO_COMPAT_NETDEV_H_

#include <linux/netdevice.h>

static inline void mango_compat_dev_addr_set_bytes(struct net_device *dev,
						   const void *addr, size_t len)
{
#ifdef MANGO_COMPAT_HAS_DEV_ADDR_MOD
	dev_addr_mod(dev, 0, addr, len);
#else
	memcpy(dev->dev_addr, addr, len);
#endif
}

static inline void
mango_compat_netif_napi_add(struct net_device *dev, struct napi_struct *napi,
			    int (*poll)(struct napi_struct *, int))
{
#ifdef MANGO_COMPAT_NETIF_NAPI_ADD_NO_WEIGHT
	netif_napi_add(dev, napi, poll);
#else
	netif_napi_add(dev, napi, poll, NAPI_POLL_WEIGHT);
#endif
}

static inline void mango_compat_netif_napi_add_tx_weight(
	struct net_device *dev, struct napi_struct *napi,
	int (*poll)(struct napi_struct *, int), int weight)
{
#ifdef MANGO_COMPAT_HAS_NETIF_NAPI_ADD_WEIGHT
	netif_napi_add_tx_weight(dev, napi, poll, weight);
#else
	netif_tx_napi_add(dev, napi, poll, weight);
#endif
}

#endif
