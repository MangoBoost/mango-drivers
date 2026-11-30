// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>
#include <linux/rcupdate.h>

#include "internal.h"
#include "meta.h"
#include "../mango_mgmt_rpc_macros.h"

MANGO_MGMT_RPC_DEFINE(mango_mgmt_meta_introspect, MANGO_MGMT_SCOPE_DEVID)
{
	struct mango_mgmt_device_entry *entry = priv;
	struct mango_mgmt_project *proj;

	res->status = 0;
	res->ready = 0;

	if (args->target_prj_id >= MANGO_MGMT_PRJ_MAX) {
		res->status = -EINVAL;
		return 0;
	}

	proj = rcu_dereference(mango_mgmt_projects[args->target_prj_id]);
	if (!proj)
		return 0;

	switch ((enum mango_mgmt_rpc_scope)args->scope) {
	case MANGO_MGMT_SCOPE_DEVID:
		res->ready =
			rcu_dereference(entry->inst_devid[args->target_prj_id])
				? 1
				: 0;
		break;
	case MANGO_MGMT_SCOPE_PORT:
		if (args->target_port >= MANGO_MGMT_MAX_PORTS) {
			res->status = -EINVAL;
			break;
		}
		res->ready =
			rcu_dereference(entry->inst_port[args->target_prj_id]
							[args->target_port])
				? 1
				: 0;
		break;
	default:
		res->status = -EINVAL;
		break;
	}
	return 0;
}

static const struct mango_mgmt_proc_desc
	mango_mgmt_meta_ops[MANGO_MGMT_META_OP_MAX] = {
		[MANGO_MGMT_META_OP_INTROSPECT] =
			MANGO_MGMT_OP_ENTRY(mango_mgmt_meta_introspect),
	};

int mango_mgmt_meta_module_init(void)
{
	return mango_mgmt_register_project(MANGO_MGMT_PRJ_META,
					   mango_mgmt_meta_ops,
					   MANGO_MGMT_META_OP_MAX);
}

void mango_mgmt_meta_module_exit(void)
{
	mango_mgmt_unregister_project(MANGO_MGMT_PRJ_META);
}

int mango_mgmt_meta_attach_dev(struct mango_mgmt_device_entry *entry)
{
	return mango_mgmt_attach_devid(MANGO_MGMT_PRJ_META, entry->devid,
				       entry);
}

void mango_mgmt_meta_detach_dev(struct mango_mgmt_device_entry *entry)
{
	mutex_lock(&mango_mgmt_projects_lock);
	rcu_assign_pointer(entry->inst_devid[MANGO_MGMT_PRJ_META], NULL);
	mutex_unlock(&mango_mgmt_projects_lock);
	synchronize_rcu();
}

bool mango_mgmt_check_soc_prj_devid(int devid, u32 prj_id)
{
	u32 ready = 0;

	if (mango_mgmt_meta_introspect_rpc(devid, prj_id,
					   MANGO_MGMT_SCOPE_DEVID, 0, &ready))
		return false;
	return ready != 0;
}
EXPORT_SYMBOL_GPL(mango_mgmt_check_soc_prj_devid);

bool mango_mgmt_check_soc_prj_port(int devid, u32 prj_id, u32 port)
{
	u32 ready = 0;

	if (mango_mgmt_meta_introspect_rpc(devid, prj_id, MANGO_MGMT_SCOPE_PORT,
					   port, &ready))
		return false;
	return ready != 0;
}
EXPORT_SYMBOL_GPL(mango_mgmt_check_soc_prj_port);
