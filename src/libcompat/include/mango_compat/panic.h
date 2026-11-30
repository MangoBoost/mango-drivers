/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_PANIC_H_
#define _MANGO_COMPAT_PANIC_H_

#include <linux/panic.h>

#ifdef TAINT_FWCTL
#define MANGO_TAINT_FWCTL TAINT_FWCTL
#else
#define MANGO_TAINT_FWCTL TAINT_USER
#endif

#endif
