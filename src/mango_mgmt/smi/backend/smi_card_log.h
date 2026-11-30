/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_CARD_LOG_H
#define SMI_CARD_LOG_H

#include <linux/mutex.h>
#include <linux/types.h>

#include "transport/smi_boot.h"

struct device;
struct smi_transport;

struct smi_card_log {
	struct mutex lock;
	u32 next;
	bool valid;
	bool stopped;
};

struct smi_card_log_batch {
	u32 lost;
	u32 count;
	char (*text)[SMI_LOG_SNAPSHOT_BYTES];
};

void smi_card_log_init(struct smi_card_log *log);

void smi_card_log_forget(struct smi_card_log *log);

void smi_card_log_read(struct smi_card_log *log, struct device *dev,
		       struct smi_transport *tp);

void smi_card_log_stop(struct smi_card_log *log, struct device *dev,
		       struct smi_transport *tp);

int smi_card_log_take(struct smi_transport *tp, struct smi_card_log *log,
		      struct smi_card_log_batch *batch);

#endif
