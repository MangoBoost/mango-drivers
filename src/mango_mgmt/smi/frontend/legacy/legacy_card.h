/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_CARD_H
#define SMI_LEGACY_CARD_H

#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/types.h>

#include "smi_fpt.h"
#include "smi_pub_files.h"
#include "smi_top.h"

struct smi_legacy_card {
	struct list_head apps;
	struct mutex app_lock;
	struct smi_pub_files pub_files;
	struct smi_fpt_copy fpt;
	struct mutex fpt_lock;
};

static inline struct smi_legacy_card *
smi_legacy_card(const struct pf_dev_struct *pf_dev)
{
	return pf_dev->frontend.face_priv;
}

int smi_legacy_app_add(struct pf_dev_struct *pf_dev, struct task_struct *task);
int smi_legacy_app_del(struct pf_dev_struct *pf_dev, struct task_struct *task);

#endif
