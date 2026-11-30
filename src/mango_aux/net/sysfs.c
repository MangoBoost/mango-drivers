// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/sysfs.h>

#include <export.h>

#include "net.h"

static ssize_t dump_qpair_store(struct device *dev,
				struct device_attribute *attr, const char *buf,
				size_t count)
{
	struct mango_net_dev *net = dev_get_drvdata(dev);
	struct mango_core_dev *core;
	uint32_t qid;

	if (!net)
		return -EIO;

	if (sscanf(buf, "%u", &qid) != 1)
		return -EIO;

	core = net->core;

	BUG_ON(!core);

	mango_net_dump_qpair(net, qid);

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(dump_qpair);

static struct attribute *mango_net_attrs_control[] = {
	&dev_attr_dump_qpair.attr, NULL
};

static const struct attribute_group mango_net_control_group = {
	.name = "control",
	.attrs = mango_net_attrs_control
};

const struct attribute_group *mango_net_attr_groups[] = {
	&mango_net_control_group,
	NULL,
};
