/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DEV_PRIV_H_
#define _MANGO_CORE_DEV_PRIV_H_

#include <linux/eventfd.h>
#include <linux/workqueue.h>

#include "dev.h"
#include "regmap/common.h"
#include "shell/profile.h"

struct devlink;
struct mango_core_debugfs;

#define TO_CORE_PRIV(core) container_of(core, struct mango_core_priv, core)

struct irq_handler_entry {
	irqreturn_t (*handler)(int, void *);
	void *data;
	struct list_head list;
};

struct irq_handler_list {
	struct list_head handlers;
	struct eventfd_ctx *efd_ctx;
	int efd;
	struct file *efd_owner;
	spinlock_t lock;
};

struct mango_core_priv {
	struct mango_core_dev core;
	struct mango_core_dma *dma;

	struct mango_cdev *cdev;

	struct mango_aux_dev *aux[MANGO_AUX_MAX];
	struct mutex aux_lock;
	struct mutex shell_reset_lock;
	spinlock_t aux_slot_lock;

	struct irq_handler_list intr_handlers[MAX_IRQ_VECS];

	struct shell_regmap shell_regmap;
	struct mango_shell_profile shell;
	DECLARE_BITMAP(slot_queues[MANGO_AUX_MAX][2], MANGO_SHELL_QID_MAX);
	u32 shell_config;
	u32 shell_feature;

	struct mango_core_failure failure;
	char fail_summary[80];
	atomic_t fail_claimed;
	int caution_cookie;
	struct work_struct fail_work;
	spinlock_t fence_lock;
	bool fence_warned;

	struct notifier_block thermal_nb;
	bool thermal_nb_registered;
	bool thermal_remove_err_logged;
	bool thermal_remove_retry_logged;
	char thermal_summary[80];

	unsigned long reset_detached;
	bool resetting;
	bool reset_done_pending;
	struct work_struct reset_work;

	struct devlink *devlink;

	struct mango_core_debugfs *debugfs;

	bool initialized;
};

#endif
