/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_DEVICE_CLASS_H_
#define _MANGO_COMPAT_DEVICE_CLASS_H_

#include <linux/device.h>
#include <linux/module.h>

#ifdef MANGO_COMPAT_CLASS_CREATE_NO_MODULE
#define mango_compat_class_create(name) class_create(name)
#else
#define mango_compat_class_create(name) class_create(THIS_MODULE, name)
#endif

#endif
