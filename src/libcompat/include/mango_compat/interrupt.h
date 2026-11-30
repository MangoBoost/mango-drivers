/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_INTERRUPT_H_
#define _MANGO_COMPAT_INTERRUPT_H_

#include <linux/interrupt.h>

static inline int
mango_compat_irq_set_affinity_and_hint(unsigned int irq,
				       const struct cpumask *m)
{
#ifdef MANGO_COMPAT_HAS_IRQ_SET_AFFINITY_AND_HINT
	return irq_set_affinity_and_hint(irq, m);
#else
	return irq_set_affinity_hint(irq, m);
#endif
}

static inline int mango_compat_irq_update_affinity_hint(unsigned int irq,
							const struct cpumask *m)
{
#ifdef MANGO_COMPAT_HAS_IRQ_SET_AFFINITY_AND_HINT
	return irq_update_affinity_hint(irq, m);
#else
	return irq_set_affinity_hint(irq, m);
#endif
}

#endif
