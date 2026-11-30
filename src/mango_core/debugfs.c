// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/debugfs.h>
#include <linux/slab.h>

#include "dev.h"
#include "debugfs.h"

#define MANGO_CORE_DEBUGFS_ROOT "mango"

static struct dentry *mango_core_debugfs_root_dir;

struct mango_core_debugfs {
	struct dentry *dir;
	struct dentry *res;
};

void mango_core_debugfs_register(void)
{
	mango_core_debugfs_root_dir =
		debugfs_create_dir(MANGO_CORE_DEBUGFS_ROOT, NULL);
}

void mango_core_debugfs_unregister(void)
{
	debugfs_remove_recursive(mango_core_debugfs_root_dir);
	mango_core_debugfs_root_dir = NULL;
}

struct dentry *mango_core_debugfs_root(void)
{
	return IS_ERR_OR_NULL(mango_core_debugfs_root_dir)
		       ? NULL
		       : mango_core_debugfs_root_dir;
}

struct mango_core_debugfs *mango_core_debugfs_add(struct mango_core_dev *core)
{
	struct dentry *root = mango_core_debugfs_root();
	struct mango_core_debugfs *dbg;

	if (!root)
		return NULL;

	dbg = kzalloc(sizeof(*dbg), GFP_KERNEL);
	if (!dbg)
		return NULL;

	dbg->dir = debugfs_create_dir(dev_name(core->dev), root);
	if (IS_ERR_OR_NULL(dbg->dir)) {
		kfree(dbg);
		return NULL;
	}

	dbg->res = debugfs_create_dir("resources", dbg->dir);

	return dbg;
}

void mango_core_debugfs_remove(struct mango_core_debugfs *dbg)
{
	if (!dbg)
		return;

	debugfs_remove_recursive(dbg->dir);
	kfree(dbg);
}

struct dentry *mango_core_debugfs_dir(struct mango_core_debugfs *dbg)
{
	return dbg ? dbg->dir : NULL;
}

struct dentry *mango_core_debugfs_res_dir(struct mango_core_debugfs *dbg)
{
	return dbg && !IS_ERR_OR_NULL(dbg->res) ? dbg->res : NULL;
}
