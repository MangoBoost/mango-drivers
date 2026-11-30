/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_PM_H_
#define _MANGO_COMPAT_PM_H_

#include <linux/pm.h>

#ifdef MANGO_COMPAT_HAS_DEFINE_SIMPLE_DEV_PM_OPS
#define MANGO_COMPAT_DEFINE_SIMPLE_DEV_PM_OPS(name, suspend_fn, resume_fn)     \
	DEFINE_SIMPLE_DEV_PM_OPS(name, suspend_fn, resume_fn)
#else
#define MANGO_COMPAT_DEFINE_SIMPLE_DEV_PM_OPS(name, suspend_fn, resume_fn)     \
	SIMPLE_DEV_PM_OPS(name, suspend_fn, resume_fn)
#endif

#ifdef MANGO_COMPAT_HAS_PM_SLEEP_PTR
#define mango_compat_pm_sleep_ptr(ptr) pm_sleep_ptr(ptr)
#else
#define mango_compat_pm_sleep_ptr(ptr)                                         \
	(IS_ENABLED(CONFIG_PM_SLEEP) ? (ptr) : NULL)
#endif

#endif
