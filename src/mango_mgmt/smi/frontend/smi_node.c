// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <mango_compat/device_class.h>

#include "smi_node.h"
#include "smi_top.h"

static struct class *smi_node_class;
static DEFINE_IDA(smi_node_index);
static int dev_major = 0;

#ifdef MANGO_COMPAT_CLASS_DEVNODE_CONST_DEV
static char *devnode(const struct device *dev, umode_t *mode)
#else
static char *devnode(struct device *dev, umode_t *mode)
#endif
{
	const struct smi_cdev_struct *node = dev_get_drvdata(dev);

	if (mode && node)
		*mode = node->mode;

	return NULL;
}

static void smi_node_release(struct device *dev)
{
	kfree(dev);
}

int smi_node_class_create(void)
{
	smi_node_class = mango_compat_class_create(DEFAULT_CLS_NAME);
	if (IS_ERR(smi_node_class)) {
		int ret = PTR_ERR(smi_node_class);

		PR_ERR("Failed to create class %s. ret : %d", DEFAULT_CLS_NAME,
		       ret);
		smi_node_class = NULL;
		return ret;
	}
	smi_node_class->devnode = devnode;

	return 0;
}

void smi_node_class_destroy(void)
{
	if (smi_node_class)
		class_destroy(smi_node_class);
	smi_node_class = NULL;
}

int smi_node_alloc(struct smi_cdev_struct *node, struct device *parent,
		   const struct file_operations *fops, umode_t mode)
{
	unsigned baseminor;
	int ret = 0;
	int id;

	if (!node || !fops || !smi_node_class)
		return -EINVAL;

	id = ida_alloc(&smi_node_index, GFP_KERNEL);
	if (id < 0)
		return id;
	baseminor = id + DEFAULT_CDEV_BASEMINOR;

	if (dev_major) {
		node->cdev_num = MKDEV(dev_major, baseminor);
		ret = register_chrdev_region(node->cdev_num, DEFAULT_CDEV_COUNT,
					     (const char *)DEFAULT_DEVICE_NAME);
	} else {
		ret = alloc_chrdev_region(&node->cdev_num, baseminor,
					  DEFAULT_CDEV_COUNT,
					  (const char *)DEFAULT_DEVICE_NAME);
		if (!ret)
			dev_major = MAJOR(node->cdev_num);
	}
	if (ret)
		goto free_id;

	node->cdev = cdev_alloc();
	if (!node->cdev) {
		ret = -ENOMEM;
		goto unreg_cdev_reg;
	}
	node->cdev->ops = fops;
	node->cdev->owner = THIS_MODULE;
	node->mode = mode;

	if (parent)
		cdev_set_parent(node->cdev, &parent->kobj);

	ret = cdev_add(node->cdev, node->cdev_num, DEFAULT_CDEV_COUNT);
	if (ret) {
		PR_ERR("Failed to register cdev to the kernel, err_code : %d",
		       ret);
		kobject_put(&node->cdev->kobj);
		node->cdev = NULL;
		goto unreg_cdev_reg;
	}

	snprintf(node->dev_name, DEV_NAME_SIZE, "%s%d", DEFAULT_DEVICE_NAME,
		 baseminor);
	node->device = kzalloc(sizeof(*node->device), GFP_KERNEL);
	if (!node->device) {
		ret = -ENOMEM;
		goto del_cdev;
	}
	device_initialize(node->device);
	node->device->devt = node->cdev_num;
	node->device->class = smi_node_class;
	node->device->release = smi_node_release;
	dev_set_drvdata(node->device, node);
	dev_set_uevent_suppress(node->device, 1);
	ret = dev_set_name(node->device, "%s", node->dev_name);
	if (!ret)
		ret = device_add(node->device);
	if (ret) {
		PR_ERR("Failed to create device %s. ret : %d", node->dev_name,
		       ret);
		put_device(node->device);
		node->device = NULL;
		goto del_cdev;
	}

	node->count = DEFAULT_CDEV_COUNT;
	return 0;

del_cdev:
	cdev_del(node->cdev);
	node->cdev = NULL;
unreg_cdev_reg:
	unregister_chrdev_region(node->cdev_num, DEFAULT_CDEV_COUNT);
free_id:
	ida_free(&smi_node_index, id);
	return ret;
}

void smi_node_announce(struct smi_cdev_struct *node)
{
	WRITE_ONCE(node->listed, true);
	dev_set_uevent_suppress(node->device, 0);
	kobject_uevent(&node->device->kobj, KOBJ_ADD);
}

void smi_node_destroy(struct smi_cdev_struct *node)
{
	if (!node || !node->count)
		return;

	WRITE_ONCE(node->listed, false);
	cdev_del(node->cdev);
	node->cdev = NULL;
	device_unregister(node->device);
	node->device = NULL;
	unregister_chrdev_region(node->cdev_num, node->count);
	ida_free(&smi_node_index,
		 MINOR(node->cdev_num) - DEFAULT_CDEV_BASEMINOR);
	node->count = 0;
}
