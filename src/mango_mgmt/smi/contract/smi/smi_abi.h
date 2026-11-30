/* SPDX-License-Identifier: GPL-2.0 OR BSD-2-Clause */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_ABI_H
#define SMI_ABI_H

#include <linux/build_bug.h>
#include <linux/stddef.h>
#include <linux/types.h>

#define SMI_MAGIC_SMID 0x534D4944

#define SMI_RPMSG_EPT_NAME_SMID "rpmsg-smc"

#define SMI_DESC_REC_FMT 1

#define SMI_GEN_BIT(bit) (1u << (bit))

struct smi_desc_lane {
	u32 ring_off;
	u32 ring_len;
	u16 sq_slot_bytes;
	u16 cq_slot_bytes;
	u32 rsvd;
	u32 data_off;
	u32 data_len;
};

static_assert(sizeof(struct smi_desc_lane) == 24, "the lane block");

struct smi_desc {
	u32 magic;
	u16 rec_fmt;
	u16 rec_off;
	u16 desc_len;
	u16 gens;
	u32 rsvd;
	struct smi_desc_lane lane;
};

static_assert(sizeof(struct smi_desc) == 40, "the descriptor's fixed block");

struct smi_tlv_hdr {
	u16 type;
	u16 len;
};

static_assert(sizeof(struct smi_tlv_hdr) == 4, "a record prefix is type + length");

enum smi_desc_rec {
	SMI_DESC_SECTION = 0x01,
	SMI_DESC_BUILD = 0x03,
	SMI_DESC_CARVE = 0x05,
	SMI_DESC_MAP = 0x06,
	SMI_DESC_BOOT = 0x07,
	SMI_DESC_LIMITS = 0x09,
	SMI_DESC_VERB = 0x0D,
	SMI_DESC_PORT = 0x0E,
};

#define SMI_DESC_ONCE_KEY_BYTES 0u

enum smi_desc_section_kind {
	SMI_SECTION_SENSORS = 0x03,
	SMI_SECTION_PORT_STATUS = 0x06,
	SMI_SECTION_SENSOR_INFO = 0x07,
	SMI_SECTION_BOARD = 0x08,
	SMI_SECTION_STORAGE = 0x09,
	SMI_SECTION_LOG = 0x0A,
	SMI_SECTION_CARD = 0x0B,
};

#define SMI_DESC_SECTION_PUBLIC_MASK 0x1u

struct smi_desc_section {
	u16 kind;
	u16 inst;
	u32 off;
	u32 len;
	u32 flags;
	char name[16];
};

#define SMI_DESC_SECTION_MIN_BYTES 12u
#define SMI_DESC_SECTION_NAMED_BYTES 32u
#define SMI_PUB_FILE_MAX_BYTES 4096u
static_assert(offsetofend(struct smi_desc_section, len) == SMI_DESC_SECTION_MIN_BYTES, "Section's min bytes");
static_assert(offsetofend(struct smi_desc_section, name) == SMI_DESC_SECTION_NAMED_BYTES, "a named Section");
#define SMI_DESC_SECTION_KEY_BYTES offsetofend(struct smi_desc_section, inst)

struct smi_fw_version {
	u8 ver_major;
	u8 ver_minor;
	u8 ver_patch;
	u8 ver_date[3];
	u8 link_ver_major;
	u8 link_ver_minor;
};

static_assert(sizeof(struct smi_fw_version) == 8, "the identify answer fills the CQ payload exactly");

struct smi_desc_build {
	struct smi_fw_version ver;
	char tag[32];
};

#define SMI_DESC_BUILD_MIN_BYTES 8u
static_assert(offsetofend(struct smi_desc_build, ver) == SMI_DESC_BUILD_MIN_BYTES, "Build's min bytes");

struct smi_desc_carve {
	u64 base_pa;
};

#define SMI_DESC_CARVE_MIN_BYTES 8u
static_assert(offsetofend(struct smi_desc_carve, base_pa) == SMI_DESC_CARVE_MIN_BYTES, "Carve's min bytes");

enum smi_desc_map_kind {
	SMI_DESC_MAP_SHARED = 0,
	SMI_DESC_MAP_LANE_HOST = 1,
	SMI_DESC_MAP_LANE_PLC = 2,
	SMI_DESC_MAP_LANE_APU = 3,
};

struct smi_desc_map {
	u16 kind;
	u16 rsvd;
	u32 off;
	u32 len;
	struct smi_desc_lane lane;
};

#define SMI_DESC_MAP_MIN_BYTES 36u
static_assert(offsetofend(struct smi_desc_map, lane) == SMI_DESC_MAP_MIN_BYTES, "Map's min bytes");
#define SMI_DESC_MAP_KEY_BYTES offsetofend(struct smi_desc_map, kind)

enum smi_boot_reason {
	SMI_BOOT_REASON_UNKNOWN = 0,
	SMI_BOOT_REASON_POWERED_UP = 1,
	SMI_BOOT_REASON_EXT_POR = 3,
	SMI_BOOT_REASON_SW_POR = 4,
	SMI_BOOT_REASON_SLR_POR = 5,
	SMI_BOOT_REASON_ERR_POR = 6,
	SMI_BOOT_REASON_DAP_SRST = 7,
	SMI_BOOT_REASON_ERR_SRST = 8,
	SMI_BOOT_REASON_SW_SRST = 9,
	SMI_BOOT_REASON_SLR_SRST = 10,
};

struct smi_desc_boot {
	u32 boot;
	u8 reason;
	u8 rsvd[3];
};

#define SMI_DESC_BOOT_MIN_BYTES 8u
static_assert(offsetofend(struct smi_desc_boot, rsvd) == SMI_DESC_BOOT_MIN_BYTES, "Boot's min bytes");

#define SMI_REQ_CID_OFF 4
#define SMI_RSP_CID_OFF 0
#define SMI_PROBE_DONE 0
#define SMI_PROBE_NO_VERB 3

#define SMI_COMPLETION_FRAME_BYTES 16

#define SMI_REPO_LIST(X)     \
	X(TEMP, 0xC1)        \
	X(VOLTAGE, 0xC2)     \
	X(CURRENT, 0xC3)     \
	X(POWER, 0xC4)       \
	X(TOTAL_POWER, 0xC6) \
	X(BOARD_INFO, 0xC0)  \
	X(FPT, 0xF0)         \
	X(CARD, 0xC7)        \
	X(QSFP, 0xC5)

#define SMI_X_RID(name, rid) SMI_REPO_##name = (rid),
enum smi_repo_rid { SMI_REPO_LIST(SMI_X_RID) };

#undef SMI_X_RID

enum smi_sensor_kind {
	SMI_SENSOR_KIND_NONE = 0,
	SMI_SENSOR_KIND_BOARD = 1,
	SMI_SENSOR_KIND_FPGA = 2,
	SMI_SENSOR_KIND_ETHERNET = 3,
};

#define SMI_SENSOR_STATUS_LIST(X)                       \
	X(NOT_PRESENT, 0) \
	X(VALID, 1) \
	X(NO_DATA, 2)

#define SMI_X(name, v) SMI_SENSOR_STATUS_##name = (v),
enum smi_sensor_status { SMI_SENSOR_STATUS_LIST(SMI_X) };

#undef SMI_X

enum smi_thr {
	SMI_THR_UPPER_WARN = 0,
	SMI_THR_UPPER_CRIT = 1,
	SMI_THR_UPPER_FATAL = 2,
	SMI_THR_LOWER_WARN = 3,
	SMI_THR_LOWER_CRIT = 4,
	SMI_THR_LOWER_FATAL = 5,
	SMI_THR_CNT,
};

enum smi_sens_mask {
	SMI_SENS_MASK_UPPER_WARN = 1u << SMI_THR_UPPER_WARN,
	SMI_SENS_MASK_UPPER_CRIT = 1u << SMI_THR_UPPER_CRIT,
	SMI_SENS_MASK_UPPER_FATAL = 1u << SMI_THR_UPPER_FATAL,
	SMI_SENS_MASK_LOWER_WARN = 1u << SMI_THR_LOWER_WARN,
	SMI_SENS_MASK_LOWER_CRIT = 1u << SMI_THR_LOWER_CRIT,
	SMI_SENS_MASK_LOWER_FATAL = 1u << SMI_THR_LOWER_FATAL,
	SMI_SENS_MASK_AVG = 0x40u,
	SMI_SENS_MASK_PEAK = 0x80u,
};

enum smi_unit_mod {
	SMI_UNIT_MOD_MEGA = 6,
	SMI_UNIT_MOD_KILO = 3,
	SMI_UNIT_MOD_NONE = 0,
	SMI_UNIT_MOD_MILLI = -3,
	SMI_UNIT_MOD_MICRO = -6,
};

#define SMI_BOARD_FIELD_LIST(X) \
	X(EEPROM_VERSION, 0)    \
	X(PRODUCT_NAME, 1)      \
	X(BOARD_REV, 2)         \
	X(BOARD_SERIAL, 3)      \
	X(MAC_ADDR_CNT, 4)      \
	X(FIRST_MAC_ADDR, 5)    \
	X(ACTIVE_STATE, 6)      \
	X(CFG_MODE, 7)          \
	X(MFG_DATE, 8)          \
	X(PART_NUM, 9)          \
	X(UUID, 10)             \
	X(PCIE_ID, 11)          \
	X(MAX_POWER_MODE, 12)   \
	X(MEMORY_SIZE, 13)      \
	X(OEM_ID, 14)           \
	X(CAPABILITY, 15)       \
	X(MFG_PART_NUM, 16)

#define SMI_X(name, v) SMI_BOARD_FIELD_##name = (v),
enum smi_board_field_id { SMI_BOARD_FIELD_LIST(SMI_X) SMI_BOARD_FIELD_END };

#undef SMI_X

enum smi_boot_source {
	SMI_BOOT_SOURCE_UNKNOWN = 0,
	SMI_BOOT_SOURCE_PRIMARY = 1,
	SMI_BOOT_SOURCE_GOLDEN = 2,
};

enum smi_health {
	SMI_HEALTH_HEALTHY = 0,
	SMI_HEALTH_DEGRADED = 1,
	SMI_HEALTH_CRITICAL = 2,
	SMI_HEALTH_FATAL = 3,
	SMI_HEALTH_UNKNOWN = 0xFF,
};

enum smi_led_action {
	SMI_LED_ACTION_BEACON_OFF = 0,
	SMI_LED_ACTION_BEACON_ON = 1,
	SMI_LED_ACTION_FORCE_OFF = 2,
	SMI_LED_ACTION_FORCE_ON = 3,
	SMI_LED_ACTION_RELEASE = 4,
	SMI_LED_ACTION_END,
};

enum smi_card_item {
	SMI_CARD_ITEM_BOOT_SOURCE = 1,
	SMI_CARD_ITEM_BOOT_REASON = 2,
	SMI_CARD_ITEM_HEALTH = 3,
};

enum smi_rw {
	SMI_RW_READ = 0,
	SMI_RW_WRITE = 1,
};

#define SMI_QSFP_LINK_CAGE_MASK 0x0000000Fu
#define SMI_QSFP_LINK_CABLE 0x00000010u
#define SMI_QSFP_LINK_RSVD_MASK 0x000000E0u
#define SMI_QSFP_LINK_STATE_MASK 0x0000FF00u
#define SMI_QSFP_LINK_STATE_SHIFT 8u
#define SMI_QSFP_LINK_UP 1u
#define SMI_QSFP_LINK_SPEED_SHIFT 16u

static inline u32 smi_qsfp_link_state(u32 rec)
{
	return (rec & SMI_QSFP_LINK_STATE_MASK) >> SMI_QSFP_LINK_STATE_SHIFT;
}

static inline bool smi_qsfp_link_known(u32 rec)
{
	return ((rec & SMI_QSFP_LINK_RSVD_MASK) == 0u) &&
	       (smi_qsfp_link_state(rec) <= SMI_QSFP_LINK_UP);
}

static inline bool smi_qsfp_link_up(u32 rec)
{
	return smi_qsfp_link_known(rec) &&
	       (smi_qsfp_link_state(rec) == SMI_QSFP_LINK_UP);
}

static inline u32 smi_qsfp_link_pack(u8 cage, bool cable, bool up,
				     u32 speed_gbps)
{
	return (cage & SMI_QSFP_LINK_CAGE_MASK) |
	       (cable ? SMI_QSFP_LINK_CABLE : 0u) |
	       (up ? ((SMI_QSFP_LINK_UP << SMI_QSFP_LINK_STATE_SHIFT) |
		      (speed_gbps << SMI_QSFP_LINK_SPEED_SHIFT)) :
		     0u);
}

#endif
