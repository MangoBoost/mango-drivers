// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/io.h>

#include "fw_if_gcq.h"
#include "gcq.h"
#include "smi.h"
#include "smi_boot.h"
#include "smi_transport_backend.h"

static int gcq_start_services(struct smi_transport *tp_ctx)
{
	if (!tp_ctx)
		return -EINVAL;

	TP_VDBG(tp_ctx, "Starting GCQ services");

	smi_transport_set_halted(tp_ctx, false);

	TP_VDBG(tp_ctx, "Successfully started GCQ service");

	return SUCCESS;
}

static int memcpy_gcq_payload_from_device(struct smi_transport *tp_ctx,
					  uint32_t offset, void *dst,
					  size_t len)
{
	if (!tp_ctx || !dst)
		return -EINVAL;
	if (!smi_span_ok(&tp_ctx->layout.data, offset, len))
		return -EINVAL;

	memcpy_fromio(dst,
		      (void __iomem *)(tp_ctx->payload_base_virt_addr +
				       tp_ctx->layout.lane_off + offset),
		      len);

	return SUCCESS;
}

static int memcpy_gcq_payload_to_device(struct smi_transport *tp_ctx,
					uint32_t offset, const void *data,
					size_t len)
{
	if (!tp_ctx || !data)
		return -EINVAL;
	if (!smi_span_ok(&tp_ctx->layout.data, offset, len))
		return -EINVAL;

	memcpy_toio((void __iomem *)(tp_ctx->payload_base_virt_addr +
				     tp_ctx->layout.lane_off + offset),
		    data, len);

	return 0;
}

static int gcq_window_read(struct smi_transport *tp_ctx, uint32_t off,
			   void *dst, size_t len)
{
	void __iomem *base;

	if (!tp_ctx || !dst)
		return -EINVAL;

	base = READ_ONCE(tp_ctx->payload_base_virt_addr);
	if (!base)
		return -ENODEV;
	if (!smi_span_in(tp_ctx->payload_len, off, len))
		return -ERANGE;

	memcpy_fromio(dst, base + off, len);

	return SUCCESS;
}

static int gcq_window_read32(struct smi_transport *tp_ctx, uint32_t off,
			     uint32_t *out)
{
	void __iomem *base;

	if (!tp_ctx || !out)
		return -EINVAL;

	base = READ_ONCE(tp_ctx->payload_base_virt_addr);
	if (!base)
		return -ENODEV;
	if (!smi_span_in(tp_ctx->payload_len, off, sizeof(*out)))
		return -ERANGE;

	*out = readl(base + off);

	return SUCCESS;
}

static void gcq_stop_services(struct smi_transport *tp_ctx)
{
	smi_transport_set_halted(tp_ctx, true);
}

static int gcq_check_compatibility(struct smi_transport *tp_ctx, uint16_t major,
				   uint16_t minor)
{
	GCQ_VERSION_TYPE ver = { 0 };

	if (!tp_ctx)
		return -EINVAL;

	if (iGCQGetVersion(&ver) == SUCCESS) {
		if ((ver.ucVerMajor == major) && (ver.ucVerMinor == minor)) {
			TP_DBG(tp_ctx,
			       "Message Layer Supported Version : %d.%d", major,
			       minor);
			return SUCCESS;
		}
	}

	TP_WARN(tp_ctx,
		"Message Layer version differs (this build %d.%d, SMC %d.%d)",
		ver.ucVerMajor, ver.ucVerMinor, major, minor);

	return -ENOTSUPP;
}

static const struct smi_transport_ops gcq_ops = {
	.read = memcpy_gcq_payload_from_device,
	.write = memcpy_gcq_payload_to_device,
	.window_read = gcq_window_read,
	.window_read32 = gcq_window_read32,
	.start = gcq_start_services,
	.stop = gcq_stop_services,
	.check_compatibility = gcq_check_compatibility,
};

static int gcq_create(struct smi_transport *tp_ctx,
		      const struct smi_transport_res *res)
{
	struct gcq_partition_layout gcq_layout = { 0 };
	struct smi_layout layout = { 0 };
	struct smi_log_view log_view = { 0 };
	uint32_t fal;
	int ret;

	if (!res || !res->queue_base || !res->payload_base ||
	    !res->payload_len) {
		TP_ERR(tp_ctx,
		       "GCQ needs a queue and a payload region: queue %s, payload %s of %u bytes",
		       (res && res->queue_base) ? "mapped" : "absent",
		       (res && res->payload_base) ? "mapped" : "absent",
		       res ? res->payload_len : 0u);
		return -EINVAL;
	}

	tp_ctx->base_virt_addr = res->queue_base;
	tp_ctx->payload_base_virt_addr = res->payload_base;
	tp_ctx->payload_len = res->payload_len;
	tp_ctx->ops = &gcq_ops;

	ret = smi_boot_probe(tp_ctx, NULL, &layout, &gcq_layout, &log_view);
	if (ret)
		return ret;

	if ((0u == gcq_layout.sq_slot_bytes) ||
	    (gcq_layout.cq_slot_bytes < SMI_COMPLETION_FRAME_BYTES) ||
	    (gcq_layout.sq_slot_bytes > gcq_layout.ring_len) ||
	    (gcq_layout.cq_slot_bytes > gcq_layout.ring_len)) {
		TP_ERR(tp_ctx,
		       "window states %u B / %u B ring slots in a %u B ring",
		       gcq_layout.sq_slot_bytes, gcq_layout.cq_slot_bytes,
		       gcq_layout.ring_len);
		return -EPROTO;
	}
	if (!smi_span_in(smi_lane_room(tp_ctx->payload_len, layout.lane_off),
			 gcq_layout.ring_off, gcq_layout.ring_len) ||
	    (0u == gcq_layout.ring_len)) {
		TP_ERR(tp_ctx,
		       "window states a %u B ring at +%u of a lane at +%u, mapping is %u B",
		       gcq_layout.ring_len, gcq_layout.ring_off,
		       layout.lane_off, tp_ctx->payload_len);
		return -EPROTO;
	}

	smi_transport_take_layout(tp_ctx, &layout);

	ret = smi_transport_take_log_view(tp_ctx, &log_view);
	if (ret)
		return ret;

	tp_ctx->backend.gcq.ullBaseAddress = (uint64_t)tp_ctx->base_virt_addr;
	tp_ctx->backend.gcq.xInterruptMode = FW_IF_GCQ_INTERRUPT_MODE_NONE;
	tp_ctx->backend.gcq.xMode = FW_IF_GCQ_MODE_CONSUMER;
	tp_ctx->backend.gcq.ullRingAddress =
		(uint64_t)((u8 *)tp_ctx->payload_base_virt_addr +
			   layout.lane_off + gcq_layout.ring_off);
	tp_ctx->backend.gcq.ulRingLength = (uint64_t)gcq_layout.ring_len;
	tp_ctx->backend.gcq.ulSubmissionQueueSlotSize =
		gcq_layout.sq_slot_bytes;
	tp_ctx->backend.gcq.ulCompletionQueueSlotSize =
		gcq_layout.cq_slot_bytes;
	tp_ctx->backend.gcq.pbStop = tp_ctx->stop;
	tp_ctx->tx_capacity = gcq_layout.sq_slot_bytes;

	fal = ulFW_IF_GCQ_Create(&tp_ctx->fw_if_cfg, &tp_ctx->backend.gcq);
	if (fal)
		TP_ERR(tp_ctx, "GCQ library refused the ring (FAL 0x%x)", fal);
	return fw_if_err_to_errno(fal);
}

const struct smi_transport_backend gcq_transport_backend = {
	.type = FW_IF_TYPE_GCQ,
	.ops = &gcq_ops,
	.create = gcq_create,
};
