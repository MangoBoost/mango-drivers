// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_SMI_API_H_
#define _MANGO_MGMT_SMI_API_H_

#include <linux/notifier.h>
#include <linux/types.h>

enum smi_alarm_type {
	SMI_ALARM_FPGA_OVER_TEMP,
	SMI_ALARM_BOARD_OVER_TEMP,
	SMI_ALARM_ETH_OVER_TEMP,
	SMI_ALARM_MAX
};

enum smi_alarm_state { SMI_ALARM_STATE_RAISED, SMI_ALARM_STATE_CLEARED };

enum smi_alarm_severity {
	SMI_ALARM_SEVERITY_WARN,
	SMI_ALARM_SEVERITY_CRIT,
	SMI_ALARM_SEVERITY_FATAL,
	SMI_ALARM_SEVERITY_MAX
};

enum smi_bus_type {
	SMI_BUS_TYPE_PCI,
	SMI_BUS_TYPE_PLT,
};

struct smi_hw_address {
	enum smi_bus_type bus_type;
	union {
		struct platform_device *plt_dev;
		struct pci_dev *pci_dev;
	};
};

struct smi_alarm_event {
	struct smi_hw_address addr;
	enum smi_alarm_type type;
	enum smi_alarm_state action;
	enum smi_alarm_severity severity;
	long current_value;
	long threshold;
};

enum smi_sensor_type {
	SMI_SENSOR_POWER = 0,
	SMI_SENSOR_TEMP,
	SMI_SENSOR_TEMP_BOARD,
	SMI_SENSOR_TEMP_FPGA,
	SMI_SENSOR_TEMP_ETHERNET,
	SMI_SENSOR_MAX
};

enum smi_sensor_threshold {
	SMI_SENSOR_THRESHOLD_LOWER_FATAL = 0,
	SMI_SENSOR_THRESHOLD_LOWER_CRIT,
	SMI_SENSOR_THRESHOLD_LOWER_WARN,
	SMI_SENSOR_THRESHOLD_UPPER_WARN,
	SMI_SENSOR_THRESHOLD_UPPER_CRIT,
	SMI_SENSOR_THRESHOLD_UPPER_FATAL,
	SMI_SENSOR_THRESHOLD_MAX
};

#define SMI_SENSOR_HAS_VALUE BIT(0)
#define SMI_SENSOR_HAS_MIN BIT(1)
#define SMI_SENSOR_HAS_MAX BIT(2)
#define SMI_SENSOR_HAS_AVG BIT(3)

struct smi_sensor_report {
	s64 value;
	s64 min;
	s64 max;
	s64 avg;
	u32 fields_valid;
	s64 thresholds[SMI_SENSOR_THRESHOLD_MAX];
	u32 thresholds_valid;
	u8 status;
};

enum smi_board_info {
	SMI_BOARD_INFO_MAC_ADDR,
	SMI_BOARD_INFO_SERIAL_NUMBER,
	SMI_BOARD_INFO_MAX
};

struct smi_qsfp_status {
	u16 speed_gbps;
	bool link_up;
	bool cable_present;
	u8 cage;
	u32 raw;
};

int mango_mgmt_smi_init(void);

void mango_mgmt_smi_exit(void);

int mango_mgmt_smi_get_board_info(const char *hw_addr, enum smi_board_info type,
				  u8 *buf, size_t len);

int mango_mgmt_smi_get_fw_version(const char *hw_addr, char *buf, size_t len);

int mango_mgmt_smi_register_alarm_notifier(struct notifier_block *nb);

int mango_mgmt_smi_unregister_alarm_notifier(struct notifier_block *nb);

int mango_mgmt_smi_get_sensor_info(const char *hw_addr,
				   enum smi_sensor_type type,
				   struct smi_sensor_report *out);

#endif
