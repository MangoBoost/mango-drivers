// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_CMD_ROW_H
#define SMI_CMD_ROW_H

#include <linux/types.h>

#include "contract/smi/smi_abi.h"
#include "contract/smi/smi_abi_v2.h"

#include "smi_cmd_id.h"
#include "smi_sensor_model.h"

struct smc_control_ctx;

struct device;
struct smi_transport;
struct smi_pending;
struct smi_cmd;

enum smi_cmd_region {
	SMI_CMD_REGION_NONE = 0,
	SMI_CMD_REGION_DATA,
};

struct smi_cmd_ctx {
	struct device *dev;
	struct smi_transport *tp;
	struct smi_pending *proxy_cmd;
	int cmd_id;
	uint32_t flags;
	void *data_buf;
	uint32_t data_size;
	uint32_t payload_address;
	uint32_t payload_size;
	uint32_t slice_off;
	uint32_t in_len;
	uint16_t hdr_len;
	uint32_t region_len;
	int rid;
	const void *arg;
	const struct smi_desc_verb *verb;
	uint8_t reason;
	int answer_errno;
	bool refused;
	bool nothing_taken;
	bool session_over;
};

struct smi_cmd_desc {
	int id;
	const char *name;

	uint16_t opcode;
	unsigned int timeout_ms;

	bool needs_data_buf;
	bool needs_data_size;

	enum smi_cmd_region region;

	int (*prep)(struct smi_cmd_ctx *c);
	int (*build)(struct smi_cmd_ctx *c);
	int (*respond)(struct smi_cmd_ctx *c);

	bool respond_error_is_data;
	bool silence_is_data;
};

struct smi_wire_ops {
	const char *name;
	uint16_t gens_bit;
	uint16_t media_write_op;
	const struct smi_cmd_desc *(*find)(int id);
	bool (*verb)(struct smi_transport *tp, const struct smi_cmd_desc *desc,
		     uint16_t opcode, struct smi_desc_verb *out);
	int (*attach)(struct smi_cmd *cmd);
	int (*repo_read)(struct smc_control_ctx *smc_ctx,
			 const struct smi_repo_desc *desc,
			 struct smi_repo *repo);
	int (*repo_refresh)(struct smc_control_ctx *smc_ctx,
			    struct smi_repo *repos, uint32_t cnt,
			    uint32_t asked);
	int (*identity)(struct smc_control_ctx *smc_ctx,
			struct smi_fw_version *out);
	uint32_t (*eeprom_bytes)(struct smi_cmd *cmd);
};

int smi_cmd_prep_sensor(struct smi_cmd_ctx *ctx);
int smi_cmd_prep_eeprom(struct smi_cmd_ctx *ctx);

#endif
