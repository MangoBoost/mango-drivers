// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_HWMON_H
#define SMI_LEGACY_HWMON_H

#include <linux/hwmon.h>
#include <linux/types.h>

#include "smi_hwmon.h"

struct device;
struct pf_dev_struct;

int smi_hwmon_v1_register(struct device *dev, struct pf_dev_struct *pf_dev);

int smi_hwmon_v1_chan(struct pf_dev_struct *pf_dev,
		      enum hwmon_sensor_types type, int channel, uint8_t *rid,
		      uint8_t *id);

const char *smi_legacy_status_name(int status);

int read_sensor_val(struct pf_dev_struct *pf_dev, enum hwmon_sensor_types type,
		    enum smi_sensor_attribute smi_attr, int channel, long *val,
		    const char **status, bool *fresh);

#endif
