// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include "mango_virtio_net.h"

void mango_virtio_net_notify_ip_address(struct mango_virtio_net_priv *priv,
					unsigned long addr)
{
	struct mango_virtio_net_event *event;

	mutex_lock(&priv->event_lock);
	list_for_each_entry (event, &priv->event_ipaddr, node) {
		event->fn(event->data, addr);
	}
	mutex_unlock(&priv->event_lock);
}

void mango_virtio_net_notify_subnet_mask(struct mango_virtio_net_priv *priv,
					 unsigned long addr)
{
	struct mango_virtio_net_event *event;

	mutex_lock(&priv->event_lock);
	list_for_each_entry (event, &priv->event_submask, node) {
		event->fn(event->data, addr);
	}
	mutex_unlock(&priv->event_lock);
}

void mango_virtio_net_notify_mac_address(struct mango_virtio_net_priv *priv,
					 unsigned long addr)
{
	struct mango_virtio_net_event *event;

	mutex_lock(&priv->event_lock);
	list_for_each_entry (event, &priv->event_macaddr, node) {
		event->fn(event->data, addr);
	}
	mutex_unlock(&priv->event_lock);
}

void mango_virtio_net_register_event(struct mango_virtio_net_priv *priv,
				     enum mango_virtio_net_event_type type,
				     void *data, mango_virtio_net_event_fn fn)
{
	struct mango_virtio_net_event *event;
	bool non_zero_mac;
	int i;

	if (!priv)
		return;

	event = kzalloc(sizeof(*event), GFP_KERNEL);
	if (!event)
		return;

	event->type = type;
	event->data = data;
	event->fn = fn;

	mutex_lock(&priv->event_lock);

	switch (type) {
	case MANGO_VIRTIO_NET_EVENT_TYPE_IPADDR:
		list_add_tail(&event->node, &priv->event_ipaddr);
		if (priv->ipaddr != 0)
			event->fn(event->data, priv->ipaddr);
		break;
	case MANGO_VIRTIO_NET_EVENT_TYPE_SUBMASK:
		list_add_tail(&event->node, &priv->event_submask);
		if (priv->submask != 0)
			event->fn(event->data, priv->submask);
		break;
	case MANGO_VIRTIO_NET_EVENT_TYPE_MACADDR:
		list_add_tail(&event->node, &priv->event_macaddr);

		non_zero_mac = false;
		for (i = 0; i < 6; i++) {
			if (priv->macaddr[i] != 0) {
				non_zero_mac = true;
				break;
			}
		}
		if (non_zero_mac)
			event->fn(event->data, (unsigned long)priv->macaddr);
		break;
	default:
		kfree(event);
		break;
	}

	mutex_unlock(&priv->event_lock);
}

void mango_virtio_net_unregister_event(struct mango_virtio_net_priv *priv,
				       enum mango_virtio_net_event_type type,
				       void *data)
{
	struct mango_virtio_net_event *event;

	if (!priv)
		return;

	mutex_lock(&priv->event_lock);

	switch (type) {
	case MANGO_VIRTIO_NET_EVENT_TYPE_IPADDR:
		list_for_each_entry (event, &priv->event_ipaddr, node) {
			if (event->data == data) {
				list_del(&event->node);
				kfree(event);
				break;
			}
		}
		break;
	case MANGO_VIRTIO_NET_EVENT_TYPE_SUBMASK:
		list_for_each_entry (event, &priv->event_submask, node) {
			if (event->data == data) {
				list_del(&event->node);
				kfree(event);
				break;
			}
		}
		break;
	case MANGO_VIRTIO_NET_EVENT_TYPE_MACADDR:
		list_for_each_entry (event, &priv->event_macaddr, node) {
			if (event->data == data) {
				list_del(&event->node);
				kfree(event);
				break;
			}
		}
		break;
	default:
		break;
	}

	mutex_unlock(&priv->event_lock);
}
