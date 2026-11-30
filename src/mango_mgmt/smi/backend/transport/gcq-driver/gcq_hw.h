/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _GCQ_HW_H_
#define _GCQ_HW_H_

GCQ_ERRORS_TYPE xGCQHWInit(GCQ_MODE_TYPE xMode, uint64_t ullBaseAddr,
			   uint64_t ullRingAddr,
			   const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess);

GCQ_ERRORS_TYPE xGCQHWConfigureInterruptMode(
	GCQ_MODE_TYPE xMode, GCQ_INTERRUPT_MODE_TYPE xIntMode,
	uint64_t ullBaseAddr, const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess);

GCQ_ERRORS_TYPE xGCQHWTriggerInterrupt(GCQ_MODE_TYPE xMode,
				       uint64_t ullBaseAddr,
				       const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess);

GCQ_ERRORS_TYPE xGCQHWClearInterrupt(GCQ_MODE_TYPE xMode, uint64_t ullBaseAddr,
				     const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess);

#endif
