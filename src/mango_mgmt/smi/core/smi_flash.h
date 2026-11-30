/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2023-present Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_FLASH_H
#define SMI_FLASH_H

#include <linux/compiler.h>
#include <linux/types.h>

struct pf_dev_struct;

#define SMI_FLASH_MAX_LEN (152 * 1024 * 1024)

enum smi_flash_kind {
	SMI_FLASH_IMAGE,
	SMI_FLASH_FPT,
	SMI_FLASH_COPY,
	SMI_FLASH_BOOT,
};

struct smi_flash_op {
	enum smi_flash_kind kind;
	uint32_t device;
	uint32_t partition;
	uint32_t dst_device;
	uint32_t dst_partition;
	const void __user *image;
	uint32_t len;
	int progress_efd;
};

int smi_flash_run(struct pf_dev_struct *pf_dev, const struct smi_flash_op *op);

#endif
