/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifdef __KERNEL__
#include <asm/io.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#else
#include <unistd.h>
#include <string.h>
#include <assert.h>
#endif

#include "fw_if_gcq.h"
#include "gcq.h"
#include "profile_fal.h"

#define FW_IF_GCQ_NAME "FW_IF_GCQ"

#define GCQ_UPPER_FIREWALL (0xBEEFCAFE)
#define GCQ_LOWER_FIREWALL (0xDEADFACE)

#define CHECK_DRIVER (FW_IF_FALSE == iInitialised)
#define CHECK_FIREWALLS(f)                                                     \
	((f->upperFirewall != GCQ_UPPER_FIREWALL) &&                           \
	 (f->lowerFirewall != GCQ_LOWER_FIREWALL))
#define CHECK_NULL(f) (NULL == f)
#define CHECK_NOT_NULL(f) (NULL != f)
#define CHECK_CFG(f) (NULL == (f)->cfg)

#define CHECK_PROFILE(f) (NULL == (f)->pvProfile)

#define CHECK_INVALID_STATE(f)                                                 \
	((FW_IF_GCQ_STATE_OPENED != (f)->xState) &&                            \
	 (FW_IF_GCQ_STATE_ATTACHED != (f)->xState))

#define GCQ_ATTACH_MAX_ATTEMPTS (30)
#define GCQ_ATTACH_RETRY_TIMEOUT_MS (1000)

#ifdef __KERNEL__
#define iOSAL_Task_SleepMs(c) msleep(c)
static DEFINE_MUTEX(xGCQTableLock);
#define vOSAL_TableLock() mutex_lock(&xGCQTableLock)
#define vOSAL_TableUnlock() mutex_unlock(&xGCQTableLock)
#define iOSAL_Stopped(p) ((p) && READ_ONCE(*(p)))
#else
#define iOSAL_Task_SleepMs(c)                                                  \
	do {                                                                   \
	} while (0)
#define vOSAL_TableLock()                                                      \
	do {                                                                   \
	} while (0)
#define vOSAL_TableUnlock()                                                    \
	do {                                                                   \
	} while (0)
#define iOSAL_Stopped(p) ((p) && *(p))
#endif

typedef enum FW_IF_GCQ_STATE {
	FW_IF_GCQ_STATE_CLOSED = 0,
	FW_IF_GCQ_STATE_INIT,
	FW_IF_GCQ_STATE_OPENED,
	FW_IF_GCQ_STATE_ATTACHED,

	FW_IF_GCQ_STATE_MAX

} FW_IF_GCQ_STATE;

typedef struct FW_IF_GCQ_PROFILE_TYPE {
	uint32_t ulIOHandle;
	FW_IF_GCQ_STATE xState;
	struct GCQ_INSTANCE_TYPE *pxGCQInstance;

} FW_IF_GCQ_PROFILE_TYPE;

static FW_IF_GCQ_INIT_CFG xLocalCfg = { 0 };

static GCQ_IO_ACCESS_TYPE xGCQIOAccess = { 0 };

static int iInitialised = FW_IF_FALSE;

static FW_IF_GCQ_PROFILE_TYPE xGCQProfile[GCQ_MAX_INSTANCES] = { { 0 } };

static uint32_t ulProfilesAllocated = 0;

static inline void prvvWriteMemReg32(uint64_t ullDestAddr, uint32_t ulValue)
{
#ifdef __KERNEL__
	iowrite32(ulValue, (void __iomem *)ullDestAddr);
#else
	*((volatile uint32_t *)ullDestAddr) = ulValue;
#endif
}

static inline uint32_t prvulReadMemReg32(uint64_t ullSrcAddr)
{
#ifdef __KERNEL__
	return (ioread32((void __iomem *)ullSrcAddr));
#else
	uint32_t ulValue = *((volatile uint64_t *)ullSrcAddr);
	return (ulValue);
#endif
}

static FW_IF_GCQ_ERRORS_TYPE prvxMapIFDriverReturnCode(GCQ_ERRORS_TYPE xError)
{
	FW_IF_GCQ_ERRORS_TYPE xMappedErr = MAX_FW_IF_GCQ_ERROR;

	switch (xError) {
	case GCQ_ERRORS_NONE:
		xMappedErr = FW_IF_GCQ_ERRORS_NONE;
		break;
	case GCQ_ERRORS_DRIVER_NOT_INITIALISED:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_NOT_INITIALISED;
		break;
	case GCQ_ERRORS_NO_FREE_INSTANCES:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_NO_FREE_INSTANCES;
		break;
	case GCQ_ERRORS_INVALID_INSTANCE:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_INVALID_INSTANCE;
		break;
	case GCQ_ERRORS_INVALID_ARG:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_INVALID_ARG;
		break;
	case GCQ_ERRORS_INVALID_SLOT_SIZE:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_INVALID_SLOT_SIZE;
		break;
	case GCQ_ERRORS_INVALID_VERSION:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_INVALID_VERSION;
		break;
	case GCQ_ERRORS_INVALID_NUM_SLOTS:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_INVALID_NUM_SLOTS;
		break;
	case GCQ_ERRORS_CONSUMER_NOT_ATTACHED:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_CONSUMER_NOT_ATTACHED;
		break;
	case GCQ_ERRORS_CONSUMER_NOT_AVAILABLE:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_CONSUMER_NOT_AVAILABLE;
		break;
	case GCQ_ERRORS_CONSUMER_NO_DATA_RECEIVED:
		xMappedErr = FW_IF_GCQ_ERRORS_DRIVER_CONSUMER_NO_DATA_RECEIVED;
		break;
	case GCQ_ERRORS_PRODUCER_NO_FREE_SLOTS:
		xMappedErr = FW_IF_GCQ_ERRORS_NO_ROOM;
		break;
	case MAX_GCQ_ERRORS_TYPE:
	default:
		gcq_assert(0);
		break;
	}

	return (xMappedErr);
}

static GCQ_INTERRUPT_MODE_TYPE
prvxMapInterruptMode(FW_IF_GCQ_INTERRUPT_MODE_TYPE xInterruptMode)
{
	GCQ_INTERRUPT_MODE_TYPE xMappedMode = MAX_GCQ_INTERRUPT_MODE;

	switch (xInterruptMode) {
	case FW_IF_GCQ_INTERRUPT_MODE_NONE:
		xMappedMode = GCQ_INTERRUPT_MODE_POLLING;
		break;
	case FW_IF_GCQ_INTERRUPT_MODE_TAIL_POINTER_TRIGGER:
		xMappedMode = GCQ_INTERRUPT_MODE_TAIL_POINTER;
		break;
	case FW_IF_GCQ_INTERRUPT_MODE_MANUAL_TRIGGER:
		xMappedMode = GCQ_INTERRUPT_MODE_INTERRUPT_REG;
		break;
	case MAX_FW_IF_GCQ_INTERRUPT_MODE:
	default:
		gcq_assert(0);
		break;
	}

	return (xMappedMode);
}

static GCQ_MODE_TYPE prvxMapMode(FW_IF_GCQ_MODE_TYPE xMode)
{
	GCQ_MODE_TYPE xMappedMode = MAX_GCQ_MODE_TYPE;

	switch (xMode) {
	case FW_IF_GCQ_MODE_PRODUCER:
		xMappedMode = GCQ_MODE_TYPE_PRODUCER_MODE;
		break;
	case FW_IF_GCQ_MODE_CONSUMER:
		xMappedMode = GCQ_MODE_TYPE_CONSUMER_MODE;
		break;
	case MAX_FW_IF_GCQ_MODE:
	default:
		gcq_assert(0);
		break;
	}

	return (xMappedMode);
}

static uint32_t prvFindNextFreeProfile(FW_IF_GCQ_PROFILE_TYPE **ppxGCQProfile)
{
	FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NO_FREE_PROFILES;

	if (CHECK_NULL(ppxGCQProfile)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_NOT_NULL(*ppxGCQProfile)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (ulProfilesAllocated > (GCQ_MAX_INSTANCES - 1)) {
		return FW_IF_GCQ_ERRORS_NO_FREE_PROFILES;
	}

	{
		int iIndex = 0;
		for (iIndex = 0; iIndex < GCQ_MAX_INSTANCES; iIndex++) {
			if (FW_IF_GCQ_STATE_CLOSED ==
			    xGCQProfile[iIndex].xState) {
				*ppxGCQProfile = &xGCQProfile[iIndex];
				xRet = FW_IF_GCQ_ERRORS_NONE;
				break;
			}
		}
	}

	return xRet;
}

static uint32_t prvGCQOpen(void *pvFWIf)
{
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}

	{
		GCQ_INTERRUPT_MODE_TYPE xIntMode = MAX_GCQ_INTERRUPT_MODE;
		GCQ_MODE_TYPE xMode = MAX_GCQ_MODE_TYPE;
		GCQ_FLAGS_TYPE xFlags = 0;
		FW_IF_GCQ_CFG *pxCfg = (FW_IF_GCQ_CFG *)pxThisIf->cfg;
		FW_IF_GCQ_PROFILE_TYPE *pxProfile = NULL;
		GCQ_ERRORS_TYPE xStatus = MAX_GCQ_ERRORS_TYPE;
		int iStopped = 0;

#ifndef __KERNEL__
		xFlags = GCQ_FLAGS_TYPE_IN_MEM_PTR_ENABLE;
#endif
		xIntMode = prvxMapInterruptMode(pxCfg->xInterruptMode);
		xMode = prvxMapMode(pxCfg->xMode);

		if (xIntMode != GCQ_INTERRUPT_MODE_POLLING) {
			return FW_IF_GCQ_ERRORS_NOT_SUPPORTED;
		}

		vOSAL_TableLock();
		if ((FW_IF_GCQ_ERRORS_NONE !=
		     prvFindNextFreeProfile(&pxProfile)) ||
		    CHECK_NULL(pxProfile)) {
			vOSAL_TableUnlock();
			return FW_IF_GCQ_ERRORS_NO_FREE_PROFILES;
		}
		pxProfile->ulIOHandle = 0;
		pxProfile->xState = FW_IF_GCQ_STATE_INIT;
		pxProfile->pxGCQInstance = NULL;
		pxCfg->pvProfile = pxProfile;
		ulProfilesAllocated++;

		xStatus = xGCQInit(&pxProfile->pxGCQInstance,
				   xLocalCfg.pvIOAccess, xMode, xIntMode,
				   xFlags, pxCfg->ullBaseAddress,
				   pxCfg->ullRingAddress, pxCfg->ulRingLength,
				   pxCfg->ulSubmissionQueueSlotSize,
				   pxCfg->ulCompletionQueueSlotSize);
		if (GCQ_ERRORS_NONE == xStatus) {
			pxProfile->xState = FW_IF_GCQ_STATE_OPENED;
		}
		vOSAL_TableUnlock();

		if (GCQ_ERRORS_NONE == xStatus) {
			PLL_DBG(FW_IF_GCQ_NAME, "FW_IF_GCQ_open (%s)\r\n",
				(FW_IF_GCQ_MODE_PRODUCER == pxCfg->xMode)
					? ("Producer")
					: ("Consumer"));
		}
		if ((GCQ_ERRORS_NONE == xStatus) &&
		    (FW_IF_GCQ_MODE_CONSUMER == pxCfg->xMode)) {
			int iAttempts = 0;

			while (1) {
				xStatus = xGCQAttachConsumer(
					pxProfile->pxGCQInstance);
				iAttempts++;

				if ((GCQ_ATTACH_MAX_ATTEMPTS <= iAttempts) ||
				    (GCQ_ERRORS_NONE == xStatus) ||
				    iOSAL_Stopped(pxCfg->pbStop)) {
					break;
				}

				iOSAL_Task_SleepMs(GCQ_ATTACH_RETRY_TIMEOUT_MS);
			}

			if (GCQ_ERRORS_NONE == xStatus) {
				pxProfile->xState = FW_IF_GCQ_STATE_ATTACHED;
				PLL_DBG(FW_IF_GCQ_NAME, "Attached ok!\r\n");
			} else {
				iStopped = iOSAL_Stopped(pxCfg->pbStop);
			}
		}

		if (GCQ_ERRORS_NONE != xStatus) {
			vOSAL_TableLock();
			if (FW_IF_GCQ_STATE_INIT != pxProfile->xState) {
				(void)xGCQDeinit(pxProfile->pxGCQInstance);
			}
			pxProfile->pxGCQInstance = NULL;
			pxProfile->xState = FW_IF_GCQ_STATE_CLOSED;
			pxCfg->pvProfile = NULL;
			ulProfilesAllocated--;
			vOSAL_TableUnlock();
		}

		return iStopped ? FW_IF_GCQ_ERRORS_STOPPED
				: prvxMapIFDriverReturnCode(xStatus);
	}
}

static uint32_t prvGCQClose(void *pvFWIf)
{
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}

	{
		FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
		FW_IF_GCQ_PROFILE_TYPE *pxProfile = NULL;
		FW_IF_GCQ_CFG *pxCfg = NULL;
		GCQ_ERRORS_TYPE xStatus = GCQ_ERRORS_NONE;

		pxCfg = (FW_IF_GCQ_CFG *)pxThisIf->cfg;
		if (CHECK_PROFILE(pxCfg)) {
			return FW_IF_GCQ_ERRORS_INVALID_PROFILE;
		}

		pxProfile = (FW_IF_GCQ_PROFILE_TYPE *)pxCfg->pvProfile;
		if (CHECK_INVALID_STATE(pxProfile)) {
			return FW_IF_GCQ_ERRORS_NOT_SUPPORTED;
		}

		vOSAL_TableLock();
		xStatus = xGCQDeinit(pxProfile->pxGCQInstance);
		if (GCQ_ERRORS_NONE == xStatus) {
			pxProfile->xState = FW_IF_GCQ_STATE_CLOSED;
			ulProfilesAllocated--;
		} else {
			xRet = prvxMapIFDriverReturnCode(xStatus);
		}
		vOSAL_TableUnlock();

		return xRet;
	}
}

static uint32_t prvGCQWrite(void *pvFWIf, uint64_t ullDstPort, uint8_t *pucData,
			    uint32_t ulSize, uint32_t ulTimeoutMs)
{
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}
	if (CHECK_NULL(pucData)) {
		return FW_IF_ERRORS_PARAMS;
	};

	{
		FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
		FW_IF_GCQ_PROFILE_TYPE *pxProfile = NULL;
		FW_IF_GCQ_CFG *pxCfg = NULL;
		GCQ_ERRORS_TYPE xStatus = GCQ_ERRORS_NONE;

		pxCfg = (FW_IF_GCQ_CFG *)pxThisIf->cfg;
		if (CHECK_PROFILE(pxCfg)) {
			return FW_IF_GCQ_ERRORS_INVALID_PROFILE;
		}

		pxProfile = (FW_IF_GCQ_PROFILE_TYPE *)pxCfg->pvProfile;
		if (CHECK_INVALID_STATE(pxProfile)) {
			return FW_IF_GCQ_ERRORS_NOT_SUPPORTED;
		}

		xStatus = xGCQProduceData(pxProfile->pxGCQInstance, pucData,
					  ulSize);

		xRet = prvxMapIFDriverReturnCode(xStatus);

		return xRet;
	}
}

static uint32_t prvGCQRead(void *pvFWIf, uint64_t ullSrcPort, uint8_t *pucData,
			   uint32_t *pulSize, uint32_t ulTimeoutMs)
{
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}
	if (CHECK_NULL(pulSize)) {
		return FW_IF_ERRORS_PARAMS;
	};
	if (CHECK_NULL(pucData)) {
		return FW_IF_ERRORS_PARAMS;
	};

	{
		FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
		FW_IF_GCQ_CFG *pxCfg = NULL;
		FW_IF_GCQ_PROFILE_TYPE *pxProfile = NULL;
		GCQ_ERRORS_TYPE xStatus = GCQ_ERRORS_NONE;

		pxCfg = (FW_IF_GCQ_CFG *)pxThisIf->cfg;
		if (CHECK_PROFILE(pxCfg)) {
			return FW_IF_GCQ_ERRORS_INVALID_PROFILE;
		}

		pxProfile = (FW_IF_GCQ_PROFILE_TYPE *)pxCfg->pvProfile;
		if (CHECK_INVALID_STATE(pxProfile)) {
			return FW_IF_GCQ_ERRORS_NOT_SUPPORTED;
		}

		xStatus = xGCQConsumeData(pxProfile->pxGCQInstance, pucData,
					  *pulSize);

		xRet = prvxMapIFDriverReturnCode(xStatus);

		return xRet;
	}
}

static uint32_t prvGCQIOCtrl(void *pvFWIf, uint32_t ulOption, void *pvValue)
{
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}

	{
		FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
		FW_IF_GCQ_CFG *pxCfg = NULL;
		FW_IF_GCQ_PROFILE_TYPE *pxProfile = NULL;

		pxCfg = (FW_IF_GCQ_CFG *)pxThisIf->cfg;
		if (CHECK_PROFILE(pxCfg)) {
			return FW_IF_GCQ_ERRORS_INVALID_PROFILE;
		}

		pxProfile = (FW_IF_GCQ_PROFILE_TYPE *)pxCfg->pvProfile;

		switch (ulOption) {
		case FW_IF_COMMON_IOCTRL_FLUSH_TX:
		case FW_IF_COMMON_IOCTRL_FLUSH_RX:
			break;

		case FW_IF_COMMON_IOCTRL_GET_RX_MODE:
			if (FW_IF_GCQ_INTERRUPT_MODE_NONE ==
			    pxCfg->xInterruptMode) {
				*(uint32_t *)pvValue = FW_IF_RX_MODE_POLLING;
			} else {
				*(uint32_t *)pvValue = FW_IF_RX_MODE_EVENT;
			}
			break;

		case FW_IF_GCQ_IOCTRL_SET_OPAQUE_HANDLE:
			pxProfile->ulIOHandle = *(uint32_t *)pvValue;
			PLL_DBG(FW_IF_GCQ_NAME,
				"GCQ IOCTL - set opaque handle 0x%x\r\n",
				pxProfile->ulIOHandle);
			break;

		case FW_IF_GCQ_IOCTRL_GET_OPAQUE_HANDLE:
			PLL_DBG(FW_IF_GCQ_NAME,
				"GCQ IOCTL - get opaque handle 0x%x\r\n",
				pxProfile->ulIOHandle);
			*(uint32_t *)pvValue = pxProfile->ulIOHandle;
			break;

		default:
			xRet = (FW_IF_GCQ_ERRORS_TYPE)
				FW_IF_ERRORS_UNRECOGNISED_OPTION;
			PLL_DBG(FW_IF_GCQ_NAME,
				"Error:  GCQ IOCTL unrecognised option\r\n");
			break;
		}

		return xRet;
	}
}

static uint32_t prvGCQBindCallback(void *pvFWIf, FW_IF_callback *pxNewFunc)
{
	FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
	FW_IF_CFG *pxThisIf = (FW_IF_CFG *)pvFWIf;
	if (CHECK_NULL(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_CFG(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_FIREWALLS(pxThisIf)) {
		return FW_IF_ERRORS_INVALID_HANDLE;
	}
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}
	if (CHECK_NULL(pxNewFunc)) {
		return FW_IF_ERRORS_PARAMS;
	};

	pxThisIf->raiseEvent = pxNewFunc;
	PLL_DBG(FW_IF_GCQ_NAME, "FW_IF_bindCallback called\r\n");

	return xRet;
}

uint32_t ulFW_IF_GCQ_Init(FW_IF_GCQ_INIT_CFG *pxCfg)
{
	FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
	if (CHECK_NULL(pxCfg)) {
		return FW_IF_ERRORS_PARAMS;
	};
	if (CHECK_NOT_NULL(pxCfg->pvIOAccess)) {
		return FW_IF_ERRORS_PARAMS;
	};

	if (FW_IF_FALSE != iInitialised) {
		xRet = (FW_IF_GCQ_ERRORS_TYPE)FW_IF_ERRORS_DRIVER_IN_USE;
	} else {
		xGCQIOAccess.xGCQReadMem32 = prvulReadMemReg32;
		xGCQIOAccess.xGCQWriteMem32 = prvvWriteMemReg32;
		xGCQIOAccess.xGCQReadReg32 = prvulReadMemReg32;
		xGCQIOAccess.xGCQWriteReg32 = prvvWriteMemReg32;
		xLocalCfg.pvIOAccess = &xGCQIOAccess;
		iInitialised = FW_IF_TRUE;

		PLL_DBG(FW_IF_GCQ_NAME, "FW_IF_GCQ_init\r\n");
	}

	return xRet;
}

void ulFW_IF_GCQ_Deinit(void)
{
	iInitialised = FW_IF_FALSE;
}

uint32_t ulFW_IF_GCQ_Create(FW_IF_CFG *xFWIf, FW_IF_GCQ_CFG *xGCQCfg)
{
	FW_IF_GCQ_ERRORS_TYPE xRet = FW_IF_GCQ_ERRORS_NONE;
	if (CHECK_DRIVER) {
		return FW_IF_ERRORS_DRIVER_NOT_INITIALISED;
	}
	if (CHECK_NULL(xFWIf)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}
	if (CHECK_NULL(xGCQCfg)) {
		return FW_IF_ERRORS_INVALID_CFG;
	}

	if ((MAX_FW_IF_GCQ_MODE > xGCQCfg->xMode) &&
	    (MAX_FW_IF_GCQ_INTERRUPT_MODE > xGCQCfg->xInterruptMode)) {
		FW_IF_CFG myLocalIf = { .upperFirewall = GCQ_UPPER_FIREWALL,
					.open = &prvGCQOpen,
					.close = &prvGCQClose,
					.write = &prvGCQWrite,
					.read = &prvGCQRead,
					.ioctrl = &prvGCQIOCtrl,
					.bindCallback = &prvGCQBindCallback,
					.cfg = (void *)xGCQCfg,
					.lowerFirewall = GCQ_LOWER_FIREWALL };

		memcpy(xFWIf, &myLocalIf, sizeof(FW_IF_CFG));
		PLL_DBG(FW_IF_GCQ_NAME, "FW_IF_GCQ_create\r\n");
	} else {
		xRet = (FW_IF_GCQ_ERRORS_TYPE)FW_IF_ERRORS_INVALID_CFG;
	}

	return xRet;
}

int iFW_IF_GCQ_PrintStatistics(void)
{
	FW_IF_GCQ_ERRORS_TYPE xRet =
		(FW_IF_GCQ_ERRORS_TYPE)FW_IF_ERRORS_DRIVER_NOT_INITIALISED;

	return xRet;
}

int iFW_IF_GCQ_ClearStatistics(void)
{
	FW_IF_GCQ_ERRORS_TYPE xRet =
		(FW_IF_GCQ_ERRORS_TYPE)FW_IF_ERRORS_DRIVER_NOT_INITIALISED;

	return xRet;
}
