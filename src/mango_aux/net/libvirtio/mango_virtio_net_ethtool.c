// SPDX-License-Identifier: GPL-2.0
/*
 * Derived from the Linux kernel's drivers/net/virtio_net.c
 * Copyright 2007 Rusty Russell <rusty@rustcorp.com.au> IBM Corporation
 *
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/pci.h>
#include <linux/ethtool.h>
#include <linux/netdevice.h>

#include <mango_compat/ethtool.h>
#include <mango_compat/u64_stats.h>

#include "mango_virtio_net.h"
#include "port_api.h"

static const char *mango_virtio_net_total_stats_strs[] = {
	"rx_packets",	    "tx_packets",	   "rx_bytes",
	"tx_bytes",	    "rx_errors",	   "tx_errors",
	"rx_dropped",	    "tx_dropped",	   "multicast",
	"collisions",	    "rx_length_errors",	   "rx_over_errors",
	"rx_crc_errors",    "rx_frame_errors",	   "rx_fifo_errors",
	"rx_missed_errors", "tx_aborted_errors",   "tx_carrier_errors",
	"tx_fifo_errors",   "tx_heartbeat_errors", "tx_window_errors",
	"rx_compressed",    "tx_compressed",
};
#define MANGO_VIRTIO_NET_TOTAL_STATS_LEN                                       \
	(sizeof(mango_virtio_net_total_stats_strs) /                           \
	 sizeof(mango_virtio_net_total_stats_strs[0]))

static void mango_virtio_net_get_drvinfo(struct net_device *netdev,
					 struct ethtool_drvinfo *drvinfo)
{
	struct mango_virtio_net_priv *priv = netdev_priv(netdev);

	strscpy(drvinfo->driver, MANGO_VRITIO_NET_DRIVER_NAME,
		sizeof(drvinfo->driver));
	strscpy(drvinfo->version, MANGO_VRITIO_NET_DRIVER_VERSION,
		sizeof(drvinfo->version));
	strscpy(drvinfo->bus_info, dev_name(priv->dev),
		sizeof(drvinfo->bus_info));
}

static int mango_virtio_net_port_sset(struct mango_virtio_net_priv *priv)
{
	struct mango_mgmt_port *p = priv->mgmt_port;

	return p ? p->ops->get_sset_count(p, ETH_SS_STATS) : 0;
}

static void mango_virtio_net_get_ethtool_stats(struct net_device *dev,
					       struct ethtool_stats *stats,
					       u64 *data)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	unsigned int idx = 0, start, i, j;
	const u8 *stats_base;
	size_t offset;

	if (dev->netdev_ops && dev->netdev_ops->ndo_get_stats64) {
		struct rtnl_link_stats64 tot = {};
		dev->netdev_ops->ndo_get_stats64(dev, &tot);

		data[idx++] = tot.rx_packets;
		data[idx++] = tot.tx_packets;
		data[idx++] = tot.rx_bytes;
		data[idx++] = tot.tx_bytes;
		data[idx++] = tot.rx_errors;
		data[idx++] = tot.tx_errors;
		data[idx++] = tot.rx_dropped;
		data[idx++] = tot.tx_dropped;
		data[idx++] = tot.multicast;
		data[idx++] = tot.collisions;
		data[idx++] = tot.rx_length_errors;
		data[idx++] = tot.rx_over_errors;
		data[idx++] = tot.rx_crc_errors;
		data[idx++] = tot.rx_frame_errors;
		data[idx++] = tot.rx_fifo_errors;
		data[idx++] = tot.rx_missed_errors;
		data[idx++] = tot.tx_aborted_errors;
		data[idx++] = tot.tx_carrier_errors;
		data[idx++] = tot.tx_fifo_errors;
		data[idx++] = tot.tx_heartbeat_errors;
		data[idx++] = tot.tx_window_errors;
		data[idx++] = tot.rx_compressed;
		data[idx++] = tot.tx_compressed;
	}

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_rx_virtqueue *rxq = &priv->rx_virtqs[i];

		stats_base = (u8 *)&rxq->stats;
		do {
			start = mango_compat_u64_stats_fetch_begin(
				&rxq->stats.syncp);
			for (j = 0; j < MANGO_VIRTIO_NET_RX_STATS_LEN; j++) {
				offset =
					mango_virtio_net_rx_stats_desc[j].offset;
				data[idx + j] = *(u64 *)(stats_base + offset);
			}
		} while (mango_compat_u64_stats_fetch_retry(&rxq->stats.syncp,
							    start));
		idx += MANGO_VIRTIO_NET_RX_STATS_LEN;

		data[idx++] = priv->rx_fill_target;
		data[idx++] = rxq->fill.starve_events;
	}

	for (i = 0; i < priv->queue_pairs; i++) {
		struct mango_virtio_net_tx_virtqueue *txq = &priv->tx_virtqs[i];

		stats_base = (u8 *)&txq->stats;
		do {
			start = mango_compat_u64_stats_fetch_begin(
				&txq->stats.syncp);
			for (j = 0; j < MANGO_VIRTIO_NET_TX_STATS_LEN; j++) {
				offset =
					mango_virtio_net_tx_stats_desc[j].offset;
				data[idx + j] = *(u64 *)(stats_base + offset);
			}
		} while (mango_compat_u64_stats_fetch_retry(&txq->stats.syncp,
							    start));
		idx += MANGO_VIRTIO_NET_TX_STATS_LEN;
	}

	if (priv->mgmt_port) {
		priv->mgmt_port->ops->get_ethtool_stats(priv->mgmt_port, stats,
							&data[idx]);
		idx += mango_virtio_net_port_sset(priv);
	}
}

static void mango_virtio_net_get_strings(struct net_device *dev, u32 stringset,
					 u8 *data)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	unsigned int i, j;
	u8 *p = data;

	switch (stringset) {
	case ETH_SS_STATS:
		for (j = 0; j < MANGO_VIRTIO_NET_TOTAL_STATS_LEN; j++)
			ethtool_sprintf(&p, "%s",
					mango_virtio_net_total_stats_strs[j]);

		for (i = 0; i < priv->queue_pairs; i++) {
			for (j = 0; j < MANGO_VIRTIO_NET_RX_STATS_LEN; j++)
				ethtool_sprintf(
					&p, "rx_queue_%u_%s", i,
					mango_virtio_net_rx_stats_desc[j].desc);
			ethtool_sprintf(&p, "rx_queue_%u_fill_target", i);
			ethtool_sprintf(&p, "rx_queue_%u_fill_starve", i);
		}

		for (i = 0; i < priv->queue_pairs; i++) {
			for (j = 0; j < MANGO_VIRTIO_NET_TX_STATS_LEN; j++)
				ethtool_sprintf(
					&p, "tx_queue_%u_%s", i,
					mango_virtio_net_tx_stats_desc[j].desc);
		}

		if (priv->mgmt_port) {
			priv->mgmt_port->ops->get_strings(priv->mgmt_port,
							  stringset, p);
			p += mango_virtio_net_port_sset(priv) * ETH_GSTRING_LEN;
		}
		break;
	}
}

static int mango_virtio_net_get_sset_count(struct net_device *dev, int sset)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	int count = 0;

	switch (sset) {
	case ETH_SS_STATS:
		count += MANGO_VIRTIO_NET_TOTAL_STATS_LEN;
		count += priv->queue_pairs *
			 (MANGO_VIRTIO_NET_RX_STATS_LEN +
			  MANGO_VIRTIO_NET_RX_FILL_STATS_LEN +
			  MANGO_VIRTIO_NET_TX_STATS_LEN);
		count += mango_virtio_net_port_sset(priv);
		return count;
	default:
		return -EOPNOTSUPP;
	}
}

static int mango_virtio_net_get_fecparam(struct net_device *netdev,
					 struct ethtool_fecparam *fecparam)
{
	fecparam->fec = ETHTOOL_FEC_OFF;
	fecparam->active_fec = ETHTOOL_FEC_NONE;
	return 0;
}

static int mango_virtio_net_set_fecparam(struct net_device *netdev,
					 struct ethtool_fecparam *fecparam)
{
	if (fecparam->fec != ETHTOOL_FEC_OFF &&
	    fecparam->fec != ETHTOOL_FEC_AUTO) {
		netdev_warn(netdev, "Unsupported FEC mode: %d\n",
			    fecparam->fec);
		return -EINVAL;
	}

	return 0;
}

static int mango_virtio_net_get_link_ksettings(
	struct net_device *netdev,
	struct ethtool_link_ksettings *link_ksettings)
{
	struct mango_virtio_net_priv *priv = netdev_priv(netdev);

	link_ksettings->base.speed = priv->speed;
	link_ksettings->base.duplex = priv->duplex;
	link_ksettings->base.port = PORT_OTHER;

	ethtool_link_ksettings_add_link_mode(link_ksettings, supported,
					     FEC_NONE);

	return 0;
}

static int
mango_virtio_net_set_link_ksettings(struct net_device *dev,
				    const struct ethtool_link_ksettings *cmd)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	return ethtool_virtdev_set_link_ksettings(dev, cmd, &priv->speed,
						  &priv->duplex);
}

static void mango_virtio_net_get_channels(struct net_device *dev,
					  struct ethtool_channels *channels)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	channels->combined_count = priv->queue_pairs;
	channels->max_combined = priv->queue_pairs;
}

static int mango_virtio_net_set_channels(struct net_device *dev,
					 struct ethtool_channels *channels)
{
	return -EOPNOTSUPP;
}

static inline struct mango_virtio_net_rss_ops *
mango_rss_ops_or_null(const struct mango_virtio_net_priv *priv)
{
	if (!priv || !priv->dev_ops || !priv->dev_ops->rss_ops)
		return NULL;
	return priv->dev_ops->rss_ops;
}

static int mango_virtio_net_get_rxnfc(struct net_device *dev,
				      struct ethtool_rxnfc *info,
				      u32 *rule_locs)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	switch (info->cmd) {
	case ETHTOOL_GRXRINGS:
		info->data = priv->queue_pairs;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static u32 mango_virtio_net_get_rxfh_indir_size(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_rss_ops *ops = mango_rss_ops_or_null(priv);

	if (!ops || !ops->is_enabled(priv))
		return 0;
	return ops->get_indir_size(priv);
}

static u32 mango_virtio_net_get_rxfh_key_size(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_rss_ops *ops = mango_rss_ops_or_null(priv);

	if (!ops || !ops->is_enabled(priv))
		return 0;
	return ops->get_key_size(priv);
}

static MANGO_COMPAT_GET_RXFH_PROTO(mango_virtio_net_get_rxfh)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_rss_ops *ops = mango_rss_ops_or_null(priv);
	int ret;
	MANGO_COMPAT_GET_RXFH_LOCALS;

	if (!ops || !ops->is_enabled(priv))
		return -EOPNOTSUPP;

	if (indir) {
		ret = ops->get_indir(priv, indir, ops->get_indir_size(priv));
		if (ret)
			return ret;
	}
	if (key) {
		ret = ops->get_key(priv, key, ops->get_key_size(priv));
		if (ret)
			return ret;
	}
	MANGO_COMPAT_GET_RXFH_SET_HFUNC(ETH_RSS_HASH_TOP);
	return 0;
}

static inline struct mango_virtio_net_coalesce_ops *
mango_coalesce_ops_or_null(const struct mango_virtio_net_priv *priv)
{
	if (!priv || !priv->dev_ops || !priv->dev_ops->coalesce_ops)
		return NULL;
	return priv->dev_ops->coalesce_ops;
}

static int mango_virtio_net_get_coalesce(struct net_device *dev,
					 struct ethtool_coalesce *ec,
					 struct kernel_ethtool_coalesce *kec,
					 struct netlink_ext_ack *extack)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_coalesce_ops *ops =
		mango_coalesce_ops_or_null(priv);

	if (!ops)
		return -EOPNOTSUPP;
	return ops->get(priv, ec);
}

static int mango_virtio_net_set_coalesce(struct net_device *dev,
					 struct ethtool_coalesce *ec,
					 struct kernel_ethtool_coalesce *kec,
					 struct netlink_ext_ack *extack)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);
	struct mango_virtio_net_coalesce_ops *ops =
		mango_coalesce_ops_or_null(priv);

	if (!ops)
		return -EOPNOTSUPP;
	return ops->set(priv, ec);
}

static struct mango_mgmt_port *
mango_virtio_net_mgmt_port(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	return priv->mgmt_port;
}

static void
mango_virtio_net_port_get_eth_mac_stats(struct net_device *dev,
					struct ethtool_eth_mac_stats *s)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	p->ops->get_eth_mac_stats(p, s);
}

static void mango_virtio_net_port_get_rmon_stats(
	struct net_device *dev, struct ethtool_rmon_stats *s,
	const struct ethtool_rmon_hist_range **ranges)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	p->ops->get_rmon_stats(p, s, ranges);
}

static void mango_virtio_net_port_get_pause_stats(struct net_device *dev,
						  struct ethtool_pause_stats *s)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	p->ops->get_pause_stats(p, s);
}

static void mango_virtio_net_port_get_pauseparam(struct net_device *dev,
						 struct ethtool_pauseparam *pp)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	p->ops->get_pauseparam(p, pp);
}

static int mango_virtio_net_port_set_pauseparam(struct net_device *dev,
						struct ethtool_pauseparam *pp)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->set_pauseparam(p, dev, pp);
}

static int mango_virtio_net_port_get_fecparam(struct net_device *dev,
					      struct ethtool_fecparam *fp)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->get_fecparam(p, fp);
}

static int mango_virtio_net_port_set_fecparam(struct net_device *dev,
					      struct ethtool_fecparam *fp)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->set_fecparam(p, dev, fp);
}

static MANGO_COMPAT_GET_FEC_STATS_PROTO(mango_virtio_net_port_get_fec_stats)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	p->ops->get_fec_stats(p, s);
}

static int
mango_virtio_net_port_get_link_ext_state(struct net_device *dev,
					 struct ethtool_link_ext_state_info *i)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->get_link_ext_state(p, i);
}

#ifdef MANGO_COMPAT_ETHTOOL_HAS_LINK_EXT_STATS
static void
mango_virtio_net_port_get_link_ext_stats(struct net_device *dev,
					 struct ethtool_link_ext_stats *stats)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);
	u64 n;

	if (!p->ops->get_link_down_events(p, &n))
		stats->link_down_events = n;
}
#define MANGO_VIRTIO_NET_PORT_LINK_EXT_STATS                                   \
	.get_link_ext_stats = mango_virtio_net_port_get_link_ext_stats,
#else
#define MANGO_VIRTIO_NET_PORT_LINK_EXT_STATS
#endif

static int
mango_virtio_net_port_get_link_ksettings(struct net_device *dev,
					 struct ethtool_link_ksettings *ks)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->get_link_ksettings(p, ks);
}

static int mango_virtio_net_port_set_link_ksettings(
	struct net_device *dev, const struct ethtool_link_ksettings *ks)
{
	struct mango_mgmt_port *p = mango_virtio_net_mgmt_port(dev);

	return p->ops->set_link_ksettings(p, dev, ks);
}

#define MANGO_VIRTIO_NET_ETHTOOL_COMMON                                        \
	.get_drvinfo = mango_virtio_net_get_drvinfo,                           \
	.get_link = ethtool_op_get_link,                                       \
	.get_strings = mango_virtio_net_get_strings,                           \
	.get_ethtool_stats = mango_virtio_net_get_ethtool_stats,               \
	.get_sset_count = mango_virtio_net_get_sset_count,                     \
	.get_channels = mango_virtio_net_get_channels,                         \
	.set_channels = mango_virtio_net_set_channels,                         \
	.get_rxnfc = mango_virtio_net_get_rxnfc,                               \
	.get_rxfh_indir_size = mango_virtio_net_get_rxfh_indir_size,           \
	.get_rxfh_key_size = mango_virtio_net_get_rxfh_key_size,               \
	.get_rxfh = mango_virtio_net_get_rxfh,                                 \
	.supported_coalesce_params =                                           \
		ETHTOOL_COALESCE_RX_USECS | ETHTOOL_COALESCE_RX_MAX_FRAMES |   \
		ETHTOOL_COALESCE_TX_USECS | ETHTOOL_COALESCE_TX_MAX_FRAMES,    \
	.get_coalesce = mango_virtio_net_get_coalesce,                         \
	.set_coalesce = mango_virtio_net_set_coalesce

static const struct ethtool_ops mango_virtio_net_ethtool_ops = {
	MANGO_VIRTIO_NET_ETHTOOL_COMMON,
	.get_fecparam = mango_virtio_net_get_fecparam,
	.set_fecparam = mango_virtio_net_set_fecparam,
	.get_link_ksettings = mango_virtio_net_get_link_ksettings,
	.set_link_ksettings = mango_virtio_net_set_link_ksettings,
};

static const struct ethtool_ops mango_virtio_net_port_ethtool_ops = {
	MANGO_VIRTIO_NET_ETHTOOL_COMMON,
	.cap_link_lanes_supported = 1,
	.get_eth_mac_stats = mango_virtio_net_port_get_eth_mac_stats,
	.get_rmon_stats = mango_virtio_net_port_get_rmon_stats,
	.get_pause_stats = mango_virtio_net_port_get_pause_stats,
	.get_pauseparam = mango_virtio_net_port_get_pauseparam,
	.set_pauseparam = mango_virtio_net_port_set_pauseparam,
	.get_fecparam = mango_virtio_net_port_get_fecparam,
	.set_fecparam = mango_virtio_net_port_set_fecparam,
	.get_fec_stats = mango_virtio_net_port_get_fec_stats,
	.get_link_ext_state = mango_virtio_net_port_get_link_ext_state,
	.get_link_ksettings = mango_virtio_net_port_get_link_ksettings,
	.set_link_ksettings = mango_virtio_net_port_set_link_ksettings,
	MANGO_VIRTIO_NET_PORT_LINK_EXT_STATS
};

void mango_virtio_net_set_ethtool_ops(struct net_device *dev)
{
	struct mango_virtio_net_priv *priv = netdev_priv(dev);

	dev->ethtool_ops = priv->mgmt_port ? &mango_virtio_net_port_ethtool_ops
					   : &mango_virtio_net_ethtool_ops;
}
