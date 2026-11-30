/* SPDX-License-Identifier: GPL-2.0 OR BSD-2-Clause */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_ABI_V2_H
#define SMI_ABI_V2_H

#include "contract/smi/smi_abi.h"

enum smi_scope {
	SMI_SCOPE_KERNEL = 0,
	SMI_SCOPE_CONFIG = 1,
	SMI_SCOPE_DEBUG_READ = 2,
	SMI_SCOPE_DEBUG_WRITE = 3,
	SMI_SCOPE_DEBUG_FULL = 4,
};

struct smi_desc_verb {
	u16 opcode;
	u8 scope;
	u8 rsvd0;
	u32 timeout_ms;
	u16 args_len;
	u16 rsvd1;
	u32 in_max;
	u32 out_max;
	u32 off_align;
};

#define SMI_DESC_VERB_MIN_BYTES 24u
static_assert(offsetofend(struct smi_desc_verb, off_align) == SMI_DESC_VERB_MIN_BYTES, "Verb's min bytes");
static_assert(sizeof(struct smi_desc_verb) == SMI_DESC_VERB_MIN_BYTES, "Verb");
#define SMI_DESC_VERB_KEY_BYTES offsetofend(struct smi_desc_verb, opcode)

static inline u64 smi_verb_need(const struct smi_desc_verb *verb)
{
	const u64 in = (u64)verb->args_len + verb->in_max;

	return (in > verb->out_max) ? in : verb->out_max;
}

#define SMI_PORT_MAX 8u

#define SMI_PORT_MAC_LIST(X)                                              \
	X(NONE, 0) \
	X(DCMAC, 1)

#define SMI_X(name, v) SMI_PORT_MAC_##name = (v),
enum smi_port_mac { SMI_PORT_MAC_LIST(SMI_X) };

#undef SMI_X

enum smi_dcmac_mode {
	SMI_DCMAC_MODE_FIXED_E = 1,
};

#define SMI_PORT_SPEED_LIST(X) \
	X(100G, 0, 100000)     \
	X(200G, 1, 200000)     \
	X(400G, 2, 400000)

#define SMI_X(name, bit, mbps) SMI_PORT_SPEED_##name##_BIT = (bit),
enum smi_port_speed { SMI_PORT_SPEED_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_FEC_LIST(X)                     \
	X(OFF, 1)                                \
	X(RS528, 2) \
	X(RS544, 3)

#define SMI_X(name, v) SMI_PORT_FEC_##name = (v),
enum smi_port_fec { SMI_PORT_FEC_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_MEDIUM_LIST(X)     \
	X(CR, 1) \
	X(SR, 2)                    \
	X(DR, 3)                    \
	X(FR, 4)                    \
	X(LR, 5)

#define SMI_X(name, v) SMI_PORT_MEDIUM_##name = (v),
enum smi_port_medium { SMI_PORT_MEDIUM_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_LM_LIST(X)           \
	X(100G_CR4, 0, 100000, 4, CR) \
	X(100G_SR4, 1, 100000, 4, SR) \
	X(100G_LR4, 2, 100000, 4, LR) \
	X(200G_CR4, 3, 200000, 4, CR) \
	X(200G_SR4, 4, 200000, 4, SR) \
	X(200G_DR4, 5, 200000, 4, DR) \
	X(200G_FR4, 6, 200000, 4, FR) \
	X(200G_LR4, 7, 200000, 4, LR)

#define SMI_X(name, bit, mbps, lanes, medium) SMI_PORT_LM_##name##_BIT = (bit),
enum smi_port_lm { SMI_PORT_LM_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_PAUSE_RX 0x1u
#define SMI_PORT_PAUSE_TX 0x2u

#define SMI_PORT_RUN_LIST(X)                                              \
	X(PRBS, 0) \
	X(LOOPBACK, 1)

#define SMI_X(name, v) SMI_PORT_RUN_##name = (v),
enum smi_port_run_kind { SMI_PORT_RUN_LIST(SMI_X) SMI_PORT_RUN_END };

#undef SMI_X

struct smi_desc_port {
	u8 hw_port;
	u8 cage;
	u8 lane_cnt;
	u8 mac_kind;
	u8 pause;
	u8 reset_domain;
	u16 diag;
	u64 link_modes;
	u32 speeds;
	u32 fec_mask;
	u8 mac_first_client;
	u8 mac_clients;
	u8 mac_mode;
	u8 rsvd[5];
};

#define SMI_DESC_PORT_MIN_BYTES 32u
static_assert(offsetofend(struct smi_desc_port, rsvd) == SMI_DESC_PORT_MIN_BYTES, "Port's min bytes");
static_assert(SMI_PORT_MAX <= 8, "reset_domain holds a bit per hw_port");
#define SMI_DESC_PORT_KEY_BYTES offsetofend(struct smi_desc_port, hw_port)

enum smi_v2_status {
	SMI_V2_STATUS_SUCCESS = 0x00,
	SMI_V2_STATUS_BAD_FIELD = 0x01,
	SMI_V2_STATUS_BAD_LENGTH = 0x02,
	SMI_V2_STATUS_BAD_OPCODE = 0x03,
	SMI_V2_STATUS_INVALID_VALUE = 0x04,
	SMI_V2_STATUS_NO_RESOURCE = 0x05,
	SMI_V2_STATUS_STALE = 0x06,
	SMI_V2_STATUS_CONFLICT = 0x07,
	SMI_V2_STATUS_OUT_OF_SERVICE = 0x08,
	SMI_V2_STATUS_BUSY = 0x40,
	SMI_V2_STATUS_NOT_READY = 0x41,
	SMI_V2_STATUS_CONGESTED = 0x42,
	SMI_V2_STATUS_QUIESCING = 0x43,
	SMI_V2_STATUS_RESYNC = 0x44,
	SMI_V2_STATUS_FAILURE = 0x80,
	SMI_V2_STATUS_TIMEOUT = 0x81,
	SMI_V2_STATUS_VERIFY_FAILED = 0x82,
	SMI_V2_STATUS_ACCEPTED = 0xC0,
};

static_assert(SMI_V2_STATUS_BAD_OPCODE == SMI_PROBE_NO_VERB, "an unknown verb reads as the probe's no-such-verb");

enum smi_v2_status_class {
	SMI_V2_CLASS_REFUSED = 0,
	SMI_V2_CLASS_RETRY = 1,
	SMI_V2_CLASS_FAILED = 2,
	SMI_V2_CLASS_PROGRESS = 3,
};

#define SMI_V2_STATUS_CLASS(s) ((enum smi_v2_status_class)(((s) >> 6) & 0x3u))

enum smi_v2_reason {
	SMI_PORT_REASON_LEASED = 0x01,
	SMI_PORT_REASON_APPLYING = 0x02,
	SMI_PORT_REASON_RECOVERING = 0x03,
	SMI_PORT_REASON_RUNNING = 0x04,
};

#define SMI_V2_REASON_PRIVATE 0x80u

struct smi_port_cfg {
	u8 admin;
	u8 fec;
	u8 pause;
	u8 rsvd;
	u32 speed_mbps;
};

static_assert(sizeof(struct smi_port_cfg) == 8, "a port's settings");

#define SMI_PORT_CFG_ADMIN 0x1u
#define SMI_PORT_CFG_FEC 0x2u
#define SMI_PORT_CFG_PAUSE 0x4u
#define SMI_PORT_CFG_SPEED 0x8u

struct smi_v2_port_in {
	u32 hw_port;
};

static_assert(sizeof(struct smi_v2_port_in) == 4, "a port's arguments");

struct smi_pub_prefix {
	u16 fmt;
	u16 hdr_len;
	u32 seq;
};

static_assert(sizeof(struct smi_pub_prefix) == 8, "a section prefix: fmt, hdr_len, seq");

struct smi_pub_array {
	struct smi_pub_prefix prefix;
	u32 cnt;
	u32 stride;
};

static_assert(sizeof(struct smi_pub_array) == 16, "the array head: prefix, cnt, stride");

#define SMI_PORT_OPER_LIST(X)                                        \
	X(UP, 1)                                                     \
	X(DOWN, 2)                                                   \
	X(INITIALIZING, 3) \
	X(RECOVERING, 4) \
	X(DIAGNOSTIC, 5)

#define SMI_X(name, v) SMI_PORT_OPER_##name = (v),
enum smi_port_oper { SMI_PORT_OPER_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_DOWN_LIST(X)                                                           \
	X(NO_MODULE, 1, module) \
	X(MODULE_NOT_READY, 2, module) \
	X(MODULE_OVERHEAT, 3, module) \
	X(NO_SIGNAL, 4, pmd) \
	X(FEC_UNALIGNED, 5, fec) \
	X(FEC_HI_SER, 6, fec) \
	X(NO_BLOCK_LOCK, 7, pcs) \
	X(NO_AM_LOCK, 8, pcs) \
	X(PCS_UNALIGNED, 9, pcs) \
	X(HI_BER, 10, pcs) \
	X(LOCAL_FAULT, 11, mac) \
	X(REMOTE_FAULT, 12, mac)

#define SMI_X(name, v, sublayer) SMI_PORT_DOWN_##name = (v),
enum smi_port_down { SMI_PORT_DOWN_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_EV_LIST(X) \
	X(LINK_DOWN, 0)     \
	X(LOCAL_FAULT, 1)   \
	X(REMOTE_FAULT, 2)  \
	X(HI_BER, 3)        \
	X(FEC_HI_SER, 4)    \
	X(REINIT, 5)

#define SMI_X(name, v) SMI_PORT_EV_##name = (v),
enum smi_port_ev { SMI_PORT_EV_LIST(SMI_X) SMI_PORT_EV_END };

#undef SMI_X

#define SMI_PORT_MOD_LIST(X) \
	X(PRESENT, 0)        \
	X(READY, 1)          \
	X(LOS, 2)            \
	X(OVERTEMP, 3)

#define SMI_X(name, bit) SMI_PORT_MOD_##name##_MASK = 1u << (bit),
enum smi_port_mod_mask { SMI_PORT_MOD_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_FAULT_LIST(X) X(CLEANUP, 0)

#define SMI_X(name, bit) SMI_PORT_FAULT_##name##_MASK = 1u << (bit),
enum smi_port_fault_mask { SMI_PORT_FAULT_LIST(SMI_X) };

#undef SMI_X

#define SMI_PORT_VALID_DOWN 0x01u
#define SMI_PORT_VALID_MODULE 0x02u

struct smi_pub_port_status {
	struct smi_pub_prefix prefix;
	u32 reset_seq;
	u32 config_seq;
	u32 module_epoch;
	u32 speed_mbps;
	u16 down;
	u8 oper;
	u8 mac_ready;
	u8 medium;
	u8 fec;
	u8 module;
	u8 faults;
	u8 valid;
	u8 rsvd[3];
	struct smi_port_cfg cfg;
	u32 events[SMI_PORT_EV_END];
};

#define SMI_PUB_PORT_STATUS_FMT 1u
#define SMI_PUB_PORT_STATUS_MIN_BYTES 68u
static_assert(offsetofend(struct smi_pub_port_status, events[SMI_PORT_EV_REINIT]) == SMI_PUB_PORT_STATUS_MIN_BYTES, "PortStatus's min bytes");

#endif
