// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_TRANSPORT_PCIE_H_
#define _MANGO_CORE_TRANSPORT_PCIE_H_

#include <pci_ids.h>

int mango_core_pcie_register(void);
void mango_core_pcie_unregister(void);

#endif
