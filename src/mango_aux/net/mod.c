// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>

#include <export.h>

#include "net.h"
#include "smi_build_id.h"

#define MANGO_NET_MOD_AUTHOR "MangoBoost, Inc."
#define MANGO_NET_MOD_DESC "MangoBoost BaseNIC network driver"
#define MANGO_NET_MOD_LICENSE "GPL v2"
#define MANGO_NET_MOD_VERSION MANGO_DRV_VERSION "+" MANGO_BUILD_ID_STR

extern const struct attribute_group *mango_net_attr_groups[];

static int mango_net_probe(struct auxiliary_device *adev,
			   const struct auxiliary_device_id *id)
{
	struct mango_aux_dev *aux =
		container_of(adev, struct mango_aux_dev, adev);
	struct mango_net_dev *net;
	int err;

	if (mango_core_resetting(aux->core))
		return -EPROBE_DEFER;

	if (mango_core_failed(aux->core)) {
		dev_warn(
			&adev->dev,
			"device is fatal-latched; not binding until it is recovered\n");
		return -ENODEV;
	}

	net = mango_net_alloc(aux);
	if (!net)
		return -ENOMEM;

	dev_set_drvdata(&adev->dev, net);

	err = mango_net_start(net);
	if (err)
		goto free_net;

	aux->detaching = false;
	aux->dev = net;
	aux->cmd_handler = mango_net_cmd_handler;

	dev_dbg(net->dev, "net driver attached");

	return 0;

free_net:
	mango_net_free(net);
	return err;
}

static void mango_net_remove(struct auxiliary_device *adev)
{
	struct mango_aux_dev *aux;
	struct mango_net_dev *net;

	aux = container_of(adev, struct mango_aux_dev, adev);

	aux->detaching = true;
	aux->dev = NULL;

	net = dev_get_drvdata(&adev->dev);

	mango_net_stop(net);
	mango_net_free(net);

	dev_dbg(&adev->dev, "net driver detached");
}

static const struct auxiliary_device_id mango_net_id_table[] = {
	{
		.name = MANGO_CORE_NAME ".net",
	},
	{},
};

MODULE_DEVICE_TABLE(auxiliary, mango_net_id_table);

static void mango_net_shutdown(struct auxiliary_device *adev)
{
	mango_net_remove(adev);
}

static struct auxiliary_driver mango_net_driver = {
	.name = "net",
	.probe = mango_net_probe,
	.remove = mango_net_remove,
	.shutdown = mango_net_shutdown,
	.id_table = mango_net_id_table,
	.driver = {
		.dev_groups = mango_net_attr_groups,
	},
};

MODULE_AUTHOR(MANGO_NET_MOD_AUTHOR);
MODULE_DESCRIPTION(MANGO_NET_MOD_DESC);
MODULE_LICENSE(MANGO_NET_MOD_LICENSE);
MODULE_VERSION(MANGO_NET_MOD_VERSION);

mango_auxiliary_driver(mango_net_driver);
