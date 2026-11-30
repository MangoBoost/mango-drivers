// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/hwmon.h>
#include <linux/types.h>

#include "contract/smi/smi_abi.h"

#include "core/smi_sensor.h"

#include "smi_hwmon.h"
#include "smi_top.h"

struct smi_attr_info smi_hwmon_attr_info(enum smi_sensor_attribute attr)
{
	switch (attr) {
	case SENSOR_ATTR_INSTANT:
	case SENSOR_ATTR_STATUS:
		return (struct smi_attr_info){ .live = true };

	case SENSOR_ATTR_AVERAGE:
		return (struct smi_attr_info){ .mask = SMI_SENS_MASK_AVG,
					       .live = true };

	case SENSOR_ATTR_MAX:
		return (struct smi_attr_info){ .mask = SMI_SENS_MASK_PEAK,
					       .live = true };

	case SENSOR_ATTR_WARN:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_UPPER_WARN
		};

	case SENSOR_ATTR_CRIT:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_UPPER_CRIT
		};

	case SENSOR_ATTR_FATAL:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_UPPER_FATAL
		};

	case SENSOR_ATTR_LWARN:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_LOWER_WARN
		};

	case SENSOR_ATTR_LCRIT:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_LOWER_CRIT
		};

	case SENSOR_ATTR_WARN_A:
		return (struct smi_attr_info){ .mask = SMI_SENS_MASK_UPPER_WARN,
					       .live = true };

	case SENSOR_ATTR_CRIT_A:
		return (struct smi_attr_info){ .mask = SMI_SENS_MASK_UPPER_CRIT,
					       .live = true };

	case SENSOR_ATTR_FATAL_A:
		return (struct smi_attr_info){
			.mask = SMI_SENS_MASK_UPPER_FATAL, .live = true
		};

	case SENSOR_ATTR_INVALID:
		break;
	}

	return (struct smi_attr_info){ 0 };
}

int smi_hwmon_thr_slot(enum smi_sensor_attribute attr, enum smi_thr *slot)
{
	const u8 mask = smi_hwmon_attr_info(attr).mask;

	if (!mask || (mask >= BIT(SMI_THR_CNT)))
		return -EINVAL;

	*slot = (enum smi_thr)__ffs(mask);
	return 0;
}

int smi_hwmon_attr_value(const struct smi_sensor *rec,
			 enum smi_sensor_attribute attr, s64 *value)
{
	enum smi_thr slot;

	if (!rec || !value)
		return -EINVAL;

	switch (attr) {
	case SENSOR_ATTR_INSTANT:
		*value = rec->value;
		return 0;

	case SENSOR_ATTR_AVERAGE:
		if (!(rec->mask & SMI_SENS_MASK_AVG))
			return -ENODATA;
		*value = rec->avg;
		return 0;

	case SENSOR_ATTR_MAX:
		if (!(rec->mask & SMI_SENS_MASK_PEAK))
			return -ENODATA;
		*value = rec->max;
		return 0;

	case SENSOR_ATTR_STATUS:
		*value = (s64)rec->status;
		return 0;

	default:
		break;
	}

	if (smi_hwmon_thr_slot(attr, &slot))
		return -EINVAL;

	if (!(rec->mask & BIT(slot)))
		return -EINVAL;

	*value = rec->thr[slot];
	return 0;
}

int smi_hwmon_scale(enum hwmon_sensor_types type, int8_t unit_exp, s64 val,
		    long *out)
{
	s64 scaled = 0;
	int to, ret;

	switch (type) {
	case hwmon_temp:
	case hwmon_curr:
	case hwmon_in:
		to = -3;
		break;

	case hwmon_power:
		to = -6;
		break;

	default:
		return -EINVAL;
	}

	if (!out)
		return -EINVAL;

	ret = smi_scale_pow10(val, unit_exp, to, &scaled);
	if (ret)
		return ret;

	if ((scaled > LONG_MAX) || (scaled < LONG_MIN))
		return -ERANGE;

	*out = (long)scaled;
	return 0;
}

int smi_hwmon_set_interval(struct pf_dev_struct *pf_dev, long ms)
{
	if (!pf_dev)
		return -EINVAL;
	if ((ms < 0) || (ms > U16_MAX))
		return -EINVAL;

	WRITE_ONCE(pf_dev->sensor_refresh, (uint16_t)ms);
	return 0;
}
