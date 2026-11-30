// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-present Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_EEPROM_H
#define SMI_EEPROM_H

#include <linux/types.h>

struct pf_dev_struct;

int smi_pf_dev_eeprom_read(struct pf_dev_struct *pf_dev, uint8_t *buf,
			   uint16_t buf_len, uint8_t offset);
int smi_pf_dev_eeprom_write(struct pf_dev_struct *pf_dev, uint8_t *buf,
			    uint16_t buf_len, uint8_t offset);

int smi_pf_dev_eeprom_update(struct pf_dev_struct *pf_dev, uint8_t offset,
			     uint8_t mask, uint8_t bits);

#endif
