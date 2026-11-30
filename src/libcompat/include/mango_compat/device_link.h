/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_DEVICE_LINK_H_
#define _MANGO_COMPAT_DEVICE_LINK_H_

#include <linux/device.h>
#include <linux/workqueue.h>

static inline void mango_compat_device_link_wait_removal(void)
{
#if defined(MANGO_COMPAT_HAS_DEVICE_LINK_WAIT_REMOVAL)
	device_link_wait_removal();
#elif defined(MANGO_COMPAT_HAS___FLUSH_WORKQUEUE)
	__flush_workqueue(system_long_wq);
#else
	flush_workqueue(system_long_wq);
#endif
}

#endif
