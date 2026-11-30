// SPDX-License-Identifier: GPL-2.0
/*
 * This file is part of the Xilinx DMA IP Core driver for Linux
 *
 * Copyright (c) 2017-2022, Xilinx, Inc. All rights reserved.
 * Copyright (c) 2022, Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 *
 * This source code is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * The full GNU General Public License is included in this distribution in
 * the file called "COPYING".
 */

/**
 * @file
 * @brief This file is used to allow the driver to be compiled under multiple
 *	versions of Linux with as few obtrusive in-line ifdef's as possible.
 */

#ifndef __QDMA_COMPAT_H
#define __QDMA_COMPAT_H

#include <linux/wait.h>
#include <asm/barrier.h>

#include <mango_compat/timer.h>

#ifndef dma_rmb
#define dma_rmb rmb
#endif /* #ifndef dma_rmb */

#ifndef dma_wmb
#define dma_wmb wmb
#endif /* #ifndef dma_wmb */

#define qdma_wait_queue wait_queue_head_t
#define qdma_waitq_init init_waitqueue_head
#define qdma_waitq_wakeup wake_up_interruptible
#define qdma_waitq_wait_event wait_event_interruptible
#define qdma_waitq_wait_event_timeout wait_event_interruptible_timeout

/* timer */
#define qdma_timer_setup(timer, fp_handler, data)                              \
	timer_setup(timer, fp_handler, 0)

#define qdma_timer_start(timer, expires)                                       \
	mod_timer(timer, round_jiffies(jiffies + (expires)))

#define qdma_timer_container_of(var, timer, field)                             \
	mango_compat_timer_container_of(var, timer, field)

#endif /* #ifndef __QDMA_COMPAT_H */
