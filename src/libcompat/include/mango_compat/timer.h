/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_TIMER_H_
#define _MANGO_COMPAT_TIMER_H_

#include <linux/timer.h>

#ifdef MANGO_COMPAT_HAS_TIMER_CONTAINER_OF
#define mango_compat_timer_container_of(var, timer, field)                     \
	timer_container_of(var, timer, field)
#else
#define mango_compat_timer_container_of(var, timer, field)                     \
	from_timer(var, timer, field)
#endif

static inline int mango_compat_timer_delete(struct timer_list *timer)
{
#ifdef MANGO_COMPAT_HAS_TIMER_DELETE
	return timer_delete(timer);
#else
	return del_timer(timer);
#endif
}

#endif
