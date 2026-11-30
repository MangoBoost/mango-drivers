/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_IOCTL_H
#define SMI_LEGACY_IOCTL_H

#include <linux/fs.h>
#include <linux/types.h>

struct device;
struct smi_flash_op;
struct smi_fpt_copy;

extern const struct file_operations smi_legacy_fops;

int smi_legacy_copy_fits(struct device *dev, struct smi_fpt_copy *f,
			 const struct smi_flash_op *op);

struct smi_ioctl_handler;
const struct smi_ioctl_handler *smi_ioctl_gate(unsigned int cmd, int state,
					       bool (*admin)(void));

#endif
