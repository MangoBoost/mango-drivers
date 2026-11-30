// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_VIRTIO_NET_NETDEV_OPS_H_
#define _MANGO_VIRTIO_NET_NETDEV_OPS_H_

#include <linux/inet.h>
#include <linux/inetdevice.h>
#include <linux/etherdevice.h>

#include "mango_virtio_net.h"

extern int mango_virtio_net_open_netdev(struct net_device *dev);
extern int mango_virtio_net_stop_netdev(struct net_device *dev);
extern netdev_tx_t mango_virtio_net_start_xmit_frame(struct sk_buff *skb,
						     struct net_device *dev);
extern u16 mango_virtio_net_select_queue(struct net_device *dev,
					 struct sk_buff *skb,
					 struct net_device *sb_dev);
extern int mango_virtio_net_set_mac_address(struct net_device *dev, void *addr);
extern int mango_virtio_net_change_mtu(struct net_device *dev, int new_mtu);
extern void mango_virtio_net_get_stats64(struct net_device *dev,
					 struct rtnl_link_stats64 *stats);
extern void mango_virtio_net_tx_timeout(struct net_device *dev,
					unsigned int txqueue);
extern struct devlink_port *
mango_virtio_net_get_devlink_port(struct net_device *dev);

#endif
