// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/pci.h>
#include <mango_compat/devlink.h>

#include "devlink.h"

#if IS_ENABLED(CONFIG_NET_DEVLINK)

static int mango_core_dl_info_get(struct devlink *devlink,
				  struct devlink_info_req *req,
				  struct netlink_ext_ack *extack)
{
	return mango_compat_devlink_info_driver_name_put(req, KBUILD_MODNAME);
}

static const struct devlink_ops mango_core_devlink_ops = {
	.info_get = mango_core_dl_info_get,
};

struct devlink *mango_core_devlink_create(struct mango_core_dev *core)
{
	struct devlink *devlink;
	int err;

	devlink = devlink_alloc(&mango_core_devlink_ops, 0, core->dev);
	if (!devlink)
		return NULL;

	err = mango_compat_devlink_register(devlink);
	if (err) {
		dev_warn(core->dev, "devlink registration failed: %d\n", err);
		devlink_free(devlink);
		return NULL;
	}

	return devlink;
}

void mango_core_devlink_destroy(struct devlink *devlink)
{
	if (!devlink)
		return;

	devlink_unregister(devlink);
	devlink_free(devlink);
}

#else

struct devlink *mango_core_devlink_create(struct mango_core_dev *core)
{
	return NULL;
}

void mango_core_devlink_destroy(struct devlink *devlink)
{
}

#endif
