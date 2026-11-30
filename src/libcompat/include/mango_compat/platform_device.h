/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_PLATFORM_DEVICE_H_
#define _MANGO_COMPAT_PLATFORM_DEVICE_H_

#include <linux/platform_device.h>

#ifdef MANGO_COMPAT_PLATFORM_REMOVE_RETURNS_VOID
#define MANGO_COMPAT_PLATFORM_REMOVE_RET void
#define MANGO_COMPAT_PLATFORM_REMOVE_OK
#else
#define MANGO_COMPAT_PLATFORM_REMOVE_RET int
#define MANGO_COMPAT_PLATFORM_REMOVE_OK 0
#endif

#endif
