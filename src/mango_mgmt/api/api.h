/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_API_LIFECYCLE_H_
#define _MANGO_MGMT_API_LIFECYCLE_H_

struct mango_mgmt_dev;

int mango_mgmt_api_module_init(void);

int mango_mgmt_api_init(struct mango_mgmt_dev *mgmt_dev);

void mango_mgmt_api_exit(struct mango_mgmt_dev *mgmt_dev);

void mango_mgmt_api_module_exit(void);

#endif
