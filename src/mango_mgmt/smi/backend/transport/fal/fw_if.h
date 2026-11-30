/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _FW_IF_H_
#define _FW_IF_H_

#if defined __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#include "stdint.h"
#endif

#define FW_IF_TRUE (1)
#define FW_IF_FALSE (0)

#define FW_IF_TIMEOUT_NO_WAIT (0)
#define FW_IF_TIMEOUT_WAIT_FOREVER (-1)

typedef uint32_t(FW_IF_callback)(uint16_t usEventId, uint8_t *pucData,
				 uint32_t ulSize);

typedef uint32_t(FW_IF_open)(void *pvFwIf);

typedef uint32_t(FW_IF_close)(void *pvFwIf);

typedef uint32_t(FW_IF_write)(void *pvFwIf, uint64_t ullDstPort,
			      uint8_t *pucData, uint32_t ulSize,
			      uint32_t ulTimeoutMs);

typedef uint32_t(FW_IF_read)(void *pvFwIf, uint64_t ullSrcPort,
			     uint8_t *pucData, uint32_t *pulSize,
			     uint32_t ulTimeoutMs);

typedef uint32_t(FW_IF_ioctrl)(void *pvFwIf, uint32_t ulOption, void *pvValue);

typedef uint32_t(FW_IF_bindCallback)(void *pvFwIf, FW_IF_callback *pxNewFunc);

typedef enum _FW_IF_TYPE {
	FW_IF_TYPE_GCQ = 0,
	FW_IF_TYPE_RPMSG = 1,

	MAX_FW_IF_TYPE

} FW_IF_TYPE;

typedef enum _FW_IF_ERRORS {
	FW_IF_ERRORS_NONE = 0,
	FW_IF_ERRORS_PARAMS,
	FW_IF_ERRORS_INVALID_HANDLE,
	FW_IF_ERRORS_INVALID_CFG,
	FW_IF_ERRORS_UNRECOGNISED_OPTION,
	FW_IF_ERRORS_DRIVER_IN_USE,
	FW_IF_ERRORS_DRIVER_NOT_INITIALISED,
	FW_IF_ERRORS_DRIVER_RX_MODE,
	FW_IF_ERRORS_TIMEOUT,
	FW_IF_ERRORS_BINDING,
	FW_IF_ERRORS_OPEN,
	FW_IF_ERRORS_CLOSE,
	FW_IF_ERRORS_WRITE,
	FW_IF_ERRORS_READ,
	FW_IF_ERRORS_IOCTRL,
	FW_IF_ERRORS_NO_ROOM,

	MAX_FW_IF_ERROR,

} FW_IF_ERRORS;

typedef enum _FW_IF_COMMON_IOCTRL_OPTIONS {
	FW_IF_COMMON_IOCTRL_FLUSH_TX = 0,
	FW_IF_COMMON_IOCTRL_FLUSH_RX,
	FW_IF_COMMON_IOCTRL_GET_RX_MODE,
	FW_IF_COMMON_IOCTRL_ENABLE_DEBUG_PRINT,
	FW_IF_COMMON_IOCTRL_DISABLE_DEBUG_PRINT,

	MAX_FW_IF_COMMON_IOCTRL_OPTION

} FW_IF_COMMON_IOCTRL_OPTIONS;

typedef enum _FW_IF_COMMON_EVENTS {
	FW_IF_COMMON_EVENT_NEW_RX_DATA,
	FW_IF_COMMON_EVENT_NEW_TX_COMPLETE,
	FW_IF_COMMON_EVENT_WARNING,
	FW_IF_COMMON_EVENT_ERROR,

	MAX_FW_IF_COMMON_EVENT

} FW_IF_COMMON_EVENTS;

typedef enum _FW_IF_RX_MODE {
	FW_IF_RX_MODE_POLLING = 0x01,
	FW_IF_RX_MODE_EVENT = 0x02,

} FW_IF_DRIVER_RX_MODE;

typedef struct _FW_IF_CFG {
	uint32_t upperFirewall;

	FW_IF_open *open;
	FW_IF_close *close;
	FW_IF_write *write;
	FW_IF_read *read;
	FW_IF_ioctrl *ioctrl;
	FW_IF_bindCallback *bindCallback;

	FW_IF_callback *raiseEvent;

	void *cfg;

	uint32_t lowerFirewall;

} FW_IF_CFG;

#endif
