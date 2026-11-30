/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#undef TRACE_SYSTEM
#define TRACE_SYSTEM mango_virtio

#if !defined(_TRACE_MANGO_VIRTIO_NET_H) || defined(TRACE_HEADER_MULTI_READ)
#define _TRACE_MANGO_VIRTIO_NET_H

#include <linux/tracepoint.h>
#include <linux/types.h>

// clang-format off

TRACE_EVENT(mango_virtio_tx_desc_flags,
	TP_PROTO(u16 queue_id, u16 desc_idx, u16 flags),
	TP_ARGS(queue_id, desc_idx, flags),
	TP_STRUCT__entry(
		__field(u16, queue_id)
		__field(u16, desc_idx)
		__field(u16, flags)
	),
	TP_fast_assign(
		__entry->queue_id = queue_id;
		__entry->desc_idx = desc_idx;
		__entry->flags = flags;
	),
	TP_printk("[TX-%u][%u] vq->packed.vring.desc[i].flags = 0x%x",
		__entry->queue_id, __entry->desc_idx, __entry->flags)
);

TRACE_EVENT(mango_virtio_tx_head_flags,
	TP_PROTO(u16 queue_id, u16 head_idx, u16 flags),
	TP_ARGS(queue_id, head_idx, flags),
	TP_STRUCT__entry(
		__field(u16, queue_id)
		__field(u16, head_idx)
		__field(u16, flags)
	),
	TP_fast_assign(
		__entry->queue_id = queue_id;
		__entry->head_idx = head_idx;
		__entry->flags = flags;
	),
	TP_printk("[TX-%u][%u] vq->packed.vring.desc[head].flags = 0x%x",
		__entry->queue_id, __entry->head_idx, __entry->flags)
);

// clang-format on

#endif

#undef TRACE_INCLUDE_PATH
#define TRACE_INCLUDE_PATH .

#undef TRACE_INCLUDE_FILE
#define TRACE_INCLUDE_FILE mango_virtio_net_trace

#include <trace/define_trace.h>
