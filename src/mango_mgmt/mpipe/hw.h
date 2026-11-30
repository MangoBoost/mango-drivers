/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_MPIPE_HW_H_
#define _MANGO_MGMT_MPIPE_HW_H_

#include <linux/types.h>

struct mango_mgmt_dev;

#define MANGO_MGMT_MPIPE_BLOCK_SIZE 4
#define MANGO_MGMT_MPIPE_QUEUE_SIZE 256
#define MANGO_MGMT_MPIPE_QUEUE_BYTES (256 * 4)

void mango_mgmt_mpipe_hw_send(struct mango_mgmt_dev *dev, u32 data);
u32 mango_mgmt_mpipe_hw_recv(struct mango_mgmt_dev *dev);

size_t mango_mgmt_mpipe_hw_tx_available(struct mango_mgmt_dev *dev);
size_t mango_mgmt_mpipe_hw_rx_available(struct mango_mgmt_dev *dev);

void mango_mgmt_mpipe_hw_enable_tx_irq(struct mango_mgmt_dev *dev,
				       u16 threshold);
void mango_mgmt_mpipe_hw_enable_rx_irq(struct mango_mgmt_dev *dev,
				       u16 threshold);
void mango_mgmt_mpipe_hw_disable_tx_irq(struct mango_mgmt_dev *dev);
void mango_mgmt_mpipe_hw_disable_rx_irq(struct mango_mgmt_dev *dev);

typedef void (*mango_mgmt_mpipe_irq_callback_t)(struct mango_mgmt_dev *dev);

struct mango_mgmt_mpipe_hw_config {
	mango_mgmt_mpipe_irq_callback_t tx_callback;
	mango_mgmt_mpipe_irq_callback_t rx_callback;
};

void mango_mgmt_mpipe_hw_irq_handler(struct mango_mgmt_dev *dev);

void mango_mgmt_mpipe_hw_tx_irq(struct mango_mgmt_dev *dev);
void mango_mgmt_mpipe_hw_rx_irq(struct mango_mgmt_dev *dev);

size_t mango_mgmt_mpipe_hw_tx_fill(struct mango_mgmt_dev *dev);
size_t mango_mgmt_mpipe_hw_rx_fill(struct mango_mgmt_dev *dev);
long mango_mgmt_mpipe_hw_irq_count(struct mango_mgmt_dev *dev);
long mango_mgmt_mpipe_hw_tx_irq_count(struct mango_mgmt_dev *dev);
long mango_mgmt_mpipe_hw_rx_irq_count(struct mango_mgmt_dev *dev);

int mango_mgmt_mpipe_hw_init(struct mango_mgmt_dev *dev,
			     const struct mango_mgmt_mpipe_hw_config *config);
void mango_mgmt_mpipe_hw_exit(struct mango_mgmt_dev *dev);

int mango_mgmt_mpipe_hw_poll_start(struct mango_mgmt_dev *dev);
void mango_mgmt_mpipe_hw_poll_stop(struct mango_mgmt_dev *dev);

#endif
