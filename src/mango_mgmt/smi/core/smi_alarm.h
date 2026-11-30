/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_ALARM_H
#define SMI_ALARM_H

#include <linux/types.h>

#include "smi_api.h"

struct device;
struct pf_dev_struct;
struct smi_alarm;

struct smi_alarm_info {
	enum smi_alarm_type type;
	int sensor_id;
	int8_t unit_exp;
	s64 thresholds[SMI_ALARM_SEVERITY_MAX];
	s64 default_thresholds[SMI_ALARM_SEVERITY_MAX];
	bool supported[SMI_ALARM_SEVERITY_MAX];
	bool is_raised[SMI_ALARM_SEVERITY_MAX];
	unsigned long last_alarm_time[SMI_ALARM_SEVERITY_MAX];

	bool enabled;
};

int smi_alarm_init(struct pf_dev_struct *pf_dev);

void smi_alarm_evaluate(struct pf_dev_struct *pf_dev);

#endif
