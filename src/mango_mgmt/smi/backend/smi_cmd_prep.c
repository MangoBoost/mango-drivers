// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>

#include "contract/smi/smi_abi.h"

#include "transport/smi_transport.h"

#include "smi_cmd_flags.h"
#include "smi_cmd_row.h"
#include "smi_log.h"
#include "smi_sensor_model.h"

int smi_cmd_prep_sensor(struct smi_cmd_ctx *ctx)
{
	if (ctx->region_len < ctx->data_size) {
		SMI_DEV_WARN(
			ctx->dev,
			"Sensor request length is %d but allocated length is %d",
			ctx->data_size, ctx->region_len);
		ctx->payload_size = ctx->region_len;
	} else {
		ctx->payload_size = ctx->data_size;
	}

	if (!smi_repo_by_rid((uint8_t)ctx->flags)) {
		SMI_DEV_ERR(ctx->dev,
			    "No sensor repo for command 0x%X flags 0x%X",
			    ctx->cmd_id, ctx->flags);
		return -EIO;
	}
	ctx->rid = (uint8_t)ctx->flags;
	return 0;
}

int smi_cmd_prep_eeprom(struct smi_cmd_ctx *ctx)
{
	SMI_DEV_VDBG(ctx->dev, "Payload size = %d, page length = %d",
		     ctx->data_size, ctx->region_len);
	if (ctx->region_len < ctx->data_size) {
		SMI_DEV_WARN(
			ctx->dev,
			"Data request length is %d but allocated length is %d",
			ctx->data_size, ctx->region_len);
		ctx->payload_size = ctx->region_len;
	} else {
		ctx->payload_size = ctx->data_size;
	}

	if ((EEPROM_GET_TYPE(ctx->flags) == SMI_RW_WRITE) &&
	    smi_transport_write(ctx->tp, ctx->payload_address, ctx->data_buf,
				ctx->payload_size)) {
		SMI_DEV_ERR(ctx->dev, "Failed to write payload data");
		return -EIO;
	}
	return 0;
}
