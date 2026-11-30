/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_U64_STATS_H_
#define _MANGO_COMPAT_U64_STATS_H_

#include <linux/u64_stats_sync.h>

#ifdef MANGO_COMPAT_HAS_U64_STATS_FETCH_BEGIN_IRQ
#define mango_compat_u64_stats_fetch_begin(ptr) u64_stats_fetch_begin_irq(ptr)
#define mango_compat_u64_stats_fetch_retry(ptr, start)                         \
	u64_stats_fetch_retry_irq(ptr, start)
#else
#define mango_compat_u64_stats_fetch_begin(ptr) u64_stats_fetch_begin(ptr)
#define mango_compat_u64_stats_fetch_retry(ptr, start)                         \
	u64_stats_fetch_retry(ptr, start)
#endif

#endif
