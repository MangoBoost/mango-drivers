// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>
#include <linux/kernel.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_card_wire.h"
#include "smi_log.h"
#include "smi_rpc.h"
#include "smi_top.h"

static uint32_t v2_chunk_bytes(struct pf_dev_struct *pf_dev)
{
	return smi_verb_cap(pf_dev, SMI_V2_OPCODE_FLASH_WRITE);
}

static int v2_chunk_write(struct pf_dev_struct *pf_dev,
			  const struct smi_chunk_arg *arg, const uint8_t *buf,
			  uint32_t len)
{
	struct smi_v2_flash_write_in in = {
		.device = arg->boot,
		.partition = arg->fpt ? 0 : arg->part,
		.flags = (arg->last ? SMI_V2_FLASH_WRITE_IN_LAST_CHUNK : 0) |
			 (arg->fpt ? SMI_V2_FLASH_WRITE_IN_UPDATE_FPT : 0),
		.offset = arg->off,
	};
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_FLASH_WRITE,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .data = buf,
				    .data_len = len,
				    .name = "download_pdi" };
	struct smi_verb_ans ans = { 0 };
	int ret;

	ret = smi_verb_run(pf_dev, &req, &ans);
	if (!ret && arg->last && (ans.val & SMI_V2_FLASH_WRITE_OUT_UNVERIFIED))
		SMI_DEV_WARN(pf_dev->dev, "image not verified by the card");

	return ret;
}

static int v2_copy_start(struct pf_dev_struct *pf_dev, uint8_t src_device,
			 uint8_t src_part, uint8_t dest_device,
			 uint8_t dest_part, uint32_t *job_id)
{
	struct smi_v2_flash_copy_in in = { .src_device = src_device,
					   .src_partition = src_part,
					   .dst_device = dest_device,
					   .dst_partition = dest_part };
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_FLASH_COPY,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .name = "copy_partition" };
	struct smi_verb_ans ans = { 0 };
	int ret;

	ret = smi_verb_call(pf_dev, &req, &ans);
	if (ret)
		return ret;

	if ((SMI_V2_STATUS_ACCEPTED == ans.status) && ans.val) {
		*job_id = ans.val;
		return 0;
	}
	if ((SMI_V2_STATUS_ACCEPTED == ans.status) ||
	    (SMI_V2_STATUS_SUCCESS == ans.status)) {
		SMI_DEV_ERR_RATELIMITED(pf_dev->dev,
					"%s response failed (%d, reason 0x%x)",
					req.name, -EPROTO, ans.reason);
		return -EPROTO;
	}

	return smi_v2_status_to_errno(ans.status);
}

static int v2_boot_select(struct pf_dev_struct *pf_dev, uint32_t partition)
{
	struct smi_v2_boot_select_in in = { .partition = partition };
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_BOOT_SELECT,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .name = "device_boot" };
	struct smi_verb_ans ans = { 0 };

	return smi_verb_run(pf_dev, &req, &ans);
}

static int v2_eeprom_read(struct pf_dev_struct *pf_dev, uint32_t offset,
			  uint8_t *buf, uint16_t len)
{
	struct smi_v2_eeprom_read_in in = { .offset = offset, .len = len };
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_EEPROM_READ,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .out_data = buf,
				    .out_data_cap = len,
				    .name = "eeprom_read" };
	struct smi_verb_ans ans = { 0 };
	int ret = smi_verb_run(pf_dev, &req, &ans);

	return (!ret && (ans.data_len != len)) ? -EPROTO : ret;
}

static int v2_eeprom_write(struct pf_dev_struct *pf_dev, uint32_t offset,
			   const uint8_t *buf, uint16_t len)
{
	struct smi_v2_eeprom_write_in in = { .offset = offset };
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_EEPROM_WRITE,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .data = buf,
				    .data_len = len,
				    .name = "eeprom_write" };
	struct smi_verb_ans ans = { 0 };

	return smi_verb_run(pf_dev, &req, &ans);
}

int smi_card_v2_led(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		    uint8_t color, uint16_t timeout_s)
{
	struct smi_v2_led_in in = { .action = action,
				    .id = id,
				    .color = color,
				    .timeout_s = timeout_s };
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_LED_CTL,
				    .head = &in,
				    .hdr_len = sizeof(in),
				    .name = "led" };
	struct smi_verb_ans ans = { 0 };

	return smi_verb_run(pf_dev, &req, &ans);
}

static int v2_locate(struct pf_dev_struct *pf_dev, uint16_t seconds)
{
	return smi_card_v2_led(pf_dev,
			       seconds ? SMI_LED_ACTION_BEACON_ON
				       : SMI_LED_ACTION_BEACON_OFF,
			       0, 0, seconds);
}

const struct smi_card_wire smi_card_wire_v2 = {
	.chunk_bytes = v2_chunk_bytes,
	.chunk_write = v2_chunk_write,
	.copy_start = v2_copy_start,
	.boot_select = v2_boot_select,
	.eeprom_read = v2_eeprom_read,
	.eeprom_write = v2_eeprom_write,
	.locate = v2_locate,
	.part_max = U8_MAX,
};
