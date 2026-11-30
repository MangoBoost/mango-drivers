// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/ethtool.h>
#include <linux/if_ether.h>
#include <linux/ktime.h>
#include <linux/netdevice.h>
#include <linux/overflow.h>
#include <linux/stddef.h>
#include <linux/string.h>

#include "ethport_internal.h"

struct mango_mgmt_ethport_map {
	u16 field;
	u8 ncells;
	u8 per;
	u16 cell[3];
	u16 less;
};

#define MGMT_ETHPORT_MAP_MAX 20

#define MGMT_CELL(name) MGMT_ETHPORT_CELL_##name
#define MGMT_ETHPORT_MAP(type, member, ...)                                    \
	{                                                                      \
		.field = offsetof(type, member),                               \
		.ncells = sizeof((u16[]){ __VA_ARGS__ }) / sizeof(u16),        \
		.cell = { __VA_ARGS__ },                                       \
	}
#define MGMT_ETHPORT_LESS(type, member, a, per_b, b)                           \
	{                                                                      \
		.field = offsetof(type, member), .ncells = 1,                  \
		.cell = { MGMT_CELL(a) }, .per = (per_b),                      \
		.less = MGMT_CELL(b),                                          \
	}

#define MGMT_ETHPORT_OCTETS(member, bytes, frames_ok)                          \
	MGMT_ETHPORT_LESS(struct ethtool_eth_mac_stats, member, bytes,         \
			  ETH_HLEN + ETH_FCS_LEN, frames_ok)

static const struct mango_mgmt_ethport_map mango_mgmt_ethport_eth_mac_map[] = {
	MGMT_ETHPORT_MAP(struct ethtool_eth_mac_stats, FramesTransmittedOK,
			 MGMT_CELL(mac_tx_frames_ok)),
	MGMT_ETHPORT_MAP(struct ethtool_eth_mac_stats, FramesReceivedOK,
			 MGMT_CELL(mac_rx_frames_ok)),
	MGMT_ETHPORT_MAP(struct ethtool_eth_mac_stats, MulticastFramesXmittedOK,
			 MGMT_CELL(mac_tx_multicast_frames_ok)),
	MGMT_ETHPORT_MAP(struct ethtool_eth_mac_stats, BroadcastFramesXmittedOK,
			 MGMT_CELL(mac_tx_broadcast_frames_ok)),
	MGMT_ETHPORT_MAP(struct ethtool_eth_mac_stats, InRangeLengthErrors,
			 MGMT_CELL(mac_rx_in_range_length_errors)),
	MGMT_ETHPORT_OCTETS(OctetsTransmittedOK, mac_tx_total_good_bytes,
			    mac_tx_frames_ok),
	MGMT_ETHPORT_OCTETS(OctetsReceivedOK, mac_rx_total_good_bytes,
			    mac_rx_frames_ok),
};

static const struct mango_mgmt_ethport_map mango_mgmt_ethport_pause_map[] = {
	MGMT_ETHPORT_MAP(struct ethtool_pause_stats, tx_pause_frames,
			 MGMT_CELL(mac_tx_pause_frames)),
	MGMT_ETHPORT_MAP(struct ethtool_pause_stats, rx_pause_frames,
			 MGMT_CELL(mac_rx_pause_frames)),
};

static const struct ethtool_rmon_hist_range mango_mgmt_ethport_rmon_ranges[] = {
	{ 64, 64 },
	{ 65, 127 },
	{ 128, 255 },
	{ 256, 511 },
	{ 512, 1023 },
	{ 1024, 1518 },
	{ 1519, 2047 },
	{ 2048, 4095 },
	{ 4096, 8191 },
	{ 8192, 9215 },
	{}
};

#define MGMT_ETHPORT_RMON(i, size)                                             \
	MGMT_ETHPORT_MAP(struct ethtool_rmon_stats, hist[i],                   \
			 MGMT_CELL(mac_rx_packet_##size)),                     \
		MGMT_ETHPORT_MAP(struct ethtool_rmon_stats, hist_tx[i],        \
				 MGMT_CELL(mac_tx_packet_##size))

static const struct mango_mgmt_ethport_map mango_mgmt_ethport_rmon_map[] = {
	MGMT_ETHPORT_RMON(0, 64),
	MGMT_ETHPORT_RMON(1, 65_127),
	MGMT_ETHPORT_RMON(2, 128_255),
	MGMT_ETHPORT_RMON(3, 256_511),
	MGMT_ETHPORT_RMON(4, 512_1023),
	MGMT_ETHPORT_RMON(5, 1024_1518),
	MGMT_ETHPORT_MAP(struct ethtool_rmon_stats, hist[6],
			 MGMT_CELL(mac_rx_packet_1519_1522),
			 MGMT_CELL(mac_rx_packet_1523_1548),
			 MGMT_CELL(mac_rx_packet_1549_2047)),
	MGMT_ETHPORT_MAP(struct ethtool_rmon_stats, hist_tx[6],
			 MGMT_CELL(mac_tx_packet_1519_1522),
			 MGMT_CELL(mac_tx_packet_1523_1548),
			 MGMT_CELL(mac_tx_packet_1549_2047)),
	MGMT_ETHPORT_RMON(7, 2048_4095),
	MGMT_ETHPORT_RMON(8, 4096_8191),
	MGMT_ETHPORT_RMON(9, 8192_9215),
};

static const struct mango_mgmt_ethport_map mango_mgmt_ethport_rtnl_map[] = {
	MGMT_ETHPORT_LESS(struct rtnl_link_stats64, rx_errors,
			  mac_rx_total_packets, 1, mac_rx_frames_ok),
	MGMT_ETHPORT_LESS(struct rtnl_link_stats64, tx_errors,
			  mac_tx_total_packets, 1, mac_tx_frames_ok),
	MGMT_ETHPORT_MAP(struct rtnl_link_stats64, rx_crc_errors,
			 MGMT_CELL(mac_rx_packet_bad_fcs)),
	MGMT_ETHPORT_MAP(struct rtnl_link_stats64, rx_length_errors,
			 MGMT_CELL(mac_rx_in_range_length_errors),
			 MGMT_CELL(mac_rx_toolong)),
	MGMT_ETHPORT_MAP(struct rtnl_link_stats64, tx_aborted_errors,
			 MGMT_CELL(mac_tx_frame_error)),
};

static bool ethport_map_value(const struct mango_mgmt_ethport_sample *sample,
			      const struct mango_mgmt_ethport_map *mapping,
			      u64 *val)
{
	unsigned int i;
	u64 cnt, less;

	*val = 0;
	for (i = 0; i < mapping->ncells; i++) {
		if (!ethport_sample_value(sample, mapping->cell[i], &cnt))
			return false;
		*val += cnt;
	}
	if (!mapping->per)
		return true;
	if (!ethport_sample_value(sample, mapping->less, &cnt) ||
	    check_mul_overflow((u64)mapping->per, cnt, &less) || *val < less)
		return false;
	*val -= less;
	return true;
}

static void
ethport_fill(struct mango_mgmt_port *handle,
	     const struct mango_mgmt_ethport_map *map, unsigned int nrows,
	     bool (*applies)(const struct mango_mgmt_ethport_sample *sample),
	     void *out)
{
	const struct mango_mgmt_ethport *port = ethport_of(handle);
	DECLARE_BITMAP(has, MGMT_ETHPORT_MAP_MAX);
	u64 vals[MGMT_ETHPORT_MAP_MAX];
	unsigned int seq, i;
	bool carried;

	do {
		seq = read_seqbegin(&port->pub_lock);
		carried = !applies || applies(&port->pub);
		for (i = 0; carried && i < nrows; i++)
			__assign_bit(i, has,
				     ethport_map_value(&port->pub, &map[i],
						       &vals[i]));
	} while (read_seqretry(&port->pub_lock, seq));
	for (i = 0; carried && i < nrows; i++)
		if (test_bit(i, has))
			*(u64 *)((u8 *)out + map[i].field) = vals[i];
}

#define MGMT_ETHPORT_FILL(handle, map, applies, out)                           \
	do {                                                                   \
		BUILD_BUG_ON(ARRAY_SIZE(map) > MGMT_ETHPORT_MAP_MAX);          \
		ethport_fill(handle, map, ARRAY_SIZE(map), applies, out);      \
	} while (0)

#define MGMT_LM_100G_CR4 ETHTOOL_LINK_MODE_100000baseCR4_Full_BIT
#define MGMT_LM_100G_SR4 ETHTOOL_LINK_MODE_100000baseSR4_Full_BIT
#define MGMT_LM_100G_LR4 ETHTOOL_LINK_MODE_100000baseLR4_ER4_Full_BIT
#define MGMT_LM_200G_CR4 ETHTOOL_LINK_MODE_200000baseCR4_Full_BIT
#define MGMT_LM_200G_SR4 ETHTOOL_LINK_MODE_200000baseSR4_Full_BIT
#define MGMT_LM_200G_DR4 ETHTOOL_LINK_MODE_200000baseDR4_Full_BIT
#define MGMT_LM_200G_FR4 ETHTOOL_LINK_MODE_200000baseLR4_ER4_FR4_Full_BIT
#define MGMT_LM_200G_LR4 ETHTOOL_LINK_MODE_200000baseLR4_ER4_FR4_Full_BIT

static const struct mango_mgmt_ethport_mode {
	u8 lm;
	u8 medium;
	u16 bit;
	u32 mbps;
} mango_mgmt_ethport_modes[] = {
#define MGMT_X(name, b, mb, lanes, med)                                        \
	{ b, SMI_PORT_MEDIUM_##med, MGMT_LM_##name, mb },
	SMI_PORT_LM_LIST(MGMT_X)
#undef MGMT_X
};

static u8 ethport_port_type(u8 medium)
{
	if (!medium)
		return PORT_OTHER;
	return medium == SMI_PORT_MEDIUM_CR ? PORT_DA : PORT_FIBRE;
}

static u32 ethport_fec_bit(u8 fec)
{
	static const u32 bits[] = {
		[SMI_PORT_FEC_OFF] = ETHTOOL_FEC_OFF,
		[SMI_PORT_FEC_RS528] = ETHTOOL_FEC_RS,
		[SMI_PORT_FEC_RS544] = ETHTOOL_FEC_RS,
	};

	return fec < ARRAY_SIZE(bits) ? bits[fec] : 0;
}

static struct smi_port_cfg
ethport_cfg_of(const struct mango_mgmt_ethport_view *view)
{
	const struct smi_pub_port_status *st = &view->judged.status;

	if (view->placed)
		return st->cfg;
	return (struct smi_port_cfg){ .fec = st->fec,
				      .speed_mbps = st->speed_mbps };
}

static bool
ethport_judged_readable(bool by_status,
			const struct mango_mgmt_ethport_judged *judged)
{
	return by_status && judged->readable;
}

static bool ethport_read(struct mango_mgmt_port *handle,
			 struct mango_mgmt_ethport_view *view)
{
	mango_mgmt_ethport_view(ethport_of(handle), ktime_get_boottime_ns(),
				view);
	return ethport_judged_readable(view->by_status, &view->judged);
}

static int ethport_view_link(const struct mango_mgmt_ethport_view *view,
			     bool *up, u32 *mbps)
{
	if (view->by_status) {
		*up = view->oper == SMI_PORT_OPER_UP;
		*mbps = *up ? view->judged.status.speed_mbps : 0;
		return 0;
	}
	if (view->link_err)
		return view->link_err;
	*up = view->link.up;
	*mbps = *up ? view->link.speed_mbps : 0;
	return 0;
}

static void ethport_modes_fill(const struct mango_mgmt_ethport_view *view,
			       u8 medium, struct ethtool_link_ksettings *ks)
{
	u32 mbps = ethport_cfg_of(view).speed_mbps;
	bool advertised = false;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mango_mgmt_ethport_modes); i++) {
		const struct mango_mgmt_ethport_mode *mode =
			&mango_mgmt_ethport_modes[i];

		if (!(view->record.link_modes & BIT_ULL(mode->lm)))
			continue;
		__set_bit(mode->bit, ks->link_modes.supported);
		if (!advertised && medium && mode->medium == medium &&
		    mode->mbps == mbps) {
			__set_bit(mode->bit, ks->link_modes.advertising);
			advertised = true;
		}
	}
}

static int ethport_get_link_ksettings(struct mango_mgmt_port *handle,
				      struct ethtool_link_ksettings *ks)
{
	const struct smi_pub_port_status *status;
	struct mango_mgmt_ethport_view view;
	u8 medium;
	u32 mbps;
	bool up;
	int ret;

	ks->base.autoneg = AUTONEG_DISABLE;
	ethport_read(handle, &view);
	ret = ethport_view_link(&view, &up, &mbps);
	if (ret)
		return ret;
	ks->base.speed = up ? mbps : SPEED_UNKNOWN;
	ks->base.duplex = up ? DUPLEX_FULL : DUPLEX_UNKNOWN;
	if (!view.by_status) {
		ks->base.port = PORT_OTHER;
		return 0;
	}
	status = &view.judged.status;
	medium = view.oper ? status->medium : 0;
	ks->base.port = ethport_port_type(medium);
	ks->lanes = view.oper ? view.record.lane_cnt : 0;
	ethport_modes_fill(&view, medium, ks);
	return 0;
}

static int ethport_link_req(const struct smi_desc_port *record,
			    const void *params, struct smi_port_config *req)
{
	const struct ethtool_link_ksettings *ks = params;
	u32 mbps = ks->base.speed;

	if (ks->base.autoneg != AUTONEG_DISABLE ||
	    (ks->base.duplex != DUPLEX_FULL &&
	     ks->base.duplex != DUPLEX_UNKNOWN) ||
	    (ks->lanes && ks->lanes != record->lane_cnt))
		return -EINVAL;
	if (mbps == SPEED_UNKNOWN)
		return 0;
	req->change = SMI_PORT_CFG_SPEED;
	req->cfg.speed_mbps = mbps;
	return 0;
}

static int ethport_set_link_ksettings(struct mango_mgmt_port *handle,
				      const void *owner,
				      const struct ethtool_link_ksettings *ks)
{
	return ethport_std_config(ethport_of(handle), owner, ethport_link_req,
				  ks);
}

static void ethport_get_eth_mac_stats(struct mango_mgmt_port *handle,
				      struct ethtool_eth_mac_stats *stats)
{
	MGMT_ETHPORT_FILL(handle, mango_mgmt_ethport_eth_mac_map, NULL, stats);
}

static void
ethport_get_rmon_stats(struct mango_mgmt_port *handle,
		       struct ethtool_rmon_stats *stats,
		       const struct ethtool_rmon_hist_range **ranges)
{
	MGMT_ETHPORT_FILL(handle, mango_mgmt_ethport_rmon_map, NULL, stats);
	*ranges = mango_mgmt_ethport_rmon_ranges;
}

static void ethport_get_pauseparam(struct mango_mgmt_port *handle,
				   struct ethtool_pauseparam *pp)
{
	struct mango_mgmt_ethport_view view;
	u8 pause = 0;

	if (ethport_read(handle, &view))
		pause = ethport_cfg_of(&view).pause &
			(view.record.pause | SMI_PORT_PAUSE_RX);
	pp->autoneg = AUTONEG_DISABLE;
	pp->rx_pause = !!(pause & SMI_PORT_PAUSE_RX);
	pp->tx_pause = !!(pause & SMI_PORT_PAUSE_TX);
}

static int ethport_pause_req(const struct smi_desc_port *record,
			     const void *params, struct smi_port_config *req)
{
	const struct ethtool_pauseparam *pp = params;

	if (pp->autoneg)
		return -EINVAL;
	req->change = SMI_PORT_CFG_PAUSE;
	req->cfg.pause = (pp->rx_pause ? SMI_PORT_PAUSE_RX : 0) |
			 (pp->tx_pause ? SMI_PORT_PAUSE_TX : 0);
	return 0;
}

static int ethport_set_pauseparam(struct mango_mgmt_port *handle,
				  const void *owner,
				  struct ethtool_pauseparam *pp)
{
	return ethport_std_config(ethport_of(handle), owner, ethport_pause_req,
				  pp);
}

static void ethport_get_pause_stats(struct mango_mgmt_port *handle,
				    struct ethtool_pause_stats *stats)
{
	MGMT_ETHPORT_FILL(handle, mango_mgmt_ethport_pause_map, NULL, stats);
}

static int ethport_get_fecparam(struct mango_mgmt_port *handle,
				struct ethtool_fecparam *fp)
{
	struct mango_mgmt_ethport_view view;

	if (!ethport_read(handle, &view))
		return -ENODATA;
	fp->fec = ethport_fec_bit(ethport_cfg_of(&view).fec);
	fp->active_fec = ethport_fec_bit(view.judged.status.fec);
	return 0;
}

static const struct mango_mgmt_ethport_map mango_mgmt_ethport_fec_map[] = {
	MGMT_ETHPORT_MAP(struct ethtool_fec_stats, corrected_blocks.total,
			 MGMT_CELL(fec_rx_corrected_blocks)),
	MGMT_ETHPORT_MAP(struct ethtool_fec_stats, uncorrectable_blocks.total,
			 MGMT_CELL(fec_rx_uncorrectable_blocks)),
#define MGMT_ETHPORT_FEC_BITS(i)                                               \
	MGMT_ETHPORT_MAP(struct ethtool_fec_stats, corrected_bits.lanes[i],    \
			 MGMT_CELL(fec_rx_bit_err_0to1_lane##i),               \
			 MGMT_CELL(fec_rx_bit_err_1to0_lane##i))
	MGMT_ETHPORT_FEC_BITS(0),
	MGMT_ETHPORT_FEC_BITS(1),
	MGMT_ETHPORT_FEC_BITS(2),
	MGMT_ETHPORT_FEC_BITS(3),
#undef MGMT_ETHPORT_FEC_BITS
};

static bool ethport_fec_applies(const struct mango_mgmt_ethport_sample *sample)
{
	return ethport_judged_readable(sample->by_status, &sample->judged) &&
	       ethport_fec_bit(sample->judged.status.fec) == ETHTOOL_FEC_RS;
}

static void ethport_get_fec_stats(struct mango_mgmt_port *handle,
				  struct ethtool_fec_stats *stats)
{
	MGMT_ETHPORT_FILL(handle, mango_mgmt_ethport_fec_map,
			  ethport_fec_applies, stats);
}

static const struct {
	bool known;
	u8 state;
	u8 sub;
} mango_mgmt_ethport_downs[] = {
	[SMI_PORT_DOWN_NO_MODULE] = { true, ETHTOOL_LINK_EXT_STATE_NO_CABLE },
#ifdef MANGO_COMPAT_ETHTOOL_HAS_LINK_EXT_STATE_MODULE
	[SMI_PORT_DOWN_MODULE_NOT_READY] = { true,
					     ETHTOOL_LINK_EXT_STATE_MODULE },
#endif
	[SMI_PORT_DOWN_MODULE_OVERHEAT] = { true,
					    ETHTOOL_LINK_EXT_STATE_OVERHEAT },
	[SMI_PORT_DOWN_NO_SIGNAL] = { true,
				      ETHTOOL_LINK_EXT_STATE_BAD_SIGNAL_INTEGRITY },
	[SMI_PORT_DOWN_FEC_UNALIGNED] = { true,
					  ETHTOOL_LINK_EXT_STATE_LINK_LOGICAL_MISMATCH,
					  ETHTOOL_LINK_EXT_SUBSTATE_LLM_RS_FEC_IS_NOT_LOCKED },
	[SMI_PORT_DOWN_FEC_HI_SER] = { true,
				       ETHTOOL_LINK_EXT_STATE_BAD_SIGNAL_INTEGRITY,
				       ETHTOOL_LINK_EXT_SUBSTATE_BSI_LARGE_NUMBER_OF_PHYSICAL_ERRORS },
	[SMI_PORT_DOWN_NO_BLOCK_LOCK] = { true,
					  ETHTOOL_LINK_EXT_STATE_LINK_LOGICAL_MISMATCH,
					  ETHTOOL_LINK_EXT_SUBSTATE_LLM_PCS_DID_NOT_ACQUIRE_BLOCK_LOCK },
	[SMI_PORT_DOWN_NO_AM_LOCK] = { true,
				       ETHTOOL_LINK_EXT_STATE_LINK_LOGICAL_MISMATCH,
				       ETHTOOL_LINK_EXT_SUBSTATE_LLM_PCS_DID_NOT_ACQUIRE_AM_LOCK },
	[SMI_PORT_DOWN_PCS_UNALIGNED] = { true,
					  ETHTOOL_LINK_EXT_STATE_LINK_LOGICAL_MISMATCH,
					  ETHTOOL_LINK_EXT_SUBSTATE_LLM_PCS_DID_NOT_GET_ALIGN_STATUS },
	[SMI_PORT_DOWN_HI_BER] = { true,
				   ETHTOOL_LINK_EXT_STATE_BAD_SIGNAL_INTEGRITY,
				   ETHTOOL_LINK_EXT_SUBSTATE_BSI_LARGE_NUMBER_OF_PHYSICAL_ERRORS },
};

static int ethport_get_link_ext_state(struct mango_mgmt_port *handle,
				      struct ethtool_link_ext_state_info *info)
{
	struct mango_mgmt_ethport_view view;
	u16 down;

	if (!ethport_read(handle, &view) || !view.oper ||
	    view.oper == SMI_PORT_OPER_UP ||
	    view.oper == SMI_PORT_OPER_DIAGNOSTIC ||
	    !(view.judged.status.valid & SMI_PORT_VALID_DOWN))
		return -ENODATA;
	down = view.judged.status.down;
	if (down >= ARRAY_SIZE(mango_mgmt_ethport_downs) ||
	    !mango_mgmt_ethport_downs[down].known)
		return -ENODATA;
	info->link_ext_state = mango_mgmt_ethport_downs[down].state;
	info->__link_ext_substate = mango_mgmt_ethport_downs[down].sub;
	return 0;
}

static int ethport_get_carrier(struct mango_mgmt_port *handle, u32 *mbps)
{
	struct mango_mgmt_ethport_view view;
	bool up;
	int ret;

	ethport_read(handle, &view);
	ret = ethport_view_link(&view, &up, mbps);
	return ret ? ret : up;
}

static int ethport_get_link_down_events(struct mango_mgmt_port *handle,
					u64 *cnt)
{
	struct mango_mgmt_ethport_view view;

	ethport_read(handle, &view);
	if (!view.by_status || !view.down_has)
		return -ENODATA;
	*cnt = view.link_downs;
	return 0;
}

static int ethport_fec_req(const struct smi_desc_port *record,
			   const void *params, struct smi_port_config *req)
{
	const struct ethtool_fecparam *fp = params;
	u32 rs = record->fec_mask & MGMT_ETHPORT_FEC_RS;
	u8 fec;

	if (fp->fec == ETHTOOL_FEC_OFF)
		fec = SMI_PORT_FEC_OFF;
	else if (fp->fec != ETHTOOL_FEC_RS)
		return -EINVAL;
	else if ((req->cfg.fec == SMI_PORT_FEC_RS528 ||
		  req->cfg.fec == SMI_PORT_FEC_RS544) &&
		 (rs & BIT(req->cfg.fec)))
		fec = req->cfg.fec;
	else if (hweight32(rs) == 1)
		fec = __ffs(rs);
	else
		return -EINVAL;
	req->change = SMI_PORT_CFG_FEC;
	req->cfg.fec = fec;
	return 0;
}

static int ethport_set_fecparam(struct mango_mgmt_port *handle,
				const void *owner, struct ethtool_fecparam *fp)
{
	return ethport_std_config(ethport_of(handle), owner, ethport_fec_req,
				  fp);
}

static int ethport_get_sset_count(struct mango_mgmt_port *handle, int sset)
{
	return sset == ETH_SS_STATS ? ethport_of(handle)->sset.count
				    : -EOPNOTSUPP;
}

static void ethport_get_strings(struct mango_mgmt_port *handle, u32 sset,
				u8 *data)
{
	const struct mango_mgmt_ethport *port = ethport_of(handle);
	unsigned int i;

	if (sset != ETH_SS_STATS)
		return;
	for (i = 0; i < port->sset.count; i++)
		strscpy(data + i * ETH_GSTRING_LEN,
			mango_mgmt_ethport_file_name(port->sset.ids[i]),
			ETH_GSTRING_LEN);
}

static void ethport_get_ethtool_stats(struct mango_mgmt_port *handle,
				      struct ethtool_stats *stats, u64 *data)
{
	const struct mango_mgmt_ethport *port = ethport_of(handle);
	unsigned int seq, i;

	do {
		seq = read_seqbegin(&port->pub_lock);
		for (i = 0; i < port->sset.count; i++)
			ethport_sample_value(&port->pub, port->sset.ids[i],
					     &data[i]);
	} while (read_seqretry(&port->pub_lock, seq));
}

static void ethport_get_stats64(struct mango_mgmt_port *handle,
				struct rtnl_link_stats64 *stats)
{
	MGMT_ETHPORT_FILL(handle, mango_mgmt_ethport_rtnl_map, NULL, stats);
}

const struct mango_mgmt_port_ops mango_mgmt_ethport_ops = {
	.get_link_ksettings = ethport_get_link_ksettings,
	.set_link_ksettings = ethport_set_link_ksettings,
	.get_eth_mac_stats = ethport_get_eth_mac_stats,
	.get_rmon_stats = ethport_get_rmon_stats,
	.get_pauseparam = ethport_get_pauseparam,
	.set_pauseparam = ethport_set_pauseparam,
	.get_pause_stats = ethport_get_pause_stats,
	.get_fecparam = ethport_get_fecparam,
	.set_fecparam = ethport_set_fecparam,
	.get_fec_stats = ethport_get_fec_stats,
	.get_link_ext_state = ethport_get_link_ext_state,
	.get_link_down_events = ethport_get_link_down_events,
	.get_carrier = ethport_get_carrier,
	.get_sset_count = ethport_get_sset_count,
	.get_strings = ethport_get_strings,
	.get_ethtool_stats = ethport_get_ethtool_stats,
	.get_stats64 = ethport_get_stats64,
	.claim_control = ethport_claim_control,
	.release_control = ethport_release_control,
};
