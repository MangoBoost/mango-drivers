/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_FACTS_H
#define SMI_FACTS_H

#include <linux/types.h>

enum smi_smc_boot_devices {
	SMI_SMC_BOOT_DEVICE_PRIMARY = 0,
	SMI_SMC_BOOT_DEVICE_SECONDARY,

	SMI_SMC_BOOT_DEVICE_MAX
};

#define SMI_BUILD_TAG_BYTES (33)

struct smc_version {
	uint8_t ver_major;
	uint8_t ver_minor;
	uint8_t ver_patch;
	uint8_t ver_date[3];
};

#define SMI_FW_VERSION_FMT "%hhu.%hhu.%hhu-%02x%02x%02x"
#define SMI_FW_VERSION_ARGS(v)                                                 \
	(v)->ver_major, (v)->ver_minor, (v)->ver_patch, (v)->ver_date[0],      \
		(v)->ver_date[1], (v)->ver_date[2]

struct smi_smc_facts {
	struct smc_version version;
	char build_tag[SMI_BUILD_TAG_BYTES];
	uint16_t gens_bit;
	uint32_t eeprom_bytes;
	bool publishes;
	uint32_t boot_id;
	uint8_t boot_reason;
	bool ports_whole;
	bool locates;
	bool present;
};

#endif
