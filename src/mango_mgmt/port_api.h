/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef MANGO_MGMT_PORT_API_H
#define MANGO_MGMT_PORT_API_H

#include <linux/ethtool.h>
#include <linux/netdevice.h>

struct mango_mgmt_port;

struct mango_mgmt_port_ops {
	int (*get_link_ksettings)(struct mango_mgmt_port *handle,
				  struct ethtool_link_ksettings *ks);
	int (*set_link_ksettings)(struct mango_mgmt_port *handle,
				  const void *owner,
				  const struct ethtool_link_ksettings *ks);
	void (*get_eth_mac_stats)(struct mango_mgmt_port *handle,
				  struct ethtool_eth_mac_stats *stats);
	void (*get_rmon_stats)(struct mango_mgmt_port *handle,
			       struct ethtool_rmon_stats *stats,
			       const struct ethtool_rmon_hist_range **ranges);
	void (*get_pauseparam)(struct mango_mgmt_port *handle,
			       struct ethtool_pauseparam *pp);
	int (*set_pauseparam)(struct mango_mgmt_port *handle, const void *owner,
			      struct ethtool_pauseparam *pp);
	void (*get_pause_stats)(struct mango_mgmt_port *handle,
				struct ethtool_pause_stats *stats);
	int (*get_fecparam)(struct mango_mgmt_port *handle,
			    struct ethtool_fecparam *fp);
	int (*set_fecparam)(struct mango_mgmt_port *handle, const void *owner,
			    struct ethtool_fecparam *fp);
	void (*get_fec_stats)(struct mango_mgmt_port *handle,
			      struct ethtool_fec_stats *stats);
	int (*get_link_ext_state)(struct mango_mgmt_port *handle,
				  struct ethtool_link_ext_state_info *info);
	int (*get_link_down_events)(struct mango_mgmt_port *handle, u64 *cnt);
	int (*get_carrier)(struct mango_mgmt_port *handle, u32 *mbps);
	int (*get_sset_count)(struct mango_mgmt_port *handle, int sset);
	void (*get_strings)(struct mango_mgmt_port *handle, u32 sset, u8 *data);
	void (*get_ethtool_stats)(struct mango_mgmt_port *handle,
				  struct ethtool_stats *stats, u64 *data);
	void (*get_stats64)(struct mango_mgmt_port *handle,
			    struct rtnl_link_stats64 *stats);
	int (*claim_control)(struct mango_mgmt_port *handle, const void *owner);
	void (*release_control)(struct mango_mgmt_port *handle,
				const void *owner);
};

struct mango_mgmt_port {
	const struct mango_mgmt_port_ops *ops;
};

struct mango_mgmt_port *mango_mgmt_port_get(const char *mgmt_addr, u32 hw_port);
void mango_mgmt_port_put(struct mango_mgmt_port *handle);

#endif
