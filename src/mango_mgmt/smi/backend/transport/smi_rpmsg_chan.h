/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_RPMSG_CHAN_H
#define SMI_RPMSG_CHAN_H

#include <linux/completion.h>
#include <linux/mutex.h>
#include <linux/types.h>

struct smi_boot_dialect;

struct smi_rpmsg_chan {
	struct mutex lock;
	void *dev;
	u32 epoch;
	const struct smi_boot_dialect *dialect;
	struct completion up;
};

void smi_rpmsg_chan_init(struct smi_rpmsg_chan *c);

void smi_rpmsg_chan_arm(struct smi_rpmsg_chan *c);

void smi_rpmsg_chan_up(struct smi_rpmsg_chan *c, void *dev,
		       const struct smi_boot_dialect *dialect);
void smi_rpmsg_chan_down(struct smi_rpmsg_chan *c, void *dev);

int smi_rpmsg_chan_await(struct smi_rpmsg_chan *c, unsigned int ms,
			 const struct smi_boot_dialect **dialect, u32 *epoch);

bool smi_rpmsg_chan_current(struct smi_rpmsg_chan *c, u32 epoch);

int smi_rpmsg_chan_send(struct smi_rpmsg_chan *c, u32 epoch,
			int (*send)(void *dev, void *buf, int len), void *buf,
			int len);

#endif
