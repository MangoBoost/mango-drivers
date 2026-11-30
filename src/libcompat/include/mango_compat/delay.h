/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_DELAY_H_
#define _MANGO_COMPAT_DELAY_H_

#include <linux/delay.h>
#include <linux/hrtimer.h>
#include <linux/sched.h>

static inline void mango_compat_usleep_range_idle(unsigned long min,
						  unsigned long max)
{
#ifdef MANGO_COMPAT_HAS_USLEEP_RANGE_STATE
	usleep_range_state(min, max, TASK_IDLE);
#else
	ktime_t exp = ktime_add_us(ktime_get(), min);
	u64 delta = (u64)(max - min) * NSEC_PER_USEC;

	do {
		__set_current_state(TASK_IDLE);
	} while (schedule_hrtimeout_range(&exp, delta, HRTIMER_MODE_ABS));
#endif
}

#endif
