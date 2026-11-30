/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _GCQ_FEATURES_H_
#define _GCQ_FEATURES_H_

#define GCQ_FEATURES_IS_IN_MEM_PTR(flags)                                      \
	((flags & GCQ_FLAGS_TYPE_IN_MEM_PTR_ENABLE) != 0)
#define GCQ_FEATURES_NEED_DOUBLE_MEM_READ(flags)                               \
	((flags & GCQ_FLAGS_TYPE_DOUBLE_READ_ENABLE) != 0)
#define GCQ_FEATURES_DOUBLE_MEM_READ_RETRY_COUNT (1000)

uint32_t
ulGCQFeaturesHandleDoubleRead32(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
				uint64_t ullAddr);

#endif
