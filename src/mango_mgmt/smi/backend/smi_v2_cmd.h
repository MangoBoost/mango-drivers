// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_V2_CMD_H
#define SMI_V2_CMD_H

#include <linux/types.h>

#include "contract/smi/smi_abi.h"
#include "contract/smi/smi_abi_v2_kernel.h"

#include "smc_proxy.h"
#include "smi_cmd_row.h"

struct device;

extern const struct smi_wire_ops smi_v2_wire_ops;

struct smi_v2_open_session_walk {
	uint32_t bound_ms;
	uint32_t waited_ms;
	uint8_t refused;
};

int smi_v2_open_session_step(uint8_t status,
			     struct smi_v2_open_session_walk *walk);

bool smi_v2_nothing_taken(uint8_t status);

struct smi_verb_ans;
struct smi_verb_req;

int smi_v2_split(struct smi_cmd_ctx *ctx, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans);

void smi_v2_host_info_fill(struct device *dev, uint8_t reason,
			   struct smi_v2_host_info_in *in);

bool smi_v2_matches_reply(const struct smi_pending *cmd, const uint8_t *entry,
			  uint32_t len);

#endif
