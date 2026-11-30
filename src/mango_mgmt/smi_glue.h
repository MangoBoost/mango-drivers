// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_SMI_GLUE_H_
#define _MANGO_MGMT_SMI_GLUE_H_

#include <linux/types.h>

#include "smi/smi_api.h"

struct mango_dev_card_ops;
struct mango_mgmt_dev;
struct pf_dev_struct;

extern const struct mango_dev_card_ops mango_mgmt_smi_card_ops;

void mango_mgmt_smi_setup(struct mango_mgmt_dev *mgmt);

int mango_mgmt_smi_attach(struct mango_mgmt_dev *mgmt);
void mango_mgmt_smi_detach(struct mango_mgmt_dev *mgmt);

void mango_mgmt_smi_quiesce(struct mango_mgmt_dev *mgmt, bool failed);
int mango_mgmt_smi_try_shut(struct mango_mgmt_dev *mgmt);
void mango_mgmt_smi_resume(struct mango_mgmt_dev *mgmt);

int mango_mgmt_smi_dev_board_info(struct mango_mgmt_dev *mgmt,
				  enum smi_board_info type, u8 *buf,
				  size_t len);
struct smi_host_ops;
extern const struct smi_host_ops mango_mgmt_smi_host_ops;

int mango_mgmt_smi_dev_sensor(struct mango_mgmt_dev *mgmt,
			      enum smi_sensor_type type,
			      struct smi_sensor_report *out);
int mango_mgmt_smi_dev_eeprom_read(struct mango_mgmt_dev *mgmt, u8 *buf,
				   u16 len, u8 offset);
int mango_mgmt_smi_dev_eeprom_write(struct mango_mgmt_dev *mgmt, u8 *buf,
				    u16 len, u8 offset);
int mango_mgmt_smi_dev_eeprom_update(struct mango_mgmt_dev *mgmt, u8 offset,
				     u8 mask, u8 bits);

#endif
