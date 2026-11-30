// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_CDEV_H_
#define _MANGO_CORE_CDEV_H_

#include "dev.h"

#include <linux/cdev.h>
#include <linux/srcu.h>
#include <linux/sysfs.h>

struct mango_cdev {
	struct mango_core_dev __rcu *core;
	struct srcu_struct srcu;
	struct device dev;
	struct cdev cdev;
	dev_t devno;
	int devid;
};

struct mango_cdev *mango_cdev_alloc(struct mango_core_dev *);
void mango_cdev_free(struct mango_cdev *);

int mango_core_cdev_register(void);
void mango_core_cdev_unregister(void);

const struct attribute_group **mango_sysfs_attr_groups(void);

#endif
