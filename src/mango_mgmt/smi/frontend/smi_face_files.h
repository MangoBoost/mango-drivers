/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_FACE_FILES_H
#define SMI_FACE_FILES_H

#include <linux/device.h>
#include <linux/types.h>

struct smi_face_state {
	struct device_attribute attr;
	ssize_t (*show)(struct device *dev, void *ctx, u32 num, char *buf);
	void *ctx;
	u32 num;
	char name[24];
};

int smi_face_state_create(struct device *dev, struct smi_face_state *state,
			  const char *prefix, u32 num,
			  ssize_t (*show)(struct device *dev, void *ctx,
					  u32 num, char *buf),
			  void *ctx);
void smi_face_state_remove(struct device *dev, struct smi_face_state *state);
void smi_face_state_notify(struct device *dev,
			   const struct smi_face_state *state);

#endif
