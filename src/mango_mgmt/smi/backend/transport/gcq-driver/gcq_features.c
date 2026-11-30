/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#include "gcq_internal.h"

uint32_t
ulGCQFeaturesHandleDoubleRead32(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
				uint64_t ullAddr)
{
	gcq_assert(pxGCQIOAccess);
	{
		uint32_t ulValue[2] = { 0 };
		int i = 0;

		ulValue[1] = pxGCQIOAccess->xGCQReadMem32(ullAddr);
		ulValue[0] = (ulValue[1] - 1);
		while (ulValue[0] != ulValue[1]) {
			ulValue[i++ & 0x1] =
				pxGCQIOAccess->xGCQReadMem32(ullAddr);

			if (GCQ_FEATURES_DOUBLE_MEM_READ_RETRY_COUNT < i) {
				gcq_assert(0);
				break;
			}
		}

		return (ulValue[0]);
	}
}
