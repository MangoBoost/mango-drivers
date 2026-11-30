/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_EVENTFD_H_
#define _MANGO_COMPAT_EVENTFD_H_

#include <linux/eventfd.h>

static inline void mango_compat_eventfd_signal(struct eventfd_ctx *ctx)
{
#ifdef MANGO_COMPAT_EVENTFD_SIGNAL_NO_COUNTER
	eventfd_signal(ctx);
#else
	eventfd_signal(ctx, 1);
#endif
}

#endif
