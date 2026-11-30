/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_SMC_INTERNAL_H
#define SMI_SMC_INTERNAL_H

#include <linux/sched.h>
#include <linux/wait.h>

#include "smi_smc_control.h"
#include "smi_v2_pub.h"

struct smc_control_ctx {
	struct device *dev;
	struct smi_cmd *cmd;
	struct smc_version version;
	struct task_struct *heartbeat_thread;
	struct pf_dev_struct *pf_dev;
	smc_event_callback event_cb;
	struct task_struct *logging_thread;
	wait_queue_head_t log_init_wq;
	bool log_init_done;
	struct smi_pub_scratch pub_scratch;
};

#endif
