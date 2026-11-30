/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_API_META_H_
#define _MANGO_MGMT_API_META_H_

#include "../mango_mgmt_api.h"
#include "../mango_mgmt_rpc_macros.h"

enum mango_mgmt_meta_op {
	MANGO_MGMT_META_OP_INTROSPECT = 0,
	MANGO_MGMT_META_OP_MAX,
};

#define MANGO_MGMT_META_INTROSPECT_ARG(X)                                      \
	X(u32, target_prj_id)                                                  \
	X(u32, scope)                                                          \
	X(u32, target_port)

#define MANGO_MGMT_META_INTROSPECT_RES(X) X(u32, ready)

MANGO_MGMT_RPC_DECLARE_CALL(mango_mgmt_meta_introspect, MANGO_MGMT_PRJ_META,
			    MANGO_MGMT_META_OP_INTROSPECT,
			    MANGO_MGMT_META_INTROSPECT_ARG,
			    MANGO_MGMT_META_INTROSPECT_RES)

#endif
