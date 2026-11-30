// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2022-2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_HUGETLB_H_
#define _MANGO_CORE_HUGETLB_H_

#include "export.h"
#include "mango.h"

#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/huge_mm.h>
#include <linux/hugetlb.h>
#include <linux/hugetlb_inline.h>

#ifndef __aarch64__
long mango_hugetlb_ioctl(struct mango_core_dev *, unsigned int, unsigned long);
#else
static inline long mango_hugetlb_ioctl(struct mango_core_dev *core,
				       unsigned int cmd, unsigned long arg)
{
	return -ENOTSUPP;
}
#endif

#endif
