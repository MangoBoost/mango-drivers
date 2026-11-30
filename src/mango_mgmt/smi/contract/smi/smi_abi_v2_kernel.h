/* SPDX-License-Identifier: GPL-2.0 OR BSD-2-Clause */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_ABI_V2_KERNEL_H
#define SMI_ABI_V2_KERNEL_H

#include "contract/smi/smi_abi_v2.h"

#define SMI_V2_GEN_BIT SMI_GEN_BIT(2)

struct smi_desc_limits {
	u32 eeprom_bytes;
	u8 slice_shift;
	u8 rsvd[3];
};

#define SMI_DESC_LIMITS_MIN_BYTES 8u
static_assert(offsetofend(struct smi_desc_limits, rsvd) == SMI_DESC_LIMITS_MIN_BYTES, "Limits' min bytes");

enum smi_v2_opcode {
	SMI_V2_OPCODE_OPEN_SESSION = 0x1000,
	SMI_V2_OPCODE_PING = 0x1001,
	SMI_V2_OPCODE_RELEASE = 0x1002,
	SMI_V2_OPCODE_HOST_INFO = 0x1003,
	SMI_V2_OPCODE_LED_CTL = 0x1100,
	SMI_V2_OPCODE_EEPROM_READ = 0x1101,
	SMI_V2_OPCODE_EEPROM_WRITE = 0x1102,
	SMI_V2_OPCODE_FLASH_WRITE = 0x1200,
	SMI_V2_OPCODE_FLASH_COPY = 0x1201,
	SMI_V2_OPCODE_BOOT_SELECT = 0x1202,
	SMI_V2_OPCODE_PORT_CONFIG = 0x1300,
};

struct smi_v2_req {
	u16 opcode;
	u16 hdr_len;
	u16 cid;
	u8 ctx;
	u8 rsvd0;
	u32 slice_off;
	u32 slice_len;
	u32 in_len;
	u32 session;
	u32 rsvd1[2];
};

static_assert(sizeof(struct smi_v2_req) == 32, "a request frame is 32 B");
static_assert(offsetof(struct smi_v2_req, cid) == SMI_REQ_CID_OFF, "the cid keeps v1's seat");

struct smi_v2_rsp {
	u16 cid;
	u8 status;
	u8 reason;
	u32 out_len;
	u32 session;
	u32 val;
};

static_assert(sizeof(struct smi_v2_rsp) == SMI_COMPLETION_FRAME_BYTES, "an answer is one CQ entry");
static_assert(offsetof(struct smi_v2_rsp, cid) == SMI_RSP_CID_OFF, "the answer cid anchor");

enum smi_attach_reason {
	SMI_ATTACH_BIND = 1,
	SMI_ATTACH_RESET = 2,
};

struct smi_v2_host_info_in {
	u64 unix_time_s;
	u32 bdf;
	u32 uptime_s;
	u32 drv_build;
	u8 reason;
	u8 rsvd[3];
	char kernel_release[64];
};

static_assert(sizeof(struct smi_v2_host_info_in) == 88, "HostInfo's arguments");

struct smi_v2_led_in {
	u8 action;
	u8 id;
	u8 color;
	u8 rsvd;
	u32 timeout_s;
};

static_assert(sizeof(struct smi_v2_led_in) == 8, "LedCtl's arguments");

struct smi_v2_eeprom_read_in {
	u32 offset;
	u32 len;
};

static_assert(sizeof(struct smi_v2_eeprom_read_in) == 8, "EepromRead's arguments");

struct smi_v2_eeprom_write_in {
	u32 offset;
};

static_assert(sizeof(struct smi_v2_eeprom_write_in) == 4, "EepromWrite's arguments");

#define SMI_V2_FLASH_WRITE_IN_LAST_CHUNK 0x01u
#define SMI_V2_FLASH_WRITE_IN_UPDATE_FPT 0x02u
#define SMI_V2_FLASH_WRITE_OUT_UNVERIFIED 0x01u

struct smi_v2_flash_write_in {
	u32 device;
	u32 partition;
	u32 flags;
	u32 offset;
};

static_assert(sizeof(struct smi_v2_flash_write_in) == 16, "FlashWrite's arguments");

struct smi_v2_flash_copy_in {
	u32 src_device;
	u32 src_partition;
	u32 dst_device;
	u32 dst_partition;
};

static_assert(sizeof(struct smi_v2_flash_copy_in) == 16, "FlashCopy's arguments");

struct smi_v2_boot_select_in {
	u32 partition;
};

static_assert(sizeof(struct smi_v2_boot_select_in) == 4, "BootSelect's arguments");

struct smi_port_config {
	u32 change;
	u32 expected_config_seq;
	u32 expected_module_epoch;
	struct smi_port_cfg cfg;
};

static_assert(sizeof(struct smi_port_config) == 20, "PortConfig's settings");

struct smi_v2_port_config_in {
	struct smi_v2_port_in port;
	struct smi_port_config config;
};

static_assert(sizeof(struct smi_v2_port_config_in) == 24, "PortConfig's arguments");

struct smi_pub_sensors {
	struct smi_pub_array arr;
	u32 catalog_rev;
	u32 sample_uptime_ms;
	u32 period_ms;
};

#define SMI_PUB_SENSORS_FMT 1u
#define SMI_PUB_SENSORS_MIN_BYTES 28u
static_assert(offsetofend(struct smi_pub_sensors, period_ms) == SMI_PUB_SENSORS_MIN_BYTES, "Sensors's min bytes");

struct smi_sensor_reading {
	s32 value;
	s32 avg;
	s32 peak;
	u8 status;
	u8 rsvd[3];
};

#define SMI_SENSOR_READING_MIN_BYTES 16u
static_assert(offsetofend(struct smi_sensor_reading, rsvd) == SMI_SENSOR_READING_MIN_BYTES, "a reading's min bytes");

struct smi_pub_sensor_info {
	struct smi_pub_array arr;
	u32 catalog_rev;
};

#define SMI_PUB_SENSOR_INFO_FMT 1u
#define SMI_PUB_SENSOR_INFO_MIN_BYTES 20u
static_assert(offsetofend(struct smi_pub_sensor_info, catalog_rev) == SMI_PUB_SENSOR_INFO_MIN_BYTES, "SensorInfo's min bytes");

struct smi_sensor_info {
	u8 rid;
	u8 id;
	s8 unit_exp;
	u8 field_mask;
	u8 kind;
	u8 rsvd[3];
	s32 thr[SMI_THR_CNT];
	char name[32];
};

#define SMI_SENSOR_INFO_MIN_BYTES 64u
static_assert(offsetofend(struct smi_sensor_info, name) == SMI_SENSOR_INFO_MIN_BYTES, "a description's min bytes");

#define SMI_PUB_BOARD_FMT 1u
#define SMI_PUB_BOARD_MIN_BYTES sizeof(struct smi_pub_array)

struct smi_board_field {
	u8 field;
	u8 len;
	u8 rsvd[2];
	u8 body[32];
};

#define SMI_BOARD_FIELD_MIN_BYTES 36u
static_assert(offsetofend(struct smi_board_field, body) == SMI_BOARD_FIELD_MIN_BYTES, "a board field's min bytes");

struct smi_pub_storage {
	struct smi_pub_array arr;
	u8 fpt_version;
	u8 fpt_hdr_size;
	u8 fpt_entry_size;
	u8 rsvd;
};

#define SMI_PUB_STORAGE_FMT 1u
#define SMI_PUB_STORAGE_MIN_BYTES 20u
static_assert(offsetofend(struct smi_pub_storage, rsvd) == SMI_PUB_STORAGE_MIN_BYTES, "Storage's min bytes");

struct smi_storage_part {
	u32 type;
	u32 base;
	u32 size;
};

#define SMI_STORAGE_PART_MIN_BYTES 12u
static_assert(offsetofend(struct smi_storage_part, size) == SMI_STORAGE_PART_MIN_BYTES, "a partition's min bytes");

struct smi_pub_log {
	struct smi_pub_array arr;
	u32 write_cnt;
};

#define SMI_PUB_LOG_FMT 1u
#define SMI_PUB_LOG_MIN_BYTES 20u
static_assert(offsetofend(struct smi_pub_log, write_cnt) == SMI_PUB_LOG_MIN_BYTES, "Log's min bytes");

struct smi_log_line {
	char text[96];
};

#define SMI_LOG_LINE_MIN_BYTES 96u
static_assert(sizeof(struct smi_log_line) == SMI_LOG_LINE_MIN_BYTES, "a log line's min bytes");

enum smi_card_state {
	SMI_CARD_STATE_READY = 0,
	SMI_CARD_STATE_BUSY = 1,
	SMI_CARD_STATE_WEDGED = 2,
};

struct smi_job {
	u32 job_id;
	u8 percent;
	u8 status;
	u16 rsvd;
};

#define SMI_CARD_STORAGE_SESSION_MASK 0x1u
#define SMI_CARD_STORAGE_PARKED_MASK 0x2u
#define SMI_CARD_STORAGE_UNHELD_MASK 0x4u

struct smi_pub_card {
	struct smi_pub_prefix prefix;
	u32 tick;
	u32 uptime_ms;
	u16 pass_limit_ms;
	u16 state;
	u16 busy_opcode;
	u8 health;
	u8 boot_source;
	u32 storage_busy;
	struct smi_job job;
	struct smi_job job_prev;
};

#define SMI_PUB_CARD_FMT 1u
#define SMI_PUB_CARD_MIN_BYTES 44u
static_assert(offsetofend(struct smi_pub_card, job_prev) == SMI_PUB_CARD_MIN_BYTES, "Card's min bytes");
#define SMI_PUB_CARD_POLL_BYTES offsetofend(struct smi_pub_card, state)

#endif
