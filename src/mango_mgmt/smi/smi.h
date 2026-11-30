// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_DRIVER_H
#define SMI_DRIVER_H

#include <linux/printk.h>

#define MDL_VERSION "1.0.0"
#define MDL_DESCRIPTION "MangoBoost SMI driver for management and monitoring"
#define MDL_AUTHOR "MangoBoost, Inc."
#define MDL_RELDATE "2025-06-01"
#define MDL_LICENSE "GPL"

#include "smi_name.h"

extern bool smi_debug_enabled;

#undef pr_fmt
#define pr_fmt(fmt) SMI_NAME ": " fmt

#define PR_ERR(fmt, arg...) pr_err(fmt "\n", ##arg)
#define PR_INFO(fmt, arg...) pr_info(fmt "\n", ##arg)
#define PR_WARN(fmt, arg...) pr_warn(fmt "\n", ##arg)
#define PR_DBG(fmt, arg...)                                                    \
	do {                                                                   \
		if (smi_debug_enabled)                                         \
			pr_debug(fmt "\n", ##arg);                             \
	} while (0)

#define SUCCESS 0
#define FAILURE -1

#define BDF_STR_LEN 16

#endif
