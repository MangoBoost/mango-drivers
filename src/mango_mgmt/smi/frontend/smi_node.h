// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_NODE_H
#define SMI_NODE_H

#include <linux/cdev.h>
#include <linux/types.h>

#include "smi.h"

#define DEFAULT_CDEV_COUNT 1
#define DEFAULT_CLS_NAME SMI_NAME
#define DEFAULT_DEVICE_NAME SMI_NAME
#define DEFAULT_CDEV_BASEMINOR (unsigned)(0)

struct smi_cdev_struct;

int smi_node_class_create(void);
void smi_node_class_destroy(void);

int smi_node_alloc(struct smi_cdev_struct *node, struct device *parent,
		   const struct file_operations *fops, umode_t mode);

void smi_node_announce(struct smi_cdev_struct *node);

void smi_node_destroy(struct smi_cdev_struct *node);

#endif
