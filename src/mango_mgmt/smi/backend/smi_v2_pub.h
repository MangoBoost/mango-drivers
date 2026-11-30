/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_V2_PUB_H
#define SMI_V2_PUB_H

#include <linux/kernel.h>
#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_fpt.h"
#include "smi_sensor_model.h"

struct device;
struct smc_control_ctx;

struct smi_v2_info {
	struct smi_pub_sensor_info head;
	uint8_t *buf;
	uint32_t len;
};

struct smi_pub_scratch {
	struct smi_v2_info info;
	uint8_t *sect;
	size_t sect_bytes;

	uint32_t *slot;
	size_t slot_bytes;
	uint32_t slot_cnt;
	bool paired;
	bool fmt_warned;
	struct {
		uint32_t catalog_rev;
		uint32_t cnt;
		uint32_t stride;
	} key;
};

#define SMI_PUB_NO_SLOT (U32_MAX)

void smi_v2_info_at(const struct smi_v2_info *info, uint32_t i,
		    struct smi_sensor_info *out);

bool smi_v2_info_find(const struct smi_v2_info *info, uint8_t rid, uint8_t id,
		      uint32_t *at, struct smi_sensor_info *out);

void smi_v2_sensor_describe(const struct smi_sensor_info *e,
			    struct smi_sensor *s);

int smi_v2_pub_repo_read(struct smc_control_ctx *smc_ctx,
			 const struct smi_repo_desc *desc,
			 struct smi_repo *repo);

int smi_v2_pub_repo_refresh(struct smc_control_ctx *smc, struct smi_repo *repos,
			    uint32_t cnt, uint32_t asked);

int smi_pub_sensors_check(struct smi_pub_sensors *hdr, uint32_t len);

int smi_v2_storage_ok(const struct smi_pub_storage *head, uint32_t len);

void smi_v2_storage_copy(const uint8_t *buf, const struct smi_pub_storage *head,
			 struct smi_fpt_header *hdr,
			 struct smi_partition *parts);

#endif
