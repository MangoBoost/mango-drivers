/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_DEVLINK_H_
#define _MANGO_COMPAT_DEVLINK_H_

#include <net/devlink.h>

static inline int mango_compat_devlink_register(struct devlink *devlink)
{
#ifdef MANGO_COMPAT_DEVLINK_REGISTER_RETURNS_VOID
	devlink_register(devlink);
	return 0;
#else
	return devlink_register(devlink);
#endif
}

static inline struct devlink_health_reporter *
mango_compat_devlink_health_reporter_create(
	struct devlink *devlink, const struct devlink_health_reporter_ops *ops,
	u64 graceful_period, void *priv)
{
#ifdef MANGO_COMPAT_DEVLINK_HEALTH_GRACE_IN_OPS
	(void)graceful_period;
	return devlink_health_reporter_create(devlink, ops, priv);
#else
	return devlink_health_reporter_create(devlink, ops, graceful_period,
					      priv);
#endif
}

static inline int mango_compat_devlink_nest(struct devlink *parent,
					    struct devlink *nested)
{
#ifdef MANGO_COMPAT_HAS_DEVL_NESTED_DEVLINK_SET
	return devl_nested_devlink_set(parent, nested);
#else
	return 0;
#endif
}

static inline int
mango_compat_devlink_info_driver_name_put(struct devlink_info_req *req,
					  const char *name)
{
#ifdef MANGO_COMPAT_HAS_DEVLINK_DRIVER_NAME_PUT
	return devlink_info_driver_name_put(req, name);
#else
	return 0;
#endif
}

#endif
