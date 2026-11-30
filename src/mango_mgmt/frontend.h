// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_FRONTEND_H_
#define _MANGO_MGMT_FRONTEND_H_

struct mango_mgmt_dev;

int mango_mgmt_frontend_init_device(struct mango_mgmt_dev *mgmt);
void mango_mgmt_frontend_cleanup_device(struct mango_mgmt_dev *mgmt);

void mango_mgmt_frontend_quiesce(struct mango_mgmt_dev *mgmt, bool failed);
int mango_mgmt_frontend_try_shut(struct mango_mgmt_dev *mgmt);
int mango_mgmt_frontend_resume(struct mango_mgmt_dev *mgmt);

#endif
