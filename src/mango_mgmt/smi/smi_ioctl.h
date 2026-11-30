/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_IOCTL_H
#define SMI_IOCTL_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stdint.h>
#include <sys/ioctl.h>
#endif

#define SMI_IOC_FPT_UPDATE_MAGIC (0xAAAAAAAA)
#define SMI_IOC_SENSOR_STATUS_LEN (40)
#define SMI_IOC_DATA_PAYLOAD_MAX_SZ (152 * 1024 * 1024)
#define SMI_IOC_EEPROM_MAX_XFER (1024)
#define SMI_IOC_SHELL_MAX_LINE (255)
#define SMI_IOC_SHELL_MAX_OUT (64 * 1024)
#define SMI_IOC_LED_MAX_TIMEOUT_S (600)

struct smi_ioc_data_payload {
	uint32_t size;
	unsigned long addr;
	uint8_t boot_device;
	uint32_t partition;
	uint32_t src_device;
	uint32_t src_part;
	uint32_t dest_device;
	uint32_t dest_part;
	bool cap_override;
	int efd;
};

enum smi_ioc_sensor_type {
	IOC_SENSOR_TYPE_TEMP,
	IOC_SENSOR_TYPE_VOLTAGE,
	IOC_SENSOR_TYPE_CURRENT,
	IOC_SENSOR_TYPE_POWER,
	IOC_SENSOR_TYPE_QSFP,
};

struct smi_ioc_sensor_value {
	long val;
	char status[SMI_IOC_SENSOR_STATUS_LEN];
	bool fresh;
	int hwmon_channel;
	int sensor_type;
};

struct smi_ioc_fpt_hdr_value {
	uint8_t boot_device;
	uint8_t version;
	uint8_t hdr_size;
	uint8_t entry_size;
	uint8_t num_entries;
};

struct smi_ioc_fpt_partition_value {
	uint8_t boot_device;
	uint32_t partition;
	uint32_t type;
	uint32_t base_addr;
	uint32_t partition_size;
};

struct smi_ioc_eeprom_payload {
	unsigned long addr;
	uint16_t len;
	uint8_t offset;
};

struct smi_ioc_shell_payload {
	uint64_t cmd;
	uint64_t out;
	uint32_t cmd_len;
	uint32_t out_cap;
	uint32_t out_len;
	uint32_t dropped;
};

struct smi_ioc_led_payload {
	uint8_t op;
	uint8_t id;
	uint8_t color;
	uint8_t rsvd;
	uint32_t timeout_s;
};

enum smi_ioc_app_setup {
	IOC_APP_SETUP_REGISTER,
	IOC_APP_SETUP_DEREGISTER,
};

#define SMI_IOC_MAGIC 'a'
#define SMI_IOC_DOWNLOAD_PDI                                                   \
	_IOW(SMI_IOC_MAGIC, 0, struct smi_ioc_data_payload *)
#define SMI_IOC_GET_SENSOR_VALUE                                               \
	_IOWR(SMI_IOC_MAGIC, 3, struct smi_ioc_sensor_value *)
#define SMI_IOC_DEVICE_BOOT                                                    \
	_IOW(SMI_IOC_MAGIC, 4, struct smi_ioc_data_payload *)
#define SMI_IOC_COPY_PARTITION                                                 \
	_IOW(SMI_IOC_MAGIC, 5, struct smi_ioc_data_payload *)
#define SMI_IOC_SET_SENSOR_REFRESH _IO(SMI_IOC_MAGIC, 6)
#define SMI_IOC_GET_FPT_HDR                                                    \
	_IOR(SMI_IOC_MAGIC, 7, struct smi_ioc_fpt_hdr_value *)
#define SMI_IOC_GET_FPT_PARTITION                                              \
	_IOWR(SMI_IOC_MAGIC, 8, struct smi_ioc_fpt_partition_value *)
#define SMI_IOC_READ_EEPROM                                                    \
	_IOWR(SMI_IOC_MAGIC, 9, struct smi_ioc_eeprom_payload *)
#define SMI_IOC_WRITE_EEPROM                                                   \
	_IOW(SMI_IOC_MAGIC, 10, struct smi_ioc_eeprom_payload *)
#define SMI_IOC_APP_SETUP _IO(SMI_IOC_MAGIC, 11)
#define SMI_IOC_DEBUG_VERBOSITY _IO(SMI_IOC_MAGIC, 14)
#define SMI_IOC_SHELL_EXEC                                                     \
	_IOWR(SMI_IOC_MAGIC, 15, struct smi_ioc_shell_payload *)
#define SMI_IOC_LED _IOW(SMI_IOC_MAGIC, 16, struct smi_ioc_led_payload *)
#define SMI_IOC_MAX (22)

#endif
