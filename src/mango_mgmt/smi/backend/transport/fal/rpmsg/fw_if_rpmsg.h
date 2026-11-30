/*
 * Copyright (c) 2026 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _FW_IF_RPMSG_H_
#define _FW_IF_RPMSG_H_

#include "fw_if.h"

typedef struct _FW_IF_RPMSG_CFG {
	u32 epoch;
} FW_IF_RPMSG_CFG;

uint32_t ulFW_IF_RPMsg_Create(FW_IF_CFG *pxFwIf, FW_IF_RPMSG_CFG *pxRPMsgCfg);

void fw_if_rpmsg_rx_push(const uint8_t *data, uint32_t len);

#endif
