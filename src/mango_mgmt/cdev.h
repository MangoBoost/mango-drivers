/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_CDEV_H_
#define _MANGO_MGMT_CDEV_H_

#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/srcu.h>

struct mango_mgmt_dev;
struct vm_area_struct;

struct mango_mgmt_cdev {
	struct mango_mgmt_dev __rcu *mgmt;
	struct srcu_struct srcu;
	struct device dev;
	struct cdev cdev;
	dev_t devno;
	int devid;
};

static inline struct mango_mgmt_cdev *mango_mgmt_cdev_of(struct inode *inode)
{
	return container_of(inode->i_cdev, struct mango_mgmt_cdev, cdev);
}

struct mango_mgmt_dev *mango_mgmt_cdev_lock(struct mango_mgmt_cdev *cdev,
					    int *idx);
void mango_mgmt_cdev_unlock(struct mango_mgmt_cdev *cdev, int idx);

int mango_mgmt_cdev_mmap_common(struct mango_mgmt_dev *mgmt,
				struct vm_area_struct *vma);

extern const struct file_operations mango_mgmt_cdev_fops;

#endif
