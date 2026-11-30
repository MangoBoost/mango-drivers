// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>

#include "core/smi_card_wire.h"

#include "legacy_prims.h"

static int v2_log_level(struct pf_dev_struct *pf_dev, uint8_t level)
{
	return -EOPNOTSUPP;
}

static int v2_led(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		  uint8_t color, uint32_t timeout_s)
{
	return smi_card_v2_led(pf_dev, action, id, color, (uint16_t)timeout_s);
}

const struct smi_legacy_prims smi_legacy_v2_prims = {
	.log_level = v2_log_level,
	.led = v2_led,
};
