// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _SMI_LOG_H_
#define _SMI_LOG_H_

#include <linux/device.h>

#define SMI_DEV_ERR(dev, fmt, arg...) dev_err((dev), fmt "\n", ##arg)
#define SMI_DEV_ERR_ONCE(dev, fmt, arg...) dev_err_once((dev), fmt "\n", ##arg)
#define SMI_DEV_ERR_RATELIMITED(dev, fmt, arg...)                              \
	dev_err_ratelimited((dev), fmt "\n", ##arg)
#define SMI_DEV_INFO(dev, fmt, arg...) dev_info((dev), fmt "\n", ##arg)
#define SMI_DEV_WARN(dev, fmt, arg...) dev_warn((dev), fmt "\n", ##arg)
#define SMI_DEV_DBG(dev, fmt, arg...) dev_dbg((dev), fmt "\n", ##arg)
#define SMI_DEV_VDBG(dev, fmt, arg...) dev_vdbg((dev), fmt "\n", ##arg)

#endif
