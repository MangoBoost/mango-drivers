/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_FPT_H
#define SMI_FPT_H

#include <linux/mutex.h>
#include <linux/types.h>

#include "smi_facts.h"
#include "smi_sensor_model.h"

struct device;
struct pf_dev_struct;

struct smi_fpt_header {
	uint8_t version;
	uint8_t header_size;
	uint8_t entry_size;
	uint8_t num_entries;
};

struct smi_partition {
	uint32_t type;
	uint32_t base_addr;
	uint32_t partition_size;
};

struct smi_fpt {
	struct smi_fpt_header hdr[SMI_SMC_BOOT_DEVICE_MAX];
	struct smi_partition *part[SMI_SMC_BOOT_DEVICE_MAX];
};

struct smi_fpt_copy {
	struct mutex lock;
	struct smi_fpt *fpt;
	enum smi_repo_state state;
	int last_error;
	uint8_t num_records;
};

int smi_fpt_load(struct pf_dev_struct *pf_dev, struct smi_fpt_copy *f);

void smi_fpt_drop(struct pf_dev_struct *pf_dev, struct smi_fpt_copy *f);

void smi_fpt_summary(struct smi_fpt_copy *f, struct smi_repo_summary *row);

int smi_fpt_header(struct smi_fpt_copy *f, uint8_t boot_device,
		   struct smi_fpt_header *hdr);
int smi_fpt_partition(struct smi_fpt_copy *f, uint8_t boot_device,
		      uint32_t partition_id, struct smi_partition *partition);

#endif
