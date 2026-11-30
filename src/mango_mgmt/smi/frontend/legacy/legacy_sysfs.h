// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-present Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_SYSFS_H
#define SMI_LEGACY_SYSFS_H

#include <linux/sysfs.h>
#include <linux/device.h>

#include "contract/smi/smi_abi.h"
#include "smi_sensor_model.h"
#include "smi_top.h"

struct pf_dev_struct;

const char *smi_board_word(enum smi_board_field_id field, u8 code);

const char *smi_repo_state_word(enum smi_repo_state state);

const char *smi_dev_state_word(enum pf_dev_state state);

const char *smi_card_word(enum smi_card_item item, s64 value);

int register_sysfs(struct pf_dev_struct *pf_dev);

void remove_sysfs(struct pf_dev_struct *pf_dev);

#endif
