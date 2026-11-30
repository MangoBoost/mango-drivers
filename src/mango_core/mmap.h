// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_MMAP_H_
#define _MANGO_CORE_MMAP_H_

#include "mango.h"
#include "dev.h"

loff_t mango_core_lseek_handler(struct mango_core_dev *core, loff_t offset,
				int whence);
int mango_core_mmap_handler(struct mango_core_dev *core,
			    struct vm_area_struct *vma);

#endif
