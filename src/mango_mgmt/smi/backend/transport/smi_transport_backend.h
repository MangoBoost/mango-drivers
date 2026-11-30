// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_TRANSPORT_BACKEND_H
#define SMI_TRANSPORT_BACKEND_H

#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>

#include "fw_if.h"
#include "fw_if_gcq.h"
#include "fw_if_rpmsg.h"
#include "smi_log.h"
#include "smi_boot.h"
#include "smi_transport.h"

struct smi_slot_class {
	uint32_t base;
	uint32_t size;
	uint8_t count;
	uint32_t free_map;
	uint32_t retired_map;
	uint32_t waiters;
	spinlock_t lock;
	wait_queue_head_t wq;
};

#define SMI_SLOT_ALIGN (64u)

struct smi_v2_slots {
	uint32_t stride;
	uint32_t count;
};

#define SMI_SLOTS_BULK (1u)

#define SMC_DATA_ADDR_OFF (1024 * 1024)

#define TP_ERR(tp, fmt, arg...) SMI_DEV_ERR((tp)->dev, fmt, ##arg)
#define TP_WARN(tp, fmt, arg...) SMI_DEV_WARN((tp)->dev, fmt, ##arg)
#define TP_DBG(tp, fmt, arg...) SMI_DEV_DBG((tp)->dev, fmt, ##arg)
#define TP_VDBG(tp, fmt, arg...) SMI_DEV_VDBG((tp)->dev, fmt, ##arg)

static inline bool smi_span_in(uint32_t maplen, uint32_t off, size_t len)
{
	return (0u != maplen) &&
	       (((uint64_t)off + (uint64_t)len) <= (uint64_t)maplen);
}

static inline uint32_t smi_lane_room(uint32_t maplen, uint32_t lane_off)
{
	return (lane_off < maplen) ? (maplen - lane_off) : 0u;
}

static inline bool smi_span_ok(const struct smi_span *r, uint32_t off,
			       size_t len)
{
	if (!r)
		return false;

	return ((uint64_t)off >= (uint64_t)r->start) &&
	       (((uint64_t)off + (uint64_t)len) <=
		((uint64_t)r->start + (uint64_t)r->len));
}

struct smi_transport *smi_transport_alloc(struct device *dev, FW_IF_TYPE type);
int smi_transport_slots_init(struct smi_transport *tp);

void smi_transport_fit_pub(struct smi_transport *tp,
			   struct smi_pub_layout *pub);

void smi_transport_take_layout(struct smi_transport *tp,
			       const struct smi_layout *layout);

static inline void smi_data_payload(const struct smi_span *data, uint32_t *addr,
				    uint32_t *len)
{
	*addr = data->start + SMC_DATA_ADDR_OFF;
	*len = (data->len >= SMC_DATA_ADDR_OFF)
		       ? (data->len - SMC_DATA_ADDR_OFF)
		       : 0;
}

struct smi_transport_ops {
	int (*read)(struct smi_transport *tp, uint32_t offset, void *dst,
		    size_t len);
	int (*write)(struct smi_transport *tp, uint32_t offset, const void *src,
		     size_t len);

	int (*window_read)(struct smi_transport *tp, uint32_t off, void *dst,
			   size_t len);
	int (*window_read32)(struct smi_transport *tp, uint32_t off,
			     uint32_t *out);

	int (*start)(struct smi_transport *tp);
	void (*stop)(struct smi_transport *tp);

	int (*check_compatibility)(struct smi_transport *tp, uint16_t major,
				   uint16_t minor);
};

struct smi_transport {
	struct device *dev;
	struct smi_layout layout;
	void __iomem *payload_base_virt_addr;
	uint32_t payload_len;
	uint32_t ro_len;
	uint64_t payload_pa;
	const void *ro_base;
	const bool *stop;
	uint32_t tx_capacity;
	void __iomem *base_virt_addr;
	FW_IF_CFG fw_if_cfg;
	FW_IF_TYPE type;
	union {
		FW_IF_GCQ_CFG gcq;
		FW_IF_RPMSG_CFG rpmsg;
	} backend;
	const struct smi_transport_ops *ops;
	struct smi_log_view log_view;
	struct mutex cmd_lock;
	bool halted;
	struct smi_slot_class bulk;
	struct smi_v2_slots v2_slots;
	wait_queue_head_t cid_wq;
};

struct smi_transport_backend {
	FW_IF_TYPE type;
	const struct smi_transport_ops *ops;
	int (*create)(struct smi_transport *tp,
		      const struct smi_transport_res *res);
};

extern const struct smi_transport_backend gcq_transport_backend;
extern const struct smi_transport_backend rpmsg_transport_backend;

#endif
