/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef MANGO_MGMT_ETHPORT_VOCAB_H
#define MANGO_MGMT_ETHPORT_VOCAB_H

#include <linux/bits.h>

#define MGMT_ETHPORT_F_SSET BIT(0)
#define MGMT_ETHPORT_F_LANE BIT(1)

#define MGMT_ETHPORT_VOCAB(X)                                                  \
	X(mac_tx_total_bytes, MGMT_ETHPORT_F_SSET)                             \
	X(mac_tx_total_good_bytes, 0)                                          \
	X(mac_tx_total_packets, MGMT_ETHPORT_F_SSET)                           \
	X(mac_tx_frames_ok, 0)                                                 \
	X(mac_tx_frame_error, 0)                                               \
	X(mac_tx_bad_fcs, MGMT_ETHPORT_F_SSET)                                 \
	X(mac_tx_packet_64, 0)                                                 \
	X(mac_tx_packet_65_127, 0)                                             \
	X(mac_tx_packet_128_255, 0)                                            \
	X(mac_tx_packet_256_511, 0)                                            \
	X(mac_tx_packet_512_1023, 0)                                           \
	X(mac_tx_packet_1024_1518, 0)                                          \
	X(mac_tx_packet_1519_1522, MGMT_ETHPORT_F_SSET)                        \
	X(mac_tx_packet_1523_1548, MGMT_ETHPORT_F_SSET)                        \
	X(mac_tx_packet_1549_2047, MGMT_ETHPORT_F_SSET)                        \
	X(mac_tx_packet_2048_4095, 0)                                          \
	X(mac_tx_packet_4096_8191, 0)                                          \
	X(mac_tx_packet_8192_9215, 0)                                          \
	X(mac_tx_packet_large, MGMT_ETHPORT_F_SSET)                            \
	X(mac_tx_unicast, MGMT_ETHPORT_F_SSET)                                 \
	X(mac_tx_multicast_frames_ok, 0)                                       \
	X(mac_tx_broadcast_frames_ok, 0)                                       \
	X(mac_tx_vlan, MGMT_ETHPORT_F_SSET)                                    \
	X(mac_tx_pause_frames, 0)                                              \
	X(mac_tx_pfc_frames, MGMT_ETHPORT_F_SSET)                              \
	X(mac_tx_cycles, 0)                                                    \
	X(mac_rx_total_bytes, MGMT_ETHPORT_F_SSET)                             \
	X(mac_rx_total_good_bytes, 0)                                          \
	X(mac_rx_total_packets, MGMT_ETHPORT_F_SSET)                           \
	X(mac_rx_frames_ok, 0)                                                 \
	X(mac_rx_packet_small, MGMT_ETHPORT_F_SSET)                            \
	X(mac_rx_bad_code, MGMT_ETHPORT_F_SSET)                                \
	X(mac_rx_bad_fcs, MGMT_ETHPORT_F_SSET)                                 \
	X(mac_rx_packet_bad_fcs, 0)                                            \
	X(mac_rx_stomped_fcs, MGMT_ETHPORT_F_SSET)                             \
	X(mac_rx_truncated, MGMT_ETHPORT_F_SSET)                               \
	X(mac_rx_packet_64, 0)                                                 \
	X(mac_rx_packet_65_127, 0)                                             \
	X(mac_rx_packet_128_255, 0)                                            \
	X(mac_rx_packet_256_511, 0)                                            \
	X(mac_rx_packet_512_1023, 0)                                           \
	X(mac_rx_packet_1024_1518, 0)                                          \
	X(mac_rx_packet_1519_1522, MGMT_ETHPORT_F_SSET)                        \
	X(mac_rx_packet_1523_1548, MGMT_ETHPORT_F_SSET)                        \
	X(mac_rx_packet_1549_2047, MGMT_ETHPORT_F_SSET)                        \
	X(mac_rx_packet_2048_4095, 0)                                          \
	X(mac_rx_packet_4096_8191, 0)                                          \
	X(mac_rx_packet_8192_9215, 0)                                          \
	X(mac_rx_toolong, MGMT_ETHPORT_F_SSET)                                 \
	X(mac_rx_packet_large, MGMT_ETHPORT_F_SSET)                            \
	X(mac_rx_jabber, MGMT_ETHPORT_F_SSET)                                  \
	X(mac_rx_oversize, MGMT_ETHPORT_F_SSET)                                \
	X(mac_rx_unicast, MGMT_ETHPORT_F_SSET)                                 \
	X(mac_rx_multicast, 0)                                                 \
	X(mac_rx_broadcast, 0)                                                 \
	X(mac_rx_vlan, MGMT_ETHPORT_F_SSET)                                    \
	X(mac_rx_pause_frames, 0)                                              \
	X(mac_rx_pfc_frames, MGMT_ETHPORT_F_SSET)                              \
	X(mac_rx_in_range_length_errors, 0)                                    \
	X(mac_rx_cycles, 0)                                                    \
	X(pcs_tx_bad_code, MGMT_ETHPORT_F_SSET)                                \
	X(pcs_tx_cycles, 0)                                                    \
	X(pcs_rx_bip_err_lane0, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane1, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane2, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane3, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane4, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane5, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane6, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane7, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane8, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane9, MGMT_ETHPORT_F_SSET)                           \
	X(pcs_rx_bip_err_lane10, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane11, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane12, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane13, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane14, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane15, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane16, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane17, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane18, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_bip_err_lane19, MGMT_ETHPORT_F_SSET)                          \
	X(pcs_rx_framing_err_lane0, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane1, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane2, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane3, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane4, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane5, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane6, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane7, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane8, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane9, MGMT_ETHPORT_F_SSET)                       \
	X(pcs_rx_framing_err_lane10, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane11, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane12, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane13, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane14, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane15, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane16, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane17, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane18, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_framing_err_lane19, MGMT_ETHPORT_F_SSET)                      \
	X(pcs_rx_bad_code, MGMT_ETHPORT_F_SSET)                                \
	X(fec_rx_codewords, MGMT_ETHPORT_F_SSET)                               \
	X(fec_rx_corrected_blocks, 0)                                          \
	X(fec_rx_uncorrectable_blocks, 0)                                      \
	X(fec_rx_codewords_bh, 0)                                              \
	X(fec_rx_corrected_blocks_bh, 0)                                       \
	X(fec_rx_uncorrectable_blocks_bh, 0)                                   \
	X(fec_rx_bit_err_0to1_lane0,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_0to1_lane1,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_0to1_lane2,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_0to1_lane3,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_1to0_lane0,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_1to0_lane1,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_1to0_lane2,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_bit_err_1to0_lane3,                                           \
	  MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)                           \
	X(fec_rx_symbol_err_lane0, MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)  \
	X(fec_rx_symbol_err_lane1, MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)  \
	X(fec_rx_symbol_err_lane2, MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)  \
	X(fec_rx_symbol_err_lane3, MGMT_ETHPORT_F_SSET | MGMT_ETHPORT_F_LANE)  \
	X(pcs_rx_cycles, 0)

#define MGMT_ETHPORT_X_CELL(name, flags) MGMT_ETHPORT_CELL_##name,
enum mango_mgmt_ethport_cell {
	MGMT_ETHPORT_VOCAB(MGMT_ETHPORT_X_CELL) MGMT_ETHPORT_NCELLS
};
#undef MGMT_ETHPORT_X_CELL

#endif
