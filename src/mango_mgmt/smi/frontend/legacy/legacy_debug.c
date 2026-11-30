// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>

#include "legacy_debug.h"
#include "legacy_prims.h"
#include "smi_top.h"

int smi_debug_set_verbosity(struct pf_dev_struct *pf_dev, uint8_t level)
{
	if (!pf_dev)
		return -EINVAL;

	return smi_legacy_prims(pf_dev)->log_level(pf_dev, level);
}

int smi_debug_led(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		  uint8_t color, uint32_t timeout_s)
{
	if (!pf_dev)
		return -EINVAL;
	if (!pf_dev->facts.present)
		return -ENODEV;

	return smi_legacy_prims(pf_dev)->led(pf_dev, action, id, color,
					     timeout_s);
}
