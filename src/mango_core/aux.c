// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/idr.h>
#include <linux/mutex.h>

#include "dev.h"
#include "aux.h"
#include "shell/profile.h"
#include "mango_shell.h"
#include "mango_res.h"

static DEFINE_IDA(mango_aux_ida);

static const struct mango_aux_device {
	const char *suffix;
} mango_aux_devices[] = {
	[MANGO_AUX_NET] = { .suffix = "net" },
};

const char *mango_aux_type_name(enum mango_aux_type type)
{
	if (type >= ARRAY_SIZE(mango_aux_devices) ||
	    !mango_aux_devices[type].suffix)
		return "?";
	return mango_aux_devices[type].suffix;
}

static void mango_aux_dev_release(struct device *dev)
{
	struct mango_aux_dev *aux =
		container_of(dev, struct mango_aux_dev, adev.dev);

	kfree(aux);
}

bool mango_aux_dev_supported(struct mango_core_dev *core, int aux_id)
{
	return mango_core_slot(core, aux_id) != NULL;
}
EXPORT_SYMBOL(mango_aux_dev_supported);

static int mango_aux_get_suppliers(struct mango_core_dev *core, int aux_id,
				   struct device **sup, int max)
{
	if (!core->transport->get_managers)
		return 0;
	return core->transport->get_managers(core, sup, max);
}

static void mango_aux_put_suppliers(struct device **sup, int n)
{
	while (n--)
		put_device(sup[n]);
}

static void mango_aux_unlink_suppliers(struct auxiliary_device *adev,
				       struct device **sup, int n)
{
	while (n--)
		device_link_remove(&adev->dev, sup[n]);
}

static int mango_aux_link_suppliers(struct auxiliary_device *adev,
				    struct device **sup, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		if (device_link_add(&adev->dev, sup[i],
				    DL_FLAG_AUTOPROBE_CONSUMER))
			continue;
		dev_err(adev->dev.parent,
			"Failed to link the %s aux device to %s\n", adev->name,
			dev_name(sup[i]));
		return -EINVAL;
	}

	return 0;
}

struct mango_aux_dev *mango_aux_dev_alloc(struct mango_core_dev *core,
					  int aux_id, u16 idx)
{
	struct device *sup[MANGO_CORE_SLOT_FUNCS];
	struct mango_aux_dev *aux;
	struct auxiliary_device *adev;
	int err, n;

	if (!mango_aux_dev_supported(core, aux_id))
		return NULL;

	aux = kzalloc(sizeof(*aux), GFP_KERNEL);
	if (!aux) {
		err = -ENOMEM;
		goto fail;
	}

	aux->aux_id = aux_id;
	aux->adev_idx = idx;
	aux->core = core;

	err = ida_alloc(&mango_aux_ida, GFP_KERNEL);
	if (err < 0)
		goto free_dev;

	adev = &aux->adev;
	adev->id = err;
	adev->name = mango_aux_devices[aux_id].suffix;
	adev->dev.parent = core->dev;
	adev->dev.release = mango_aux_dev_release;

	err = auxiliary_device_init(adev);
	if (err)
		goto put_id;

	n = mango_aux_get_suppliers(core, aux_id, sup, ARRAY_SIZE(sup));
	err = dev_set_name(&adev->dev, "%s.%s.%d", KBUILD_MODNAME, adev->name,
			   adev->id);
	if (!err)
		err = mango_aux_link_suppliers(adev, sup, n);
	if (!err)
		err = auxiliary_device_add(adev);
	if (err)
		mango_aux_unlink_suppliers(adev, sup, n);
	mango_aux_put_suppliers(sup, n);
	if (err)
		goto uninit_dev;

	return aux;

uninit_dev:
	ida_free(&mango_aux_ida, adev->id);
	auxiliary_device_uninit(adev);
	goto fail;
put_id:
	ida_free(&mango_aux_ida, adev->id);
free_dev:
	kfree(aux);
fail:
	dev_err(core->dev, "Failed to allocate the %s aux device: %d\n",
		mango_aux_type_name(aux_id), err);
	return NULL;
}

void mango_aux_dev_free(struct mango_aux_dev *aux)
{
	struct auxiliary_device *adev = &aux->adev;

	auxiliary_device_delete(adev);

	if (aux->adev_idx == MANGO_AUX_IDX_SELF)
		mango_shell_slot_dma_detach_all(aux->core, aux->aux_id);

	if (aux->res_pool) {
		mango_res_reclaim(aux->res_pool, MANGO_RECLAIM_ORDERLY);
		mango_res_put(aux->res_pool);
		aux->res_pool = NULL;
	}

	ida_free(&mango_aux_ida, adev->id);
	auxiliary_device_uninit(adev);
}
