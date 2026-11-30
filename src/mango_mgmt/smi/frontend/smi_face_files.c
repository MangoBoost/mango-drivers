// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/kernel.h>
#include <linux/sysfs.h>

#include "smi_face_files.h"

static ssize_t face_state_show(struct device *dev, struct device_attribute *da,
			       char *buf)
{
	const struct smi_face_state *state =
		container_of(da, struct smi_face_state, attr);

	return state->show(dev, state->ctx, state->num, buf);
}

int smi_face_state_create(struct device *dev, struct smi_face_state *state,
			  const char *prefix, u32 num,
			  ssize_t (*show)(struct device *dev, void *ctx,
					  u32 num, char *buf),
			  void *ctx)
{
	int ret;

	state->show = show;
	state->ctx = ctx;
	state->num = num;
	scnprintf(state->name, sizeof(state->name), "%s%u_state", prefix, num);
	sysfs_attr_init(&state->attr.attr);
	state->attr.attr.name = state->name;
	state->attr.attr.mode = 0444;
	state->attr.show = face_state_show;

	ret = device_create_file(dev, &state->attr);
	if (ret)
		state->attr.attr.name = NULL;
	return ret;
}

void smi_face_state_remove(struct device *dev, struct smi_face_state *state)
{
	if (!state->attr.attr.name)
		return;
	device_remove_file(dev, &state->attr);
	state->attr.attr.name = NULL;
}

void smi_face_state_notify(struct device *dev,
			   const struct smi_face_state *state)
{
	sysfs_notify(&dev->kobj, NULL, state->name);
}
