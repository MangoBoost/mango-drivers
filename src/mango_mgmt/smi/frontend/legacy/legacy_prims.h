/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_LEGACY_PRIMS_H
#define SMI_LEGACY_PRIMS_H

#include <linux/types.h>

struct pf_dev_struct;

struct smi_legacy_prims {
	int (*log_level)(struct pf_dev_struct *pf_dev, uint8_t level);
	int (*led)(struct pf_dev_struct *pf_dev, uint8_t action, uint8_t id,
		   uint8_t color, uint32_t timeout_s);
};

extern const struct smi_legacy_prims smi_legacy_v2_prims;

const struct smi_legacy_prims *smi_legacy_prims(struct pf_dev_struct *pf_dev);

#endif
