/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_CARD_WIRE_H
#define SMI_CARD_WIRE_H

#include <linux/types.h>

struct pf_dev_struct;

struct smi_chunk_arg {
	uint32_t off;
	uint8_t boot;
	uint8_t part;
	bool fpt;
	bool last;
};

struct smi_card_wire {
	uint32_t (*chunk_bytes)(struct pf_dev_struct *pf_dev);
	int (*chunk_write)(struct pf_dev_struct *pf_dev,
			   const struct smi_chunk_arg *arg, const uint8_t *buf,
			   uint32_t len);
	int (*copy_start)(struct pf_dev_struct *pf_dev, uint8_t src_device,
			  uint8_t src_part, uint8_t dest_device,
			  uint8_t dest_part, uint32_t *job_id);
	int (*boot_select)(struct pf_dev_struct *pf_dev, uint32_t partition);
	int (*eeprom_read)(struct pf_dev_struct *pf_dev, uint32_t offset,
			   uint8_t *buf, uint16_t len);
	int (*eeprom_write)(struct pf_dev_struct *pf_dev, uint32_t offset,
			    const uint8_t *buf, uint16_t len);
	int (*locate)(struct pf_dev_struct *pf_dev, uint16_t seconds);
	uint8_t part_max;
};

extern const struct smi_card_wire smi_card_wire_v2;

const struct smi_card_wire *smi_card_wire(struct pf_dev_struct *pf_dev);

int smi_card_v2_led(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		    uint8_t color, uint16_t timeout_s);

#endif
