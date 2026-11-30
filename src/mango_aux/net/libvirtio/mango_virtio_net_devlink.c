// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/pci.h>
#include <linux/rcupdate.h>
#include <linux/rculist.h>
#include <net/devlink.h>

#include <mango_compat/devlink.h>

#include "mango_virtio_net_devlink.h"

static const struct devlink_ops mango_virtio_net_nic_devlink_ops = {};

struct mango_virtio_net_port *
mango_virtio_net_nic_devlink_alloc(struct device *dev)
{
	struct devlink *devlink;

	devlink = devlink_alloc(&mango_virtio_net_nic_devlink_ops,
				sizeof(struct mango_virtio_net_port), dev);
	if (unlikely(!devlink))
		return NULL;

	return devlink_priv(devlink);
}

void mango_virtio_net_devlink_free(struct mango_virtio_net_port *port)
{
	struct devlink *devlink = priv_to_devlink(port);

	if (likely(devlink))
		devlink_free(devlink);

	pr_debug("Freeing devlink\n");
}

static void
mango_virtio_net_devlink_set_attrs(struct mango_virtio_net_port *port)
{
	struct devlink_port_attrs attrs = {};
	u64 switch_id = 0xdeadbeef;

	attrs.flavour = DEVLINK_PORT_FLAVOUR_PHYSICAL;
	if (!port->priv || !port->priv->mgmt_port) {
		attrs.switch_id.id_len = 8;
		memcpy(attrs.switch_id.id, &switch_id, attrs.switch_id.id_len);
	}
	attrs.phys.port_number = port->port_num;
	devlink_port_attrs_set(&port->devlink_port, &attrs);
}

int mango_virtio_net_devlink_port_register(struct mango_virtio_net_port *port,
					   struct net_device *netdev)
{
	struct devlink *devlink = port->devlink;
	int ret;

	mango_virtio_net_devlink_set_attrs(port);

	ret = devlink_port_register(devlink, &port->devlink_port, 0);
	if (ret) {
		dev_err(port->dev, "Devlink port register failed: %d\n", ret);
		return ret;
	}

#ifdef MANGO_COMPAT_HAS_SET_NETDEV_DEVLINK_PORT
	SET_NETDEV_DEVLINK_PORT(netdev, &port->devlink_port);
#else
	devlink_port_type_eth_set(&port->devlink_port, netdev);
#endif

	pr_debug("Devlink port registered successfully\n");
	return 0;
}

void mango_virtio_net_devlink_unregister(struct mango_virtio_net_port *port)
{
	struct devlink *devlink = priv_to_devlink(port);

	pr_debug("Unregistering devlink port\n");

	devlink_port_unregister(&port->devlink_port);
	devlink_unregister(devlink);
}

int mango_virtio_net_devlink_register(struct mango_virtio_net_port *port,
				      struct net_device *netdev)
{
	struct devlink *devlink = priv_to_devlink(port);
	int ret = 0;

	pr_debug("Registering devlink: port=%p, netdev=%p, devlink=%p\n", port,
		 netdev, devlink);

	if (!devlink) {
		pr_err("Devlink register failed: devlink is NULL\n");
		return -EINVAL;
	}

	if (port->priv && port->priv->devlink_parent) {
		ret = mango_compat_devlink_nest(port->priv->devlink_parent,
						devlink);
		if (ret)
			dev_warn(port->dev, "Devlink nesting failed: %d\n",
				 ret);
	}

#ifdef MANGO_COMPAT_DEVLINK_REGISTER_RETURNS_VOID
	ret = mango_virtio_net_devlink_port_register(port, netdev);
	if (ret) {
		pr_err("Devlink port register failed: %d\n", ret);
		return ret;
	}

	mango_compat_devlink_register(devlink);
#else
	ret = mango_compat_devlink_register(devlink);
	if (ret) {
		pr_err("Devlink register failed: %d\n", ret);
		return ret;
	}

	ret = mango_virtio_net_devlink_port_register(port, netdev);
	if (ret) {
		pr_err("Devlink port register failed: %d\n", ret);
		devlink_unregister(devlink);
		return ret;
	}
#endif

	pr_debug("Devlink registered successfully!\n");
	return 0;
}
