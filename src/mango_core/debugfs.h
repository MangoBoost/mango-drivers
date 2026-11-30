/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DEBUGFS_H_
#define _MANGO_CORE_DEBUGFS_H_

#include "export.h"

struct dentry;
struct mango_core_debugfs;

void mango_core_debugfs_register(void);

void mango_core_debugfs_unregister(void);

struct dentry *mango_core_debugfs_root(void);

struct mango_core_debugfs *mango_core_debugfs_add(struct mango_core_dev *core);

void mango_core_debugfs_remove(struct mango_core_debugfs *dbg);

struct dentry *mango_core_debugfs_dir(struct mango_core_debugfs *dbg);

struct dentry *mango_core_debugfs_res_dir(struct mango_core_debugfs *dbg);

struct dentry *mango_core_debugfs_get_res_root(struct mango_core_dev *core);

#endif
