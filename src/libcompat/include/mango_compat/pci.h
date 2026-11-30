/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_PCI_H_
#define _MANGO_COMPAT_PCI_H_

#include <linux/pci.h>
#include <linux/spinlock.h>

#ifdef MANGO_COMPAT_HAS_PCIE_CAP_LOCK
#define mango_compat_pcie_cap_lock(dev, flags)                                 \
	spin_lock_irqsave(&(dev)->pcie_cap_lock, flags)
#define mango_compat_pcie_cap_unlock(dev, flags)                               \
	spin_unlock_irqrestore(&(dev)->pcie_cap_lock, flags)
#else
#define mango_compat_pcie_cap_lock(dev, flags) ((void)(dev), (flags) = 0)
#define mango_compat_pcie_cap_unlock(dev, flags) ((void)(dev), (void)(flags))
#endif

#endif
