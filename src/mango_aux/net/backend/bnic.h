// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */
#ifndef _BNIC_H_
#define _BNIC_H_

#include <mango_virtio_net.h>

struct mango_net_dev;

#define BNIC_VIRTIO_NET_FEATURES                                               \
	(MANGO_VIRTIO_COMMON_FEATURES | (1ULL << VIRTIO_NET_F_HOST_TSO4) |     \
	 (1ULL << VIRTIO_NET_F_CSUM) | (1ULL << VIRTIO_NET_F_GUEST_CSUM) |     \
	 (1ULL << VIRTIO_NET_F_CTRL_VQ) | (1ULL << VIRTIO_NET_F_MAC) |         \
	 (1ULL << VIRTIO_NET_F_MQ))

#define MAX_HW_VQ_IDS (256)
#define BNIC_VIRTQUEUE_SIZE (2048)

#define BNIC_RSS_KEY_SIZE 40u
#define BNIC_RSS_INDIR_SIZE 128u

#define BNIC_COALESCE_USECS_MAX 200u
#define BNIC_COALESCE_FRAMES_MAX 128u

#define BNIC_RX_HW_VQ_ID(virtio, idx)                                          \
	((virtio)->rx_virtqs[(idx)].common.vq->hw_vq_id)
#define BNIC_TX_HW_VQ_ID(virtio, idx)                                          \
	((virtio)->tx_virtqs[(idx)].common.vq->hw_vq_id)

#define BNIC_DRIVER_CONFIG_HW_MASK (0x3)

typedef union {
	u32 raw;
} bnic_feature;

CT_ASSERT(sizeof(bnic_feature) == sizeof(u32));

typedef union {
	struct {
		u32 tso_enable : 1;
		u32 rss_enable : 1;
		u32 mrg_rxbuf : 1;
		u32 tx_checksum : 1;
		u32 rx_checksum : 1;
		u32 rsvd : 27;
	};
	u32 raw;
} bnic_config;

CT_ASSERT(sizeof(bnic_config) == sizeof(u32));

int bnic_open_device(struct mango_net_dev *net);
void bnic_close_device(struct mango_net_dev *net);
int bnic_config_sriov(struct mango_net_dev *net, int num_vfs);
void bnic_quiesce_fatal(struct mango_net_dev *net);
int bnic_dump_qpair(struct mango_net_dev *net, uint32_t qid);

#endif
