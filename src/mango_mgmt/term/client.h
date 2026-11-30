// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#ifndef _MANGO_MGMT_TERM_CLIENT_H_
#define _MANGO_MGMT_TERM_CLIENT_H_

#include <linux/types.h>

struct mango_mgmt_dev;

int mango_mgmt_term_client_init(struct mango_mgmt_dev *mgmt_dev);

void mango_mgmt_term_client_exit(struct mango_mgmt_dev *mgmt_dev);

#endif
