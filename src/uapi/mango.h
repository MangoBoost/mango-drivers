// SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note
/*
 * Copyright (c) 2022, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_UAPI_H_
#define _MANGO_UAPI_H_

#include <linux/types.h>

struct mango_ioctl_common_irq {
	__s32 efd;
	__u32 vec;
};

#define MANGO_MMAP_TYPE_OFFSET (32)
#define MANGO_MMAP_TYPE_MASK (0xFFFF)

typedef enum _mango_mmap_type {
	MANGO_MMAP_DEFAULT = 0,
	MANGO_MMAP_NET_MAE_SHADOW = 4,
	MANGO_MMAP_NET_MAE_ERROR = 5,
	MANGO_MMAP_NET_MAE_H2C = 6,
	MANGO_MMAP_NET_MAE_C2H = 7,
	MANGO_MMAP_REGMAP_0 = 8,
	MANGO_MMAP_REGMAP_1 = 9,
} mango_mmap_type;

struct mango_ioctl_hugetlb {
	void __user *data;
	__u64 size;
	__u64 addr;
};

#define MANGO_DRIVER_MAGIC (0x88)

#define MANGO_IO(no) _IO(MANGO_DRIVER_MAGIC, no)
#define MANGO_IOR(no, type) _IOR(MANGO_DRIVER_MAGIC, no, type)
#define MANGO_IOW(no, type) _IOW(MANGO_DRIVER_MAGIC, no, type)
#define MANGO_IOWR(no, type) _IOWR(MANGO_DRIVER_MAGIC, no, type)

#define MANGO_IOCTL_COMMON_RESET MANGO_IO(1)
#define MANGO_IOCTL_COMMON_IRQ_MAP MANGO_IOW(2, struct mango_ioctl_common_irq)
#define MANGO_IOCTL_COMMON_IRQ_UNMAP MANGO_IOW(3, struct mango_ioctl_common_irq)
#define MANGO_IOCTL_COMMON_END 10

#define MANGO_IOCTL_HUGETLB_MAP MANGO_IOWR(21, struct mango_ioctl_hugetlb)
#define MANGO_IOCTL_HUGETLB_UNMAP MANGO_IOW(22, struct mango_ioctl_hugetlb)
#define MANGO_IOCTL_HUGETLB_END 30

#endif
