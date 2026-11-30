/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_SYSFS_H_
#define _MANGO_COMPAT_SYSFS_H_

#include <linux/sysfs.h>

#ifdef MANGO_COMPAT_BIN_ATTR_READ_CONST
#define MANGO_COMPAT_BIN_ATTR_ARG const struct bin_attribute
#else
#define MANGO_COMPAT_BIN_ATTR_ARG struct bin_attribute
#endif

#ifdef MANGO_COMPAT_GROUP_BIN_ATTRS_CONST
#define MANGO_COMPAT_GROUP_BIN_ATTR const struct bin_attribute
#else
#define MANGO_COMPAT_GROUP_BIN_ATTR struct bin_attribute
#endif

#endif
