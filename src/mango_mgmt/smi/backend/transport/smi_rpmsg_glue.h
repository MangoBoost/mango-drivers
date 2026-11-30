/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_RPMSG_GLUE_H
#define SMI_RPMSG_GLUE_H

#include "smi_rpmsg_chan.h"

int smi_rpmsg_driver_init(void);
void smi_rpmsg_driver_exit(void);

struct smi_rpmsg_chan *smi_rpmsg_channel(void);

void fw_if_rpmsg_rx_push(const uint8_t *data, uint32_t len);

#endif
