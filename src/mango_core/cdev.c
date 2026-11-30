// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2022-2023, MangoBoost, Inc. All rights reserved.
 */

#include "mango.h"
#include "cdev.h"
#include "aux.h"
#include "hugetlb.h"
#include "mmap.h"

#include <linux/module.h>
#include <linux/idr.h>
#include <linux/mman.h>
#include <mango_compat/mm.h>
#include <mango_compat/device_class.h>

#define MANGO_CDEV_MAX (256)
#define MANGO_CDEV_NAME ("mango")

static DEFINE_IDA(mango_cdev_ida);
static dev_t mango_cdev_devt;
static struct class *mango_cdev_class;

static long mango_cdev_ioctl_locked(struct mango_core_dev *core, struct file *f,
				    unsigned int cmd, unsigned long arg)
{
	int nr = _IOC_NR(cmd);

	if (nr < MANGO_IOCTL_COMMON_END)
		return mango_core_common_ioctl(core, f, cmd, arg);
	if (nr < MANGO_IOCTL_HUGETLB_END)
		return mango_hugetlb_ioctl(core, cmd, arg);

	return -ENOTTY;
}

static struct mango_core_dev *mango_cdev_enter(struct mango_cdev *cdev,
					       int *idx)
{
	*idx = srcu_read_lock(&cdev->srcu);
	return srcu_dereference(cdev->core, &cdev->srcu);
}

static void mango_cdev_exit(struct mango_cdev *cdev, int idx)
{
	srcu_read_unlock(&cdev->srcu, idx);
}

static long mango_cdev_ioctl(struct file *f, unsigned int cmd,
			     unsigned long arg)
{
	struct mango_cdev *cdev = f->private_data;
	struct mango_core_dev *core;
	long ret = -ENODEV;
	int idx;

	core = mango_cdev_enter(cdev, &idx);
	if (core)
		ret = mango_cdev_ioctl_locked(core, f, cmd, arg);
	mango_cdev_exit(cdev, idx);

	return ret;
}

static struct mango_aux_dev *find_aux_dev_mmap(struct mango_core_dev *core,
					       loff_t offset)
{
	mango_mmap_type type = MANGO_MMAP_OFFSET_TO_TYPE(offset);
	struct mango_aux_dev *aux = NULL;

	switch (type) {
	case MANGO_MMAP_NET_MAE_SHADOW:
	case MANGO_MMAP_NET_MAE_ERROR:
	case MANGO_MMAP_NET_MAE_H2C:
	case MANGO_MMAP_NET_MAE_C2H:
		aux = mango_core_aux_get_ref(core, MANGO_AUX_NET);
		break;
	default:
		break;
	}

	return aux;
}

static loff_t mango_cdev_lseek(struct file *f, loff_t offset, int whence)
{
	struct mango_cdev *cdev = f->private_data;
	struct mango_core_dev *core;
	loff_t ret = -ENODEV;
	int idx;

	core = mango_cdev_enter(cdev, &idx);
	if (core)
		ret = mango_core_lseek_handler(core, offset, whence);
	mango_cdev_exit(cdev, idx);

	return ret;
}

static int mango_cdev_mmap_locked(struct mango_core_dev *core,
				  struct vm_area_struct *vma)
{
	struct mango_aux_dev *aux;

	aux = find_aux_dev_mmap(core, vma->vm_pgoff << PAGE_SHIFT);
	if (aux) {
		int ret;

		if (!aux->mmap_handler) {
			dev_err(core->dev, "No mmap handler found for aux (%d)",
				aux->aux_id);
			ret = -ENOTTY;
		} else {
			ret = aux->mmap_handler(aux, vma);
		}

		mango_core_aux_put_ref(aux);
		return ret;
	}

	return mango_core_mmap_handler(core, vma);
}

static int mango_cdev_mmap(struct file *f, struct vm_area_struct *vma)
{
	struct mango_cdev *cdev = f->private_data;
	struct mango_core_dev *core;
	int ret = -ENODEV;
	int idx;

	core = mango_cdev_enter(cdev, &idx);
	if (core)
		ret = mango_cdev_mmap_locked(core, vma);
	mango_cdev_exit(cdev, idx);

	return ret;
}

#define MMAP_ALIGN (2 * 1024 * 1024)

static unsigned long mango_cdev_get_unmapped_area(struct file *filp,
						  unsigned long addr,
						  unsigned long len,
						  unsigned long pgoff,
						  unsigned long flags)
{
	unsigned long ret;
	unsigned long aligned;

	if (flags & MAP_FIXED) {
		return addr;
	}

	ret = mango_compat_mm_get_unmapped_area(filp, 0, len + MMAP_ALIGN,
						pgoff, flags);
	if (IS_ERR_VALUE(ret)) {
		return ret;
	}

	aligned = (ret + MMAP_ALIGN - 1) & ~(MMAP_ALIGN - 1);

	if (aligned + len <= ret + len + MMAP_ALIGN) {
		return aligned;
	}

	return ret;
}

static int mango_cdev_open(struct inode *inode, struct file *f)
{
	struct mango_cdev *cdev;
	int idx, ret = 0;

	cdev = container_of(inode->i_cdev, struct mango_cdev, cdev);

	if (!mango_cdev_enter(cdev, &idx))
		ret = -ENODEV;
	mango_cdev_exit(cdev, idx);
	if (ret)
		return ret;

	f->private_data = cdev;

	try_module_get(THIS_MODULE);

	return 0;
}

static int mango_cdev_release(struct inode *inode, struct file *f)
{
	struct mango_cdev *cdev = f->private_data;
	struct mango_core_dev *core;
	int idx;

	core = mango_cdev_enter(cdev, &idx);
	if (core)
		mango_core_dev_release_irqs(core, f);
	mango_cdev_exit(cdev, idx);

	module_put(THIS_MODULE);

	return 0;
}

static const struct file_operations mango_cdev_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = mango_cdev_ioctl,
	.open = mango_cdev_open,
	.release = mango_cdev_release,
	.llseek = mango_cdev_lseek,
	.mmap = mango_cdev_mmap,
	.get_unmapped_area = mango_cdev_get_unmapped_area,
};

static void mango_cdev_device_release(struct device *dev)
{
	struct mango_cdev *cdev = container_of(dev, struct mango_cdev, dev);

	cleanup_srcu_struct(&cdev->srcu);
	ida_free(&mango_cdev_ida, cdev->devid);
	kfree(cdev);
}

struct mango_cdev *mango_cdev_alloc(struct mango_core_dev *core)
{
	struct mango_cdev *cdev;
	dev_t devno;
	int err, devid;

	cdev = kzalloc(sizeof(*cdev), GFP_KERNEL);
	if (!cdev)
		return NULL;

	if (init_srcu_struct(&cdev->srcu)) {
		kfree(cdev);
		return NULL;
	}

	devid = ida_alloc_range(&mango_cdev_ida, 0, MANGO_CDEV_MAX - 1,
				GFP_KERNEL);
	if (devid < 0) {
		dev_err(core->dev, "Too many %s devices\n", MANGO_CDEV_NAME);
		cleanup_srcu_struct(&cdev->srcu);
		kfree(cdev);
		return NULL;
	}
	devno = MKDEV(MAJOR(mango_cdev_devt), devid);

	cdev->devid = devid;
	cdev->devno = devno;
	rcu_assign_pointer(cdev->core, core);

	device_initialize(&cdev->dev);
	cdev->dev.devt = devno;
	cdev->dev.class = mango_cdev_class;
	cdev->dev.parent = core->dev;
	cdev->dev.groups = mango_sysfs_attr_groups();
	cdev->dev.release = mango_cdev_device_release;
	dev_set_drvdata(&cdev->dev, core);

	err = dev_set_name(&cdev->dev, "%s%d", MANGO_CDEV_NAME, devid);
	if (err)
		goto err_put_device;

	cdev_init(&cdev->cdev, &mango_cdev_fops);
	cdev->cdev.owner = THIS_MODULE;

	err = cdev_device_add(&cdev->cdev, &cdev->dev);
	if (err < 0) {
		dev_err(core->dev, "Failed to add device %d:%d", MAJOR(devno),
			MINOR(devno));
		goto err_put_device;
	}

	core->dev_idx = devid;

	return cdev;

err_put_device:
	put_device(&cdev->dev);
	return NULL;
}

void mango_cdev_free(struct mango_cdev *cdev)
{
	if (!cdev)
		return;

	cdev_device_del(&cdev->cdev, &cdev->dev);
	rcu_assign_pointer(cdev->core, NULL);
	synchronize_srcu(&cdev->srcu);
	put_device(&cdev->dev);
}

int mango_core_cdev_register(void)
{
	struct class *class;
	int err;

	class = mango_compat_class_create(MANGO_CDEV_NAME);
	if (IS_ERR(class))
		return PTR_ERR(class);

	err = alloc_chrdev_region(&mango_cdev_devt, 0, MANGO_CDEV_MAX,
				  MANGO_CDEV_NAME);
	if (err < 0) {
		class_destroy(class);
		return err;
	}

	mango_cdev_class = class;
	return 0;
}

void mango_core_cdev_unregister(void)
{
	unregister_chrdev_region(mango_cdev_devt, MANGO_CDEV_MAX);
	if (mango_cdev_class)
		class_destroy(mango_cdev_class);
}
