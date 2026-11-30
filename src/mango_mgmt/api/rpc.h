/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_RPC_H_
#define _MANGO_MGMT_RPC_H_

#include <linux/sunrpc/clnt.h>
#include <linux/sunrpc/svc.h>

#include "../mango_mgmt_api.h"

#define MANGO_MGMT_RPC_PROGRAM 0x20004D42u
#define MANGO_MGMT_RPC_VERSION 1

#define MANGO_MGMT_RPC_NULL 0
#define MANGO_MGMT_RPC_CALL 1
#define MANGO_MGMT_RPC_NPROC 2

#define MGMT_NULL_ARG_SZ 0
#define MGMT_NULL_RES_SZ 0

extern const struct rpc_procinfo mango_mgmt_fwd_procs[];

#endif
