// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_MONITOR_H_
#define _MANGO_MGMT_MONITOR_H_

#include "dev.h"

#include <monitor_api.h>

enum mango_mgmt_monitor_type {
	MGMT_MONITOR_TYPE_SMI = 0,
	MGMT_MONITOR_TYPE_NUM,
};

enum mango_mgmt_monitor_power {
	MGMT_MONITOR_POWER_MAX = 0,
	MGMT_MONITOR_POWER_AVG,
	MGMT_MOINTOR_POWER_NUM,
};

enum mango_mgmt_monitor_temp {
	MGMT_MONITOR_TEMP_MAX = 0,
	MGMT_MONITOR_TEMP_AVG,
	MGMT_MOINTOR_TEMP_NUM,
};

enum mango_mgmt_monitor_temp_src {
	MGMT_MONITOR_TEMP_SRC_BOARD = 0,
	MGMT_MONITOR_TEMP_SRC_FPGA,
	MGMT_MONITOR_TEMP_SRC_ETHERNET,
	MGMT_MONITOR_TEMP_SRC_NUM,
};

enum mango_mgmt_monitor_info {
	MGMT_MONITOR_INFO_SERIAL = 0,
	MGMT_MONITOR_INFO_MACADDR,
	MGMT_MOINTOR_INFO_NUM,
};

struct mango_mgmt_monitor {
	enum mango_mgmt_monitor_type type;

	int (*claim)(struct mango_mgmt_dev *);
	int (*get_sensor)(struct mango_mgmt_dev *,
			  enum mango_mgmt_monitor_sensor sensor,
			  struct mango_mgmt_sensor_reading *out);
	ssize_t (*get_info)(struct mango_mgmt_dev *,
			    enum mango_mgmt_monitor_info, u8 *buf, size_t len);
	int (*register_alarm_notifier)(struct mango_mgmt_dev *,
				       struct notifier_block *);
	int (*unregister_alarm_notifier)(struct mango_mgmt_dev *,
					 struct notifier_block *);
};

struct mango_mgmt_monitor *mango_mgmt_monitor_get(struct mango_mgmt_dev *);

ssize_t mango_mgmt_monitor_check_info(enum mango_mgmt_monitor_info info,
				      const u8 *buf, ssize_t ret);

int mango_mgmt_monitor_register(void);
void mango_mgmt_monitor_unregister(void);

#endif
