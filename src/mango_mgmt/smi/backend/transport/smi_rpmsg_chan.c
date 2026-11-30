// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>
#include <linux/jiffies.h>

#include "smi_rpmsg_chan.h"

void smi_rpmsg_chan_init(struct smi_rpmsg_chan *c)
{
	mutex_init(&c->lock);
	c->dev = NULL;
	c->epoch = 0;
	c->dialect = NULL;
	init_completion(&c->up);
}

void smi_rpmsg_chan_arm(struct smi_rpmsg_chan *c)
{
	reinit_completion(&c->up);
}

void smi_rpmsg_chan_up(struct smi_rpmsg_chan *c, void *dev,
		       const struct smi_boot_dialect *dialect)
{
	mutex_lock(&c->lock);
	c->dev = dev;
	c->dialect = dialect;
	if (!++c->epoch)
		c->epoch = 1;
	mutex_unlock(&c->lock);
	complete(&c->up);
}

void smi_rpmsg_chan_down(struct smi_rpmsg_chan *c, void *dev)
{
	mutex_lock(&c->lock);
	if (c->dev == dev)
		c->dev = NULL;
	mutex_unlock(&c->lock);
}

int smi_rpmsg_chan_await(struct smi_rpmsg_chan *c, unsigned int ms,
			 const struct smi_boot_dialect **dialect, u32 *epoch)
{
	mutex_lock(&c->lock);
	if (!c->dev) {
		mutex_unlock(&c->lock);
		if (!wait_for_completion_timeout(&c->up, msecs_to_jiffies(ms)))
			return -EPROBE_DEFER;
		mutex_lock(&c->lock);
	}
	if (!c->dev) {
		mutex_unlock(&c->lock);
		return -EPROBE_DEFER;
	}
	if (dialect)
		*dialect = c->dialect;
	*epoch = c->epoch;
	mutex_unlock(&c->lock);
	return 0;
}

bool smi_rpmsg_chan_current(struct smi_rpmsg_chan *c, u32 epoch)
{
	bool current_one;

	mutex_lock(&c->lock);
	current_one = c->dev && c->epoch == epoch;
	mutex_unlock(&c->lock);
	return current_one;
}

int smi_rpmsg_chan_send(struct smi_rpmsg_chan *c, u32 epoch,
			int (*send)(void *dev, void *buf, int len), void *buf,
			int len)
{
	int ret = -ENOTCONN;

	mutex_lock(&c->lock);
	if (c->dev && c->epoch == epoch)
		ret = send(c->dev, buf, len);
	mutex_unlock(&c->lock);

	return ret == -ENOMEM ? -ENOBUFS : ret;
}
