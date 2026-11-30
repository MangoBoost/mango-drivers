// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_HWMON_H
#define SMI_HWMON_H

#include <linux/hwmon.h>

#include "contract/smi/smi_abi.h"

struct pf_dev_struct;
struct smi_sensor;

enum smi_sensor_attribute {
	SENSOR_ATTR_INSTANT,
	SENSOR_ATTR_MAX,
	SENSOR_ATTR_AVERAGE,
	SENSOR_ATTR_STATUS,
	SENSOR_ATTR_WARN,
	SENSOR_ATTR_WARN_A,
	SENSOR_ATTR_CRIT,
	SENSOR_ATTR_CRIT_A,
	SENSOR_ATTR_FATAL,
	SENSOR_ATTR_FATAL_A,
	SENSOR_ATTR_LWARN,
	SENSOR_ATTR_LCRIT,
	SENSOR_ATTR_INVALID,
};

struct smi_attr_info {
	u8 mask;
	bool live;
};

struct smi_attr_info smi_hwmon_attr_info(enum smi_sensor_attribute attr);

int smi_hwmon_thr_slot(enum smi_sensor_attribute attr, enum smi_thr *slot);
int smi_hwmon_attr_value(const struct smi_sensor *rec,
			 enum smi_sensor_attribute attr, s64 *value);
int smi_hwmon_scale(enum hwmon_sensor_types type, int8_t unit_exp, s64 val,
		    long *out);

int smi_hwmon_set_interval(struct pf_dev_struct *pf_dev, long ms);

#endif
