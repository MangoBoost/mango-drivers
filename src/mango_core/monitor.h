// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_MONITOR_H_
#define _MANGO_CORE_MONITOR_H_

#include "dev.h"

struct mango_mgmt_sensor_reading;

enum mango_monitor_info {
	MANGO_MONITOR_INFO_UNKNOWN = 0,
	MANGO_MONITOR_INFO_SERIAL,
	MANGO_MONITOR_INFO_MACADDR,
};

enum mango_monitor_sensor {
	MANGO_MONITOR_SENSOR_TOTAL_POWER = 0,
	MANGO_MONITOR_SENSOR_TEMP_BOARD,
	MANGO_MONITOR_SENSOR_TEMP_FPGA,
	MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
	MANGO_MONITOR_SENSOR_MAX
};

struct mango_core_monitor {
	atomic_long_t serial_number;
	atomic_long_t mac_address;
};

int mango_core_monitor_init(struct mango_core_dev *);
void mango_core_monitor_cleanup(struct mango_core_dev *);
int mango_core_monitor_get_sensor(struct mango_core_dev *core,
				  enum mango_monitor_sensor sensor,
				  struct mango_mgmt_sensor_reading *out);
int mango_core_monitor_register_alarm_notifier(struct mango_core_dev *core,
					       struct notifier_block *nb);
int mango_core_monitor_unregister_alarm_notifier(struct mango_core_dev *core,
						 struct notifier_block *nb);
char *mango_core_monitor_get_card_info(struct mango_core_dev *core,
				       enum mango_monitor_info info);

#endif
