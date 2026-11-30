// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_PA_KIOV_H_
#define _MANGO_PA_KIOV_H_

#include <linux/types.h>

#include "vring_host.h"

size_t mango_mgmt_kiov_total_len(const struct mango_mgmt_kiov *kiov);

ssize_t mango_mgmt_pa_kiov_to_buf(void *buf, struct mango_mgmt_kiov *kiov,
				  size_t len);

ssize_t mango_mgmt_pa_kiov_from_buf(struct mango_mgmt_kiov *kiov,
				    const void *buf, size_t len);

#endif
