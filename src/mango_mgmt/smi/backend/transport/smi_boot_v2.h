/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_BOOT_V2_H
#define SMI_BOOT_V2_H

#include "smi_boot.h"

struct device;

extern const struct smi_boot_dialect smi_boot_dialect_v2;

int smi_boot_v2_index(struct device *dev, const uint8_t *recs, int len,
		      struct smi_desc_chain *out);

int smi_boot_v2_verbs(struct device *dev, const struct smi_desc_chain *chain,
		      struct smi_layout *out);

int smi_boot_v2_ports(struct device *dev, const struct smi_desc_chain *c,
		      struct smi_layout *out);

int smi_boot_v2_pub(struct device *dev, const struct smi_desc_chain *c,
		    struct smi_pub_layout *out);

#endif
