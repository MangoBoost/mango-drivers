// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/preempt.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/timekeeping.h>

#include "dcmac.h"
#include "dcmac_regs_r1.h"

static const struct {
	u16 tick, cycles, mode;
	u32 by_reg;
} dcmac_dir[MGMT_ETHPORT_NDIR] = {
	[MGMT_ETHPORT_RX] = { MGMT_DCMAC_TICK_RX, MGMT_DCMAC_CYCLES_RX,
			      MGMT_DCMAC_MODE_RX, MGMT_DCMAC_RX_BY_REG },
	[MGMT_ETHPORT_TX] = { MGMT_DCMAC_TICK_TX, MGMT_DCMAC_CYCLES_TX,
			      MGMT_DCMAC_MODE_TX, MGMT_DCMAC_TX_BY_REG },
};

#define MGMT_DCMAC_HZ 781250000ULL
#define MGMT_DCMAC_PPM 200
#define MGMT_DCMAC_JITTER_NS 1000000ULL
#define MGMT_DCMAC_STAMP_MAX_NS 50000ULL
#define MGMT_DCMAC_STALE_NS (3600ULL * NSEC_PER_SEC)
#define MGMT_DCMAC_RESYNC_WARN 5
#define MGMT_DCMAC_HZ_MIN                                                      \
	(MGMT_DCMAC_HZ - MGMT_DCMAC_HZ * MGMT_DCMAC_PPM / 1000000)
#define MGMT_DCMAC_HZ_MAX                                                      \
	(MGMT_DCMAC_HZ + MGMT_DCMAC_HZ * MGMT_DCMAC_PPM / 1000000)
#define MGMT_DCMAC_NARROW_BITS ((177 + 20) * 8ULL)

#define DCMAC_RX(name, off, width)                                             \
	{                                                                      \
		MGMT_ETHPORT_CELL_##name, off, width, MGMT_ETHPORT_RX          \
	}
#define DCMAC_TX(name, off, width)                                             \
	{                                                                      \
		MGMT_ETHPORT_CELL_##name, off, width, MGMT_ETHPORT_TX          \
	}

static const struct mango_mgmt_mac_cell dcmac_cells[] = {
	DCMAC_TX(mac_tx_total_bytes, 0x200, 53),
	DCMAC_TX(mac_tx_total_good_bytes, 0x208, 53),
	DCMAC_TX(mac_tx_total_packets, 0x210, 47),
	DCMAC_TX(mac_tx_frames_ok, 0x218, 47),
	DCMAC_TX(mac_tx_frame_error, 0x220, 47),
	DCMAC_TX(mac_tx_bad_fcs, 0x228, 47),
	DCMAC_TX(mac_tx_packet_64, 0x230, 47),
	DCMAC_TX(mac_tx_packet_65_127, 0x238, 46),
	DCMAC_TX(mac_tx_packet_128_255, 0x240, 45),
	DCMAC_TX(mac_tx_packet_256_511, 0x248, 44),
	DCMAC_TX(mac_tx_packet_512_1023, 0x250, 43),
	DCMAC_TX(mac_tx_packet_1024_1518, 0x258, 42),
	DCMAC_TX(mac_tx_packet_1519_1522, 0x260, 42),
	DCMAC_TX(mac_tx_packet_1523_1548, 0x268, 42),
	DCMAC_TX(mac_tx_packet_1549_2047, 0x270, 41),
	DCMAC_TX(mac_tx_packet_2048_4095, 0x278, 40),
	DCMAC_TX(mac_tx_packet_4096_8191, 0x280, 39),
	DCMAC_TX(mac_tx_packet_8192_9215, 0x288, 39),
	DCMAC_TX(mac_tx_packet_large, 0x290, 32),
	DCMAC_TX(mac_tx_unicast, 0x298, 47),
	DCMAC_TX(mac_tx_multicast_frames_ok, 0x2A0, 47),
	DCMAC_TX(mac_tx_broadcast_frames_ok, 0x2A8, 47),
	DCMAC_TX(mac_tx_vlan, 0x2B0, 47),
	DCMAC_TX(mac_tx_pause_frames, 0x2B8, 47),
	DCMAC_TX(mac_tx_pfc_frames, 0x2C0, 47),
	DCMAC_TX(mac_tx_cycles, MGMT_DCMAC_CYCLES_TX, MGMT_DCMAC_CYCLES_WIDTH),
	DCMAC_RX(mac_rx_total_bytes, 0x400, 53),
	DCMAC_RX(mac_rx_total_good_bytes, 0x408, 53),
	DCMAC_RX(mac_rx_total_packets, 0x410, 47),
	DCMAC_RX(mac_rx_frames_ok, 0x418, 47),
	DCMAC_RX(mac_rx_packet_small, 0x420, 47),
	DCMAC_RX(mac_rx_bad_code, 0x428, 50),
	DCMAC_RX(mac_rx_bad_fcs, 0x430, 47),
	DCMAC_RX(mac_rx_packet_bad_fcs, 0x438, 47),
	DCMAC_RX(mac_rx_stomped_fcs, 0x440, 47),
	DCMAC_RX(mac_rx_truncated, 0x448, 47),
	DCMAC_RX(mac_rx_packet_64, 0x450, 47),
	DCMAC_RX(mac_rx_packet_65_127, 0x458, 46),
	DCMAC_RX(mac_rx_packet_128_255, 0x460, 45),
	DCMAC_RX(mac_rx_packet_256_511, 0x468, 44),
	DCMAC_RX(mac_rx_packet_512_1023, 0x470, 43),
	DCMAC_RX(mac_rx_packet_1024_1518, 0x478, 42),
	DCMAC_RX(mac_rx_packet_1519_1522, 0x480, 42),
	DCMAC_RX(mac_rx_packet_1523_1548, 0x488, 42),
	DCMAC_RX(mac_rx_packet_1549_2047, 0x490, 41),
	DCMAC_RX(mac_rx_packet_2048_4095, 0x498, 40),
	DCMAC_RX(mac_rx_packet_4096_8191, 0x4A0, 39),
	DCMAC_RX(mac_rx_packet_8192_9215, 0x4A8, 39),
	DCMAC_RX(mac_rx_toolong, 0x4B0, 32),
	DCMAC_RX(mac_rx_packet_large, 0x4B8, 32),
	DCMAC_RX(mac_rx_jabber, 0x4C0, 32),
	DCMAC_RX(mac_rx_oversize, 0x4C8, 32),
	DCMAC_RX(mac_rx_unicast, 0x4D0, 47),
	DCMAC_RX(mac_rx_multicast, 0x4D8, 47),
	DCMAC_RX(mac_rx_broadcast, 0x4E0, 47),
	DCMAC_RX(mac_rx_vlan, 0x4E8, 47),
	DCMAC_RX(mac_rx_pause_frames, 0x4F0, 47),
	DCMAC_RX(mac_rx_pfc_frames, 0x4F8, 47),
	DCMAC_RX(mac_rx_in_range_length_errors, 0x500, 47),
	DCMAC_RX(mac_rx_cycles, MGMT_DCMAC_CYCLES_RX, MGMT_DCMAC_CYCLES_WIDTH),
	DCMAC_TX(pcs_tx_bad_code, 0x900, 53),
	DCMAC_TX(pcs_tx_cycles, 0x908, 46),
	DCMAC_RX(pcs_rx_bip_err_lane0, 0xD00, 53),
	DCMAC_RX(pcs_rx_bip_err_lane1, 0xD08, 53),
	DCMAC_RX(pcs_rx_bip_err_lane2, 0xD10, 53),
	DCMAC_RX(pcs_rx_bip_err_lane3, 0xD18, 53),
	DCMAC_RX(pcs_rx_bip_err_lane4, 0xD20, 53),
	DCMAC_RX(pcs_rx_bip_err_lane5, 0xD28, 53),
	DCMAC_RX(pcs_rx_bip_err_lane6, 0xD30, 53),
	DCMAC_RX(pcs_rx_bip_err_lane7, 0xD38, 53),
	DCMAC_RX(pcs_rx_bip_err_lane8, 0xD40, 53),
	DCMAC_RX(pcs_rx_bip_err_lane9, 0xD48, 53),
	DCMAC_RX(pcs_rx_bip_err_lane10, 0xD50, 53),
	DCMAC_RX(pcs_rx_bip_err_lane11, 0xD58, 53),
	DCMAC_RX(pcs_rx_bip_err_lane12, 0xD60, 53),
	DCMAC_RX(pcs_rx_bip_err_lane13, 0xD68, 53),
	DCMAC_RX(pcs_rx_bip_err_lane14, 0xD70, 53),
	DCMAC_RX(pcs_rx_bip_err_lane15, 0xD78, 53),
	DCMAC_RX(pcs_rx_bip_err_lane16, 0xD80, 53),
	DCMAC_RX(pcs_rx_bip_err_lane17, 0xD88, 53),
	DCMAC_RX(pcs_rx_bip_err_lane18, 0xD90, 53),
	DCMAC_RX(pcs_rx_bip_err_lane19, 0xD98, 53),
	DCMAC_RX(pcs_rx_framing_err_lane0, 0xDA0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane1, 0xDA8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane2, 0xDB0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane3, 0xDB8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane4, 0xDC0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane5, 0xDC8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane6, 0xDD0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane7, 0xDD8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane8, 0xDE0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane9, 0xDE8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane10, 0xDF0, 53),
	DCMAC_RX(pcs_rx_framing_err_lane11, 0xDF8, 53),
	DCMAC_RX(pcs_rx_framing_err_lane12, 0xE00, 53),
	DCMAC_RX(pcs_rx_framing_err_lane13, 0xE08, 53),
	DCMAC_RX(pcs_rx_framing_err_lane14, 0xE10, 53),
	DCMAC_RX(pcs_rx_framing_err_lane15, 0xE18, 53),
	DCMAC_RX(pcs_rx_framing_err_lane16, 0xE20, 53),
	DCMAC_RX(pcs_rx_framing_err_lane17, 0xE28, 53),
	DCMAC_RX(pcs_rx_framing_err_lane18, 0xE30, 53),
	DCMAC_RX(pcs_rx_framing_err_lane19, 0xE38, 53),
	DCMAC_RX(pcs_rx_bad_code, 0xE40, 53),
	DCMAC_RX(fec_rx_codewords, 0xE48, 53),
	DCMAC_RX(fec_rx_corrected_blocks, 0xE50, 53),
	DCMAC_RX(fec_rx_uncorrectable_blocks, 0xE58, 53),
	DCMAC_RX(fec_rx_codewords_bh, 0xE60, 53),
	DCMAC_RX(fec_rx_corrected_blocks_bh, 0xE68, 53),
	DCMAC_RX(fec_rx_uncorrectable_blocks_bh, 0xE70, 53),
	DCMAC_RX(fec_rx_bit_err_0to1_lane0, 0xE78, 53),
	DCMAC_RX(fec_rx_bit_err_0to1_lane1, 0xE80, 53),
	DCMAC_RX(fec_rx_bit_err_0to1_lane2, 0xE88, 53),
	DCMAC_RX(fec_rx_bit_err_0to1_lane3, 0xE90, 53),
	DCMAC_RX(fec_rx_bit_err_1to0_lane0, 0xE98, 53),
	DCMAC_RX(fec_rx_bit_err_1to0_lane1, 0xEA0, 53),
	DCMAC_RX(fec_rx_bit_err_1to0_lane2, 0xEA8, 53),
	DCMAC_RX(fec_rx_bit_err_1to0_lane3, 0xEB0, 53),
	DCMAC_RX(fec_rx_symbol_err_lane0, 0xEB8, 53),
	DCMAC_RX(fec_rx_symbol_err_lane1, 0xEC0, 53),
	DCMAC_RX(fec_rx_symbol_err_lane2, 0xEC8, 53),
	DCMAC_RX(fec_rx_symbol_err_lane3, 0xED0, 53),
	DCMAC_RX(pcs_rx_cycles, 0xED8, 46),
};

bool mango_mgmt_dcmac_answered(u32 low_word, u32 high_word, u8 width)
{
	return low_word != MGMT_DCMAC_NO_ANSWER &&
	       (width <= 32 || !(high_word & ~GENMASK(width - 33, 0)));
}

static bool dcmac_read(void __iomem *blk, u16 off, u8 width, u64 *val)
{
	u32 low_word = readl(blk + off),
	    high_word = width > 32 ? readl(blk + off + 4) : 0;

	*val = (u64)high_word << 32 | low_word;
	return mango_mgmt_dcmac_answered(low_word, high_word, width);
}

static u64 dcmac_cycles(void __iomem *blk, enum mango_mgmt_ethport_dir dir)
{
	u64 val;

	return dcmac_read(blk, dcmac_dir[dir].cycles, MGMT_DCMAC_CYCLES_WIDTH,
			  &val)
		       ? val
		       : 0;
}

static u64 dcmac_window(u64 prev_pre_ns, u64 prev_post_ns, u64 pre_ns,
			u64 post_ns, u64 *cycles_min, u64 *cycles_max)
{
	s64 span_min_ns =
		(s64)(pre_ns - prev_post_ns) - (s64)MGMT_DCMAC_JITTER_NS;
	u64 span_max_ns = post_ns - prev_pre_ns + MGMT_DCMAC_JITTER_NS;

	*cycles_min = 0;
	if (span_min_ns > 0)
		*cycles_min = mul_u64_u64_div_u64(
			span_min_ns, MGMT_DCMAC_HZ_MIN, NSEC_PER_SEC);
	*cycles_max = 1 + mul_u64_u64_div_u64(span_max_ns, MGMT_DCMAC_HZ_MAX,
					      NSEC_PER_SEC);
	return span_max_ns;
}

u64 mango_mgmt_dcmac_pick_delay(
	const struct mango_mgmt_dcmac_unit units[MGMT_ETHPORT_NDIR], u64 now_ns)
{
	u64 write_ns = now_ns;
	int pass, dir;

	for (pass = 0; pass < MGMT_ETHPORT_NDIR; pass++) {
		bool moved = false;

		for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++) {
			const struct mango_mgmt_dcmac_unit *unit = &units[dir];
			u64 cycles_min, cycles_max, top = 0;

			if (!unit->post_ns)
				continue;
			dcmac_window(unit->pre_ns, unit->post_ns, write_ns,
				     write_ns + MGMT_DCMAC_STAMP_MAX_NS,
				     &cycles_min, &cycles_max);
			if (unit->cycles_max &&
			    cycles_min <= unit->cycles_max &&
			    cycles_max >= unit->cycles_min)
				top = unit->cycles_max;
			if (unit->cycles >= cycles_min &&
			    unit->cycles <= cycles_max)
				top = max(top, unit->cycles);
			if (!top)
				continue;
			write_ns = max(write_ns,
				       unit->post_ns + MGMT_DCMAC_JITTER_NS +
					       mul_u64_u64_div_u64(
						       top + 1, NSEC_PER_SEC,
						       MGMT_DCMAC_HZ_MIN) +
					       1);
			moved = true;
		}
		if (!moved)
			break;
	}
	return write_ns - now_ns;
}

static bool mango_mgmt_dcmac_candidate(const struct mango_mgmt_dcmac_unit *unit,
				       const struct mango_mgmt_dcmac_obs *obs)
{
	u64 cycles_min, cycles_max;

	if (!unit->post_ns || !obs->stamp_ok)
		return false;
	dcmac_window(unit->pre_ns, unit->post_ns, obs->pre_ns, obs->post_ns,
		     &cycles_min, &cycles_max);
	if (unit->cycles_max && cycles_min <= unit->cycles_max &&
	    cycles_max >= unit->cycles_min)
		return false;
	if (unit->cycles >= cycles_min && unit->cycles <= cycles_max)
		return false;
	return obs->cycles_before_read >= cycles_min &&
	       obs->cycles_before_read <= cycles_max;
}

static bool dcmac_key_eq(const struct mango_mgmt_ethport_key *key,
			 const struct mango_mgmt_ethport_key *other)
{
	return key->gen == other->gen && key->reset_seq == other->reset_seq &&
	       key->config_seq == other->config_seq;
}

static bool dcmac_key_settled(const struct mango_mgmt_ethport_key *key)
{
	return key->ready && !(key->reset_seq & 1) && !(key->config_seq & 1);
}

enum mango_mgmt_dcmac_verdict
mango_mgmt_dcmac_judge(struct mango_mgmt_dcmac_unit *unit,
		       const struct mango_mgmt_dcmac_obs *obs)
{
	bool first = !unit->post_ns;
	bool cand = !first && mango_mgmt_dcmac_candidate(unit, obs) &&
		    obs->cycles_after_read == obs->cycles_before_read;
	u64 cycles_min = 0, cycles_max = 0, span_max_ns = 0;
	enum mango_mgmt_dcmac_verdict verdict;

	if (!first)
		span_max_ns =
			dcmac_window(unit->pre_ns, unit->post_ns, obs->pre_ns,
				     obs->post_ns, &cycles_min, &cycles_max);

	if (first)
		verdict = MGMT_DCMAC_GAP_BOUNDARY;
	else if (!cand)
		verdict = MGMT_DCMAC_GAP_UNDECIDED;
	else if (unit->state != MGMT_DCMAC_RUN ||
		 obs->now_ns - unit->mark_ns > MGMT_DCMAC_STALE_NS)
		verdict = MGMT_DCMAC_GAP_BOUNDARY;
	else if (!dcmac_key_eq(&obs->key_before, &obs->key_after) ||
		 !dcmac_key_eq(&unit->key, &obs->key_before) ||
		 !dcmac_key_settled(&obs->key_before) ||
		 !dcmac_key_settled(&obs->key_after))
		verdict = MGMT_DCMAC_GAP_KEY;
	else if (!obs->answered)
		verdict = MGMT_DCMAC_GAP_UNREAD;
	else
		verdict = MGMT_DCMAC_ACCEPT;

	unit->pre_ns = obs->pre_ns;
	unit->post_ns = obs->post_ns;
	unit->cycles = obs->cycles_before_read;
	unit->cycles_min = cycles_min;
	unit->cycles_max = cycles_max;
	unit->span_max_ns = span_max_ns;
	if (first || cand) {
		unit->key = obs->key_before;
		unit->mark_ns = obs->now_ns;
		unit->state = MGMT_DCMAC_RUN;
		unit->undecided = 0;
		if (verdict == MGMT_DCMAC_ACCEPT)
			unit->accept_ns = obs->now_ns;
	} else {
		unit->state = MGMT_DCMAC_RESYNC;
		unit->undecided++;
	}
	return verdict;
}

static void dcmac_rebase(struct mango_mgmt_dcmac_port *dcmac)
{
	int dir;

	for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++) {
		u64 accept_ns = dcmac->unit[dir].accept_ns;

		memset(&dcmac->unit[dir], 0, sizeof(dcmac->unit[dir]));
		dcmac->unit[dir].accept_ns = accept_ns;
	}
	dcmac->mode_bad = false;
}

static bool dcmac_mode_ok(struct mango_mgmt_ethport *port, void __iomem *blk)
{
	u32 rx = readl(blk + dcmac_dir[MGMT_ETHPORT_RX].mode);
	u32 tx = readl(blk + dcmac_dir[MGMT_ETHPORT_TX].mode);
	struct mango_mgmt_dcmac_port *dcmac = &port->dcmac;
	int dir;

	if (rx != U32_MAX && tx != U32_MAX &&
	    (rx & dcmac_dir[MGMT_ETHPORT_RX].by_reg) &&
	    (tx & dcmac_dir[MGMT_ETHPORT_TX].by_reg)) {
		dcmac->mode_bad = false;
		return true;
	}

	if (!dcmac->mode_bad)
		dev_warn(
			port->set->dev,
			"hw_port %u: DCMAC port %u does not tick by register (rx_mode 0x%08x tx_mode 0x%08x)",
			port->place.hw_port, port->place.mac_first_client, rx,
			tx);
	dcmac->mode_bad = true;
	for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++)
		if (dcmac->unit[dir].post_ns)
			dcmac->unit[dir].state = MGMT_DCMAC_RESYNC;
	return false;
}

static bool dcmac_cell_in(const struct mango_mgmt_ethport *port,
			  const struct mango_mgmt_mac_cell *cell,
			  enum mango_mgmt_ethport_dir dir)
{
	return cell->dir == dir && ethport_cell_open(port, cell->id);
}

static bool dcmac_read_cells(struct mango_mgmt_ethport *port, void __iomem *blk,
			     enum mango_mgmt_ethport_dir dir)
{
	bool answered = true;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(dcmac_cells); i++) {
		const struct mango_mgmt_mac_cell *cell = &dcmac_cells[i];

		if (dcmac_cell_in(port, cell, dir))
			answered &= dcmac_read(blk, cell->off, cell->width,
					       &port->dcmac.snap[cell->id]);
	}
	return answered;
}

static void dcmac_accept(struct mango_mgmt_ethport *port,
			 enum mango_mgmt_ethport_dir dir, u64 span_max_ns,
			 bool fec_live)
{
	u64 narrow_ns = div_u64(U32_MAX * MGMT_DCMAC_NARROW_BITS * 1000,
				port->set->layout.max_speed_mbps);
	bool narrow = false;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(dcmac_cells); i++) {
		const struct mango_mgmt_mac_cell *cell = &dcmac_cells[i];

		if (!dcmac_cell_in(port, cell, dir) ||
		    (!fec_live && (mango_mgmt_ethport_cell_flags[cell->id] &
				   MGMT_ETHPORT_F_LANE)))
			continue;
		port->store.val[cell->id] += port->dcmac.snap[cell->id];
		set_bit(cell->id, port->store.has);
		narrow |= cell->width == 32;
	}
	if (narrow && span_max_ns > narrow_ns)
		port->store.lower_bound++;
}

static void dcmac_store_age(struct mango_mgmt_ethport *port)
{
	u64 oldest = U64_MAX;
	int dir;

	for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++) {
		u64 accept_ns = port->dcmac.unit[dir].accept_ns;

		if (!accept_ns) {
			oldest = 0;
			break;
		}
		oldest = min(oldest, accept_ns);
	}
	port->store.accept_ns = oldest;
}

void mango_mgmt_dcmac_account(struct mango_mgmt_ethport *port,
			      enum mango_mgmt_ethport_dir dir,
			      enum mango_mgmt_dcmac_verdict verdict,
			      u64 span_max_ns, bool fec_live)
{
	if (verdict == MGMT_DCMAC_ACCEPT)
		dcmac_accept(port, dir, span_max_ns, fec_live);
	else
		port->store.gaps++;
	dcmac_store_age(port);
}

static bool dcmac_collect(struct mango_mgmt_ethport *port, void __iomem *win)
{
	void __iomem *blk =
		win + MGMT_DCMAC_PORT_BLOCK(port->place.mac_first_client);
	struct mango_mgmt_dcmac_port *dcmac = &port->dcmac;
	struct mango_mgmt_dcmac_obs obs[MGMT_ETHPORT_NDIR];
	struct mango_mgmt_ethport_key key_before;
	u64 delay, pre, post;
	int dir;

	if (port->rebase) {
		dcmac_rebase(dcmac);
		port->rebase = false;
	}

	delay = mango_mgmt_dcmac_pick_delay(dcmac->unit, ktime_get_raw_ns());
	if (delay) {
		u64 us = div_u64(delay, NSEC_PER_USEC) + 1;

		usleep_range(us, us + 100);
	}

	mango_mgmt_ethport_observe(port, &key_before);
	if (!dcmac_key_settled(&key_before) || !dcmac_mode_ok(port, blk))
		return false;

	preempt_disable();
	pre = ktime_get_raw_ns();
	writel(1, blk + dcmac_dir[MGMT_ETHPORT_RX].tick);
	writel(1, blk + dcmac_dir[MGMT_ETHPORT_TX].tick);
	readl(win + MGMT_ETHPORT_MAC_REVISION);
	post = ktime_get_raw_ns();
	preempt_enable();

	usleep_range(MGMT_DCMAC_WAIT_US,
		     MGMT_DCMAC_WAIT_US + MGMT_DCMAC_WAIT_US / 8);

	for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++) {
		obs[dir].pre_ns = pre;
		obs[dir].post_ns = post;
		obs[dir].stamp_ok = post - pre <= MGMT_DCMAC_STAMP_MAX_NS;
		obs[dir].key_before = key_before;
		obs[dir].cycles_before_read = dcmac_cycles(blk, dir);
	}

	for (dir = 0; dir < MGMT_ETHPORT_NDIR; dir++) {
		struct mango_mgmt_dcmac_unit *unit = &dcmac->unit[dir];
		enum mango_mgmt_dcmac_verdict verdict;
		bool fec_live;

		obs[dir].cycles_after_read = obs[dir].cycles_before_read;
		obs[dir].answered = true;
		if (mango_mgmt_dcmac_candidate(unit, &obs[dir])) {
			obs[dir].answered = dcmac_read_cells(port, blk, dir);
			obs[dir].cycles_after_read = dcmac_cycles(blk, dir);
		}
		mango_mgmt_ethport_observe(port, &obs[dir].key_after);
		obs[dir].now_ns = ktime_get_boottime_ns();

		fec_live = unit->key.fec_live && obs[dir].key_before.fec_live &&
			   obs[dir].key_after.fec_live;
		verdict = mango_mgmt_dcmac_judge(unit, &obs[dir]);
		mango_mgmt_dcmac_account(port, dir, verdict, unit->span_max_ns,
					 fec_live);
		if (unit->undecided == MGMT_DCMAC_RESYNC_WARN)
			dev_warn(
				port->set->dev,
				"hw_port %u %s: %u ticks in a row did not match their interval",
				port->place.hw_port,
				dir == MGMT_ETHPORT_RX ? "rx" : "tx",
				unit->undecided);
	}
	return true;
}

static bool dcmac_place(const struct smi_desc_port *record,
			struct mango_mgmt_ethport_place *place)
{
	if (record->mac_mode != SMI_DCMAC_MODE_FIXED_E ||
	    !record->mac_clients ||
	    record->mac_first_client + record->mac_clients > MGMT_DCMAC_CLIENTS)
		return false;
	place->mac_first_client = record->mac_first_client;
	place->mac_clients = record->mac_clients;
	place->lane_cells = (record->fec_mask & MGMT_ETHPORT_FEC_RS) &&
			    record->mac_clients == 1;
	return true;
}

static const struct mango_mgmt_mac_regs dcmac_regs[] = {
	{ MGMT_DCMAC_REVISION_KNOWN, dcmac_regs_r1, ARRAY_SIZE(dcmac_regs_r1) },
};

const struct mango_mgmt_mac mango_mgmt_mac_dcmac = {
	.type = "dcmac",
	.desc_type = SMI_PORT_MAC_DCMAC,
	.window = SZ_1M,
	.cells = dcmac_cells,
	.ncells = ARRAY_SIZE(dcmac_cells),
	.cells_rev = MGMT_DCMAC_REVISION_KNOWN,
	.regs = dcmac_regs,
	.nregs = ARRAY_SIZE(dcmac_regs),
	.collect = dcmac_collect,
	.place = dcmac_place,
};
