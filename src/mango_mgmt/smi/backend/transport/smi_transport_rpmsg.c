// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/io.h>
#include <linux/of_address.h>

#include "fw_if_rpmsg.h"
#include "smi_boot.h"
#include "smi_rpmsg_glue.h"
#include "smi_transport_backend.h"

#ifdef CONFIG_OF

#define RPMSG_CHANNEL_WAIT_MS (2000)

static int rpmsg_start(struct smi_transport *tp_ctx)
{
	smi_transport_set_halted(tp_ctx, false);

	return 0;
}

static void rpmsg_stop(struct smi_transport *tp_ctx)
{
	smi_transport_set_halted(tp_ctx, true);
}

static int rpmsg_shm_read(struct smi_transport *tp_ctx, uint32_t offset,
			  void *dst, size_t len)
{
	if (!tp_ctx || !dst || !tp_ctx->payload_base_virt_addr)
		return -EINVAL;

	if (!smi_span_ok(&tp_ctx->layout.data, offset, len))
		return -EINVAL;

	memcpy(dst, (u8 *)tp_ctx->payload_base_virt_addr + offset, len);

	return 0;
}

static int rpmsg_shm_write(struct smi_transport *tp_ctx, uint32_t offset,
			   const void *src, size_t len)
{
	if (!tp_ctx || !src || !tp_ctx->payload_base_virt_addr)
		return -EINVAL;

	if (!smi_span_ok(&tp_ctx->layout.data, offset, len))
		return -EINVAL;

	memcpy((u8 *)tp_ctx->payload_base_virt_addr + offset, src, len);
	return 0;
}

static int rpmsg_window_read(struct smi_transport *tp_ctx, uint32_t off,
			     void *dst, size_t len)
{
	if (!tp_ctx || !dst || !tp_ctx->payload_base_virt_addr)
		return -EINVAL;

	if (!smi_span_in(tp_ctx->payload_len, off, len))
		return -ERANGE;

	memcpy(dst, (u8 *)tp_ctx->payload_base_virt_addr + off, len);

	return 0;
}

static int rpmsg_window_read32(struct smi_transport *tp_ctx, uint32_t off,
			       uint32_t *out)
{
	const u8 *base;

	if (!tp_ctx || !out || !tp_ctx->payload_base_virt_addr)
		return -EINVAL;

	if (!smi_span_in(tp_ctx->payload_len, off, sizeof(*out)))
		return -ERANGE;

	base = (const u8 *)tp_ctx->payload_base_virt_addr;
	*out = READ_ONCE(*(const u32 *)(base + off));

	return 0;
}

static const struct smi_transport_ops rpmsg_ops = {
	.read = rpmsg_shm_read,
	.write = rpmsg_shm_write,
	.window_read = rpmsg_window_read,
	.window_read32 = rpmsg_window_read32,
	.start = rpmsg_start,
	.stop = rpmsg_stop,
	.check_compatibility = NULL,
};

static void *rpmsg_map_region(struct device *dev, const char *name, int idx,
			      resource_size_t *len, resource_size_t *pa)
{
	struct device_node *node;
	struct resource r;
	void *base;
	int at = idx;

	if (name) {
		const int named = of_property_match_string(
			dev->of_node, "memory-region-names", name);

		if (named >= 0)
			at = named;
	}
	if (at < 0)
		return NULL;

	node = of_parse_phandle(dev->of_node, "memory-region", at);
	if (!node)
		return NULL;

	if (of_address_to_resource(node, 0, &r)) {
		of_node_put(node);
		return NULL;
	}
	of_node_put(node);

	base = devm_memremap(dev, r.start, resource_size(&r), MEMREMAP_WC);
	if (IS_ERR_OR_NULL(base))
		return NULL;

	dev_info(dev, "%s region: 0x%llx, %llu bytes at %p\n",
		 name ? name : "shm", (unsigned long long)r.start,
		 (unsigned long long)resource_size(&r), base);

	if (len)
		*len = resource_size(&r);
	if (pa)
		*pa = r.start;

	return base;
}

#define RPMSG_TX_CAPACITY (496u)

static int rpmsg_create(struct smi_transport *tp_ctx,
			const struct smi_transport_res *res)
{
	struct device *dev;
	resource_size_t lane_len = 0;
	resource_size_t ro_len = 0;
	resource_size_t lane_pa = 0;
	const struct smi_boot_dialect *dialect = NULL;
	uint32_t fal;
	u32 epoch = 0;
	int ret;

	(void)res;

	if (!tp_ctx || !tp_ctx->dev)
		return -EINVAL;

	dev = tp_ctx->dev;

	if (!dev->of_node) {
		dev_err(dev,
			"No device tree node — cannot map shared memory\n");
		return -ENODEV;
	}

	tp_ctx->payload_base_virt_addr =
		rpmsg_map_region(dev, "lane", 0, &lane_len, &lane_pa);
	if (!tp_ctx->payload_base_virt_addr) {
		dev_err(dev, "Failed to map this lane's shared memory\n");
		return -ENOMEM;
	}
	tp_ctx->payload_len = (uint32_t)lane_len;
	tp_ctx->payload_pa = (uint64_t)lane_pa;

	tp_ctx->ro_base = rpmsg_map_region(dev, "ro", -1, &ro_len, NULL);
	tp_ctx->ro_len = (uint32_t)ro_len;

	tp_ctx->ops = &rpmsg_ops;

	fal = ulFW_IF_RPMsg_Create(&tp_ctx->fw_if_cfg, &tp_ctx->backend.rpmsg);
	if (fal) {
		TP_ERR(tp_ctx, "RPMSG library refused the channel (FAL 0x%x)",
		       fal);
		return fw_if_err_to_errno(fal);
	}

	ret = smi_rpmsg_chan_await(smi_rpmsg_channel(), RPMSG_CHANNEL_WAIT_MS,
				   &dialect, &epoch);
	if (ret) {
		dev_dbg(dev, "RPMsg channel wait timeout\n");
		return ret;
	}
	ret = dialect->rpmsg_attach(tp_ctx);
	if (ret)
		return ret;
	if (!smi_rpmsg_chan_current(smi_rpmsg_channel(), epoch))
		return -EPROBE_DEFER;
	tp_ctx->backend.rpmsg.epoch = epoch;
	tp_ctx->tx_capacity = RPMSG_TX_CAPACITY;
	return 0;
}

const struct smi_transport_backend rpmsg_transport_backend = {
	.type = FW_IF_TYPE_RPMSG,
	.ops = &rpmsg_ops,
	.create = rpmsg_create,
};

#else

static int rpmsg_create(struct smi_transport *tp_ctx,
			const struct smi_transport_res *res)
{
	return -ENODEV;
}

const struct smi_transport_backend rpmsg_transport_backend = {
	.type = FW_IF_TYPE_RPMSG,
	.ops = NULL,
	.create = rpmsg_create,
};

#endif
