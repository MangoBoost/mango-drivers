/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 * SPDX-License-Identifier: MIT
 */

#ifndef _GCQ_RING_H_
#define _GCQ_RING_H_

struct GCQ_HEADER_TYPE {
	uint32_t ulHdrMagic;
	uint32_t ulHdrVersion;

	uint32_t ulHdrSlotNum;
	uint32_t ulHdrSQOffset;
	uint32_t ulHdrSQSlotSize;
	uint32_t ulHdrCQOffset;

	uint32_t ulHdrSQConsumed;
	uint32_t ulHdrCQConsumed;
	uint32_t ulHdrFlags;

	uint32_t ulHdrSQProduced;
	uint32_t ulHdrCQProduced;
};

struct GCQ_RING_TYPE {
	struct GCQ_INSTANCE_TYPE *pxGCQInstance;
	uint32_t ulRingSlotNum;
	uint32_t ulRingSlotSize;
	uint32_t ulRingProduced;
	uint32_t ulRingConsumed;
	uint64_t ullRingProducedAddr;
	uint64_t ullRingConsumedAddr;
	uint64_t ullRingSlotAddr;
};

static inline void
prvvGCQInitRing(const struct GCQ_INSTANCE_TYPE *pxGCQInstance,
		struct GCQ_RING_TYPE *pxRing, uint64_t ullProducedAddr,
		uint64_t ullConsumedAddr, uint64_t ullSlotAddr,
		uint32_t ulSlotNum, uint32_t ulSlotSize)
{
	gcq_assert(pxGCQInstance);
	gcq_assert(pxRing);

	pxRing->pxGCQInstance = (struct GCQ_INSTANCE_TYPE *)&pxGCQInstance;
	pxRing->ullRingProducedAddr = ullProducedAddr;
	pxRing->ullRingConsumedAddr = ullConsumedAddr;
	pxRing->ullRingSlotAddr = ullSlotAddr;
	pxRing->ulRingSlotSize = ulSlotSize;
	pxRing->ulRingSlotNum = ulSlotNum;
	pxRing->ulRingProduced = pxRing->ulRingConsumed = 0;

	GCQ_DEBUG("Produced Tail:0x%llx\r\n", ullProducedAddr);
	GCQ_DEBUG("Consumed Tail:0x%llx\r\n", ullConsumedAddr);
	GCQ_DEBUG("Slot Addr:0x%llx\r\n", ullSlotAddr);
	GCQ_DEBUG("Slot Size:%ld\r\n", ulSlotSize);
	GCQ_DEBUG("Slot Num:%ld\r\n", ulSlotNum);
}

static inline uint32_t prvulGCQRingLen(uint32_t ulNumSlots,
				       uint32_t ulSQSlotSize,
				       uint32_t ulCQSlotSize)
{
	return (sizeof(struct GCQ_HEADER_TYPE) +
		(ulNumSlots * (ulSQSlotSize + ulCQSlotSize)));
}

static inline void prvvGCQCopyToRing(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
				     uint8_t *pucBuffer, uint64_t ullDestAddr,
				     uint32_t ulLen)
{
	gcq_assert(pxGCQIOAccess);
	gcq_assert(pucBuffer);

	{
		int i = 0;
		uint32_t *ulSrcAddr = (uint32_t *)pucBuffer;
		for (i = 0; i < (ulLen / 4); i++, (ullDestAddr += 4)) {
			pxGCQIOAccess->xGCQWriteMem32(ullDestAddr,
						      ulSrcAddr[i]);
		}
	}
}

static inline void prvvGCQCopyFromRing(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
				       uint8_t *pucBuffer, uint64_t ullSrcAddr,
				       uint32_t ulLen)
{
	gcq_assert(pxGCQIOAccess);
	gcq_assert(pucBuffer);

	{
		int i = 0;
		uint32_t *ullDestAddr = (uint32_t *)pucBuffer;
		for (i = 0; i < (ulLen / 4); i++, ullSrcAddr += 4) {
			ullDestAddr[i] =
				pxGCQIOAccess->xGCQReadMem32(ullSrcAddr);
		}
	}
}

static inline void
prvvGCQRingReadProduced(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
			GCQ_FLAGS_TYPE xGCQFlags, struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxGCQIOAccess);

	if (unlikely(GCQ_FEATURES_NEED_DOUBLE_MEM_READ(xGCQFlags))) {
		pxRing->ulRingProduced = ulGCQFeaturesHandleDoubleRead32(
			pxGCQIOAccess, pxRing->ullRingProducedAddr);
	} else {
		pxRing->ulRingProduced =
			(GCQ_FEATURES_IS_IN_MEM_PTR(xGCQFlags)
				 ? pxGCQIOAccess->xGCQReadMem32(
					   pxRing->ullRingProducedAddr)
				 : pxGCQIOAccess->xGCQReadReg32(
					   pxRing->ullRingProducedAddr));
	}
}

static inline void
prvvGCQRingWriteProduced(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
			 GCQ_FLAGS_TYPE xGCQFlags,
			 const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxGCQIOAccess);
	gcq_assert(pxRing);

	(GCQ_FEATURES_IS_IN_MEM_PTR(xGCQFlags)
		 ? pxGCQIOAccess->xGCQWriteMem32(pxRing->ullRingProducedAddr,
						 pxRing->ulRingProduced)
		 : pxGCQIOAccess->xGCQWriteReg32(pxRing->ullRingProducedAddr,
						 pxRing->ulRingProduced));
}

static inline void
prvvGCQRingReadConsumed(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
			GCQ_FLAGS_TYPE xGCQFlags, struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxGCQIOAccess);
	gcq_assert(pxRing);

	if (unlikely(GCQ_FEATURES_NEED_DOUBLE_MEM_READ(xGCQFlags))) {
		pxRing->ulRingConsumed = ulGCQFeaturesHandleDoubleRead32(
			pxGCQIOAccess, pxRing->ullRingConsumedAddr);
	} else {
		pxRing->ulRingConsumed =
			(GCQ_FEATURES_IS_IN_MEM_PTR(xGCQFlags)
				 ? pxGCQIOAccess->xGCQReadMem32(
					   pxRing->ullRingConsumedAddr)
				 : pxGCQIOAccess->xGCQReadReg32(
					   pxRing->ullRingConsumedAddr));
	}
}

static inline void
prvvGCQRingWriteConsumed(const GCQ_IO_ACCESS_TYPE *pxGCQIOAccess,
			 GCQ_FLAGS_TYPE xGCQFlags,
			 const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxGCQIOAccess);
	gcq_assert(pxRing);

	(GCQ_FEATURES_IS_IN_MEM_PTR(xGCQFlags)
		 ? pxGCQIOAccess->xGCQWriteMem32(pxRing->ullRingConsumedAddr,
						 pxRing->ulRingConsumed)
		 : pxGCQIOAccess->xGCQWriteReg32(pxRing->ullRingConsumedAddr,
						 pxRing->ulRingConsumed));
}

static inline uint32_t prvucGCQRingIsFull(const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxRing);
	return ((pxRing->ulRingProduced - pxRing->ulRingConsumed) >=
		pxRing->ulRingSlotNum);
}

static inline uint32_t prvucGCQRingIsEmpty(const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxRing);
	return (pxRing->ulRingProduced == pxRing->ulRingConsumed);
}

static inline uint64_t
prvullGCQRingGetSlotPtrProduced(const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxRing);
	return (pxRing->ullRingSlotAddr +
		(uint64_t)pxRing->ulRingSlotSize *
			(pxRing->ulRingProduced & (pxRing->ulRingSlotNum - 1)));
}

static inline uint64_t
prvullGCQRingGetSlotPtrConsumed(const struct GCQ_RING_TYPE *pxRing)
{
	gcq_assert(pxRing);
	return (pxRing->ullRingSlotAddr +
		(uint64_t)pxRing->ulRingSlotSize *
			(pxRing->ulRingConsumed & (pxRing->ulRingSlotNum - 1)));
}

#endif
