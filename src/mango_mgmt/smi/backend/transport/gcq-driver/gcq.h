/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _GCQ_H_
#define _GCQ_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/idr.h>
#else
#include <stdint.h>
#include <stdio.h>
#endif

#ifndef GCQ_MAX_INSTANCES
#define GCQ_MAX_INSTANCES (16)
#endif

#ifdef __KERNEL__
#define gcq_assert(x)                                                          \
	do {                                                                   \
		if (x)                                                         \
			break;                                                 \
		printk(KERN_EMERG                                              \
		       "### ASSERTION FAILED [GCQ Driver] %s: %s: %d: %s\n",   \
		       __FILE__, __func__, __LINE__, #x);                      \
		dump_stack();                                                  \
		BUG();                                                         \
	} while (0)

#else
#include <assert.h>
#define gcq_assert(x) assert(x)

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif

typedef uint32_t (*GCQ_READ_REG_32)(uint64_t ullRegAddr);

typedef void (*GCQ_WRITE_REG_32)(uint64_t ullRegAddr, uint32_t ulValue);

typedef uint32_t (*GCQ_READ_MEM_32)(uint64_t ullMemAddr);

typedef void (*GCQ_WRITE_MEM_32)(uint64_t ullMemAddr, uint32_t ulValue);

struct GCQ_INSTANCE_TYPE;

typedef struct GCQ_IO_ACCESS_TYPE {
	GCQ_READ_REG_32 xGCQReadReg32;
	GCQ_WRITE_REG_32 xGCQWriteReg32;
	GCQ_READ_MEM_32 xGCQReadMem32;
	GCQ_WRITE_MEM_32 xGCQWriteMem32;

} GCQ_IO_ACCESS_TYPE;

typedef struct GCQ_VERSION_TYPE {
	uint8_t ucVerMajor;
	uint8_t ucVerMinor;
	uint8_t ucVerPatch;
	uint8_t ucDevCommits;

} GCQ_VERSION_TYPE;

typedef enum GCQ_ERRORS_TYPE {
	GCQ_ERRORS_NONE = 0,
	GCQ_ERRORS_DRIVER_NOT_INITIALISED,
	GCQ_ERRORS_NO_FREE_INSTANCES,
	GCQ_ERRORS_INVALID_INSTANCE,
	GCQ_ERRORS_INVALID_ARG,
	GCQ_ERRORS_INVALID_SLOT_SIZE,
	GCQ_ERRORS_INVALID_VERSION,
	GCQ_ERRORS_INVALID_NUM_SLOTS,
	GCQ_ERRORS_CONSUMER_NOT_ATTACHED,
	GCQ_ERRORS_CONSUMER_NOT_AVAILABLE,
	GCQ_ERRORS_CONSUMER_NO_DATA_RECEIVED,
	GCQ_ERRORS_PRODUCER_NO_FREE_SLOTS,

	MAX_GCQ_ERRORS_TYPE

} GCQ_ERRORS_TYPE;

typedef enum GCQ_MODE_TYPE {
	GCQ_MODE_TYPE_CONSUMER_MODE = 0,
	GCQ_MODE_TYPE_PRODUCER_MODE,

	MAX_GCQ_MODE_TYPE

} GCQ_MODE_TYPE;

typedef enum GCQ_INTERRUPT_MODE_TYPE {
	GCQ_INTERRUPT_MODE_POLLING = 0,
	GCQ_INTERRUPT_MODE_TAIL_POINTER,
	GCQ_INTERRUPT_MODE_INTERRUPT_REG,

	MAX_GCQ_INTERRUPT_MODE

} GCQ_INTERRUPT_MODE_TYPE;

typedef enum GCQ_FLAGS_TYPE {
	GCQ_FLAGS_TYPE_DOUBLE_READ_ENABLE = (1 << 0),
	GCQ_FLAGS_TYPE_IN_MEM_PTR_ENABLE = (1 << 1),

	MAX_GCQ_FLAGS_TYPE

} GCQ_FLAGS_TYPE;

GCQ_ERRORS_TYPE xGCQInit(struct GCQ_INSTANCE_TYPE **ppxGCQInstance,
			 const GCQ_IO_ACCESS_TYPE *pxIOAccess,
			 GCQ_MODE_TYPE xMode, GCQ_INTERRUPT_MODE_TYPE xIntMode,
			 GCQ_FLAGS_TYPE xFlags, uint64_t ullBaseAddr,
			 uint64_t ullRingAddr, uint64_t ullRingLen,
			 uint32_t ulSQSlotSize, uint32_t ulCQSlotSize);

GCQ_ERRORS_TYPE xGCQDeinit(struct GCQ_INSTANCE_TYPE *pxGCQInstance);

GCQ_ERRORS_TYPE xGCQAttachConsumer(struct GCQ_INSTANCE_TYPE *pxGCQInstance);

GCQ_ERRORS_TYPE xGCQConsumeData(struct GCQ_INSTANCE_TYPE *pxGCQInstance,
				uint8_t *pucData, uint32_t ulDatalLen);

GCQ_ERRORS_TYPE xGCQProduceData(struct GCQ_INSTANCE_TYPE *pxGCQInstance,
				uint8_t *pucData, uint32_t ulDataLen);

int iGCQGetVersion(GCQ_VERSION_TYPE *pxVersion);

#endif
