// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_VIRTIO_NET_DEVLINK_H_
#define _MANGO_VIRTIO_NET_DEVLINK_H_

#include "mango_virtio_net.h"

struct mango_virtio_net_port *
mango_virtio_net_nic_devlink_alloc(struct device *dev);
void mango_virtio_net_devlink_free(struct mango_virtio_net_port *port);

int mango_virtio_net_devlink_port_register(struct mango_virtio_net_port *port,
					   struct net_device *netdev);
int mango_virtio_net_devlink_register(struct mango_virtio_net_port *port,
				      struct net_device *netdev);
void mango_virtio_net_devlink_unregister(struct mango_virtio_net_port *port);

#endif
