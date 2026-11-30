/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DEVLINK_H_
#define _MANGO_CORE_DEVLINK_H_

#include "export.h"

struct devlink *mango_core_devlink_create(struct mango_core_dev *core);

void mango_core_devlink_destroy(struct devlink *devlink);

#endif
