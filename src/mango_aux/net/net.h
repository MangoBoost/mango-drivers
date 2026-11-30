// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_NET_DEV_H_
#define _MANGO_NET_DEV_H_

#include <linux/pci.h>
#include <linux/notifier.h>

#include <export.h>

struct mango_net_dev {
	struct mango_core_dev *core;
	struct mango_aux_dev *aux;
	struct device *dev;

	struct net_device *ndev;
	unsigned long handle;

	struct notifier_block alarm_nb;
	bool alarm_nb_registered;
};

struct mango_net_dev *mango_net_alloc(struct mango_aux_dev *);
void mango_net_free(struct mango_net_dev *);
int mango_net_start(struct mango_net_dev *);
void mango_net_stop(struct mango_net_dev *);

int mango_net_cmd_handler(struct mango_aux_dev *, enum mango_aux_cmd, void *);

int mango_net_dump_qpair(struct mango_net_dev *, uint32_t);

#endif
