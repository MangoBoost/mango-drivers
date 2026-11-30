/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_RESOURCE_H
#define SMI_RESOURCE_H

#include <linux/types.h>

struct smi_cmd_resource_view {
	void __iomem *queue_base;
	size_t queue_size;
	void __iomem *payload_base;
	size_t payload_size;
	const bool *stop;
};

#endif
