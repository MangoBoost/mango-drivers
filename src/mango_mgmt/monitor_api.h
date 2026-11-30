// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_MONITOR_API_H_
#define _MANGO_MGMT_MONITOR_API_H_

#include <linux/bits.h>
#include <linux/notifier.h>
#include <linux/types.h>

enum mango_mgmt_monitor_card_info {
	MANGO_MGMT_MONITOR_CARD_INFO_SERIAL = 0,
	MANGO_MGMT_MONITOR_CARD_INFO_MACADDR,
};

#define MANGO_MGMT_MONITOR_SERIAL_LEN 32
#define MANGO_MGMT_MONITOR_MACADDR_LEN 8

enum mango_mgmt_monitor_sensor {
	MANGO_MGMT_MONITOR_SENSOR_TOTAL_POWER = 0,
	MANGO_MGMT_MONITOR_SENSOR_TEMP_BOARD,
	MANGO_MGMT_MONITOR_SENSOR_TEMP_FPGA,
	MANGO_MGMT_MONITOR_SENSOR_TEMP_ETHERNET,
	MANGO_MGMT_MONITOR_SENSOR_MAX
};

enum mango_mgmt_sensor_threshold {
	MANGO_MGMT_SENSOR_THRESHOLD_LOWER_FATAL = 0,
	MANGO_MGMT_SENSOR_THRESHOLD_LOWER_CRIT,
	MANGO_MGMT_SENSOR_THRESHOLD_LOWER_WARN,
	MANGO_MGMT_SENSOR_THRESHOLD_UPPER_WARN,
	MANGO_MGMT_SENSOR_THRESHOLD_UPPER_CRIT,
	MANGO_MGMT_SENSOR_THRESHOLD_UPPER_FATAL,
	MANGO_MGMT_SENSOR_THRESHOLD_MAX
};

#define MANGO_MGMT_SENSOR_HAS_VALUE BIT(0)
#define MANGO_MGMT_SENSOR_HAS_MIN BIT(1)
#define MANGO_MGMT_SENSOR_HAS_MAX BIT(2)
#define MANGO_MGMT_SENSOR_HAS_AVG BIT(3)

struct mango_mgmt_sensor_reading {
	s64 value;
	s64 min;
	s64 max;
	s64 avg;
	u32 fields_valid;
	s64 thresholds[MANGO_MGMT_SENSOR_THRESHOLD_MAX];
	u32 thresholds_valid;
	u8 status;
};

int mango_mgmt_monitor_get_info(const char *hw_addr,
				enum mango_mgmt_monitor_card_info type, u8 *buf,
				size_t len);

int mango_mgmt_monitor_get_sensor(const char *hw_addr,
				  enum mango_mgmt_monitor_sensor sensor,
				  struct mango_mgmt_sensor_reading *out);

int mango_mgmt_monitor_register_alarm_notifier(const char *hw_addr,
					       struct notifier_block *nb);

int mango_mgmt_monitor_unregister_alarm_notifier(const char *hw_addr,
						 struct notifier_block *nb);

#endif
