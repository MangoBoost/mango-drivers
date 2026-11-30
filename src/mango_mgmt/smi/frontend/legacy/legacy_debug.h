/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_DEBUG_H
#define SMI_LEGACY_DEBUG_H

#include <linux/types.h>

struct pf_dev_struct;

int smi_debug_set_verbosity(struct pf_dev_struct *pf_dev, uint8_t level);

int smi_debug_led(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		  uint8_t color, uint32_t timeout_s);

#endif
