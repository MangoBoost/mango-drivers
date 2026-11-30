/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/kthread.h>
#include <linux/atomic.h>

#include <mango_compat/delay.h>

#include "hw.h"
#include "../dev.h"
#include "../regmap.h"
#include "../transport/transport.h"

#define MANGO_MGMT_MPIPE_HW_STS_FILL_LEVEL_MASK GENMASK(8, 0)
#define MANGO_MGMT_MPIPE_HW_CTRL_HIGH_WM_SHIFT 9

struct mango_mgmt_mpipe_hw_regs {
	enum mango_mgmt_reg tx_data;
	enum mango_mgmt_reg rx_data;
	enum mango_mgmt_reg tx_status;
	enum mango_mgmt_reg rx_status;
	enum mango_mgmt_reg tx_ctrl;
	enum mango_mgmt_reg rx_ctrl;
};

static const struct mango_mgmt_mpipe_hw_regs mango_mgmt_mpipe_hw_regs_soc = {
	.tx_data = MGMT_REG_SOC_C2H_TX_DATA,
	.rx_data = MGMT_REG_SOC_H2C_RX_DATA,
	.tx_status = MGMT_REG_SOC_C2H_STS,
	.rx_status = MGMT_REG_SOC_H2C_STS,
	.tx_ctrl = MGMT_REG_SOC_C2H_CTRL,
	.rx_ctrl = MGMT_REG_SOC_H2C_CTRL,
};

static const struct mango_mgmt_mpipe_hw_regs mango_mgmt_mpipe_hw_regs_host = {
	.tx_data = MGMT_REG_HOST_H2C_TX_DATA,
	.rx_data = MGMT_REG_HOST_C2H_RX_DATA,
	.tx_status = MGMT_REG_HOST_H2C_STS,
	.rx_status = MGMT_REG_HOST_C2H_STS,
	.tx_ctrl = MGMT_REG_HOST_H2C_CTRL,
	.rx_ctrl = MGMT_REG_HOST_C2H_CTRL,
};

struct mango_mgmt_mpipe_hw_device {
	const struct mango_mgmt_mpipe_hw_config *config;

	const struct mango_mgmt_mpipe_hw_regs *regs;

	atomic_long_t irq_count;
	atomic_long_t tx_irq_count;
	atomic_long_t rx_irq_count;

	atomic_t tx_low_wm;
	atomic_t rx_high_wm;

	struct task_struct *poll_thread;

#ifdef DEBUG_MANGO_MGMT_MPIPE
	struct {
		struct mango_mgmt_mpipe_hw_trace {
			u32 *buf;
			size_t count;
			bool dumped;
		} TX, RX;
	} trace;
#endif
};

static void mango_mgmt_mpipe_hw_set_tx_watermarks(struct mango_mgmt_dev *dev,
						  u32 high_wm, u32 low_wm)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	enum mango_mgmt_reg reg = hw->regs->tx_ctrl;
	u32 ctrl_val =
		((u32)high_wm << MANGO_MGMT_MPIPE_HW_CTRL_HIGH_WM_SHIFT) |
		low_wm;

	mango_mgmt_regmap_write(dev, reg, ctrl_val);
}

static void mango_mgmt_mpipe_hw_set_rx_watermarks(struct mango_mgmt_dev *dev,
						  u32 high_wm, u32 low_wm)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	enum mango_mgmt_reg reg = hw->regs->rx_ctrl;
	u32 ctrl_val =
		((u32)high_wm << MANGO_MGMT_MPIPE_HW_CTRL_HIGH_WM_SHIFT) |
		low_wm;

	mango_mgmt_regmap_write(dev, reg, ctrl_val);
}

size_t mango_mgmt_mpipe_hw_tx_available(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 status = mango_mgmt_regmap_read(dev, hw->regs->tx_status);
	u32 fill_level;

	if (status == (u32)-1)
		return 0;

	fill_level = status & MANGO_MGMT_MPIPE_HW_STS_FILL_LEVEL_MASK;

	return (MANGO_MGMT_MPIPE_QUEUE_SIZE - fill_level);
}

size_t mango_mgmt_mpipe_hw_rx_available(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 status = mango_mgmt_regmap_read(dev, hw->regs->rx_status);

	if (status == (u32)-1)
		return 0;

	return (status & MANGO_MGMT_MPIPE_HW_STS_FILL_LEVEL_MASK);
}

#ifdef DEBUG_MANGO_MGMT_MPIPE
#define MPIPE_TRACE_WORDS (PAGE_SIZE / sizeof(u32))

#define mpipe_hw_trace_dump(dev, hw, dir)                                      \
	do {                                                                   \
		struct mango_mgmt_mpipe_hw_trace *const _t = &(hw)->trace.dir; \
		if (_t->buf && _t->count > 0 && !_t->dumped) {                 \
			_t->dumped = true;                                     \
			dev_info((dev)->dev,                                   \
				 "MPIPE " #dir " trace (%zu words):\n",        \
				 _t->count);                                   \
			print_hex_dump(KERN_INFO, "  " #dir ": ",              \
				       DUMP_PREFIX_OFFSET, 32, 4, _t->buf,     \
				       _t->count * sizeof(u32), false);        \
		}                                                              \
	} while (0)

#define mpipe_hw_trace_record(dev, hw, dir, word)                              \
	do {                                                                   \
		struct mango_mgmt_mpipe_hw_trace *const _t = &(hw)->trace.dir; \
		if (_t->buf && !_t->dumped) {                                  \
			if (_t->count < MPIPE_TRACE_WORDS)                     \
				_t->buf[_t->count++] = (word);                 \
			else                                                   \
				mpipe_hw_trace_dump(dev, hw, dir);             \
		}                                                              \
	} while (0)
#endif

#define MPIPE_WIRE_XOR 0xDEADBEEFu

void mango_mgmt_mpipe_hw_send(struct mango_mgmt_dev *dev, u32 data)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 wire = data ^ MPIPE_WIRE_XOR;

#ifdef DEBUG_MANGO_MGMT_MPIPE
	if (unlikely(mango_mgmt_mpipe_hw_tx_available(dev) == 0))
		dev_crit_once(dev->dev, "MPIPE TX: writing to full FIFO!\n");

	mpipe_hw_trace_record(dev, hw, TX, wire);
#endif

	mango_mgmt_regmap_write(dev, hw->regs->tx_data, wire);
}

u32 mango_mgmt_mpipe_hw_recv(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 wire;

#ifdef DEBUG_MANGO_MGMT_MPIPE
	if (unlikely(mango_mgmt_mpipe_hw_rx_available(dev) == 0))
		dev_crit_once(dev->dev, "MPIPE RX: reading from empty FIFO!\n");
#endif

	wire = mango_mgmt_regmap_read(dev, hw->regs->rx_data);

#ifdef DEBUG_MANGO_MGMT_MPIPE
	mpipe_hw_trace_record(dev, hw, RX, wire);
#endif

	return wire ^ MPIPE_WIRE_XOR;
}

static void mango_mgmt_mpipe_hw_event_handler_tx(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	if (hw->config->tx_callback) {
		hw->config->tx_callback(dev);
	}
}

static void mango_mgmt_mpipe_hw_event_handler_rx(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	if (hw->config->rx_callback) {
		hw->config->rx_callback(dev);
	}
}

void mango_mgmt_mpipe_hw_irq_handler(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	int tx_wm, rx_wm;

	atomic_long_inc(&hw->irq_count);

	tx_wm = atomic_read(&hw->tx_low_wm);
	if (tx_wm > 0) {
		u32 tx_fill = mango_mgmt_regmap_read(dev, hw->regs->tx_status) &
			      MANGO_MGMT_MPIPE_HW_STS_FILL_LEVEL_MASK;

		if (tx_fill < (u32)tx_wm) {
			atomic_long_inc(&hw->tx_irq_count);
			mango_mgmt_mpipe_hw_event_handler_tx(dev);
		}
	}

	rx_wm = atomic_read(&hw->rx_high_wm);
	if ((u32)rx_wm < MANGO_MGMT_MPIPE_QUEUE_SIZE) {
		u32 rx_fill = mango_mgmt_regmap_read(dev, hw->regs->rx_status) &
			      MANGO_MGMT_MPIPE_HW_STS_FILL_LEVEL_MASK;

		if (rx_fill > (u32)rx_wm) {
			atomic_long_inc(&hw->rx_irq_count);
			mango_mgmt_mpipe_hw_event_handler_rx(dev);
		}
	}
}

void mango_mgmt_mpipe_hw_tx_irq(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	atomic_long_inc(&hw->irq_count);
	atomic_long_inc(&hw->tx_irq_count);
	mango_mgmt_mpipe_hw_event_handler_tx(dev);
}

void mango_mgmt_mpipe_hw_rx_irq(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	atomic_long_inc(&hw->irq_count);
	atomic_long_inc(&hw->rx_irq_count);
	mango_mgmt_mpipe_hw_event_handler_rx(dev);
}

void mango_mgmt_mpipe_hw_enable_tx_irq(struct mango_mgmt_dev *dev,
				       u16 threshold)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 low_wm;

	if (!hw->config->tx_callback)
		return;

	threshold = clamp_t(u16, threshold, 1, MANGO_MGMT_MPIPE_QUEUE_SIZE);
	low_wm = MANGO_MGMT_MPIPE_QUEUE_SIZE - threshold + 1;

	atomic_set(&hw->tx_low_wm, (int)low_wm);
	mango_mgmt_mpipe_hw_set_tx_watermarks(dev, MANGO_MGMT_MPIPE_QUEUE_SIZE,
					      low_wm);
}

void mango_mgmt_mpipe_hw_enable_rx_irq(struct mango_mgmt_dev *dev,
				       u16 threshold)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	u32 high_wm;

	if (!hw->config->rx_callback)
		return;

	threshold = clamp_t(u16, threshold, 1, MANGO_MGMT_MPIPE_QUEUE_SIZE);
	high_wm = threshold - 1;

	atomic_set(&hw->rx_high_wm, (int)high_wm);
	mango_mgmt_mpipe_hw_set_rx_watermarks(dev, high_wm, 0);
}

void mango_mgmt_mpipe_hw_disable_tx_irq(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	atomic_set(&hw->tx_low_wm, 0);
	mango_mgmt_mpipe_hw_set_tx_watermarks(dev, MANGO_MGMT_MPIPE_QUEUE_SIZE,
					      0);
}

void mango_mgmt_mpipe_hw_disable_rx_irq(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	atomic_set(&hw->rx_high_wm, (int)MANGO_MGMT_MPIPE_QUEUE_SIZE);
	mango_mgmt_mpipe_hw_set_rx_watermarks(dev, MANGO_MGMT_MPIPE_QUEUE_SIZE,
					      0);
}

size_t mango_mgmt_mpipe_hw_tx_fill(struct mango_mgmt_dev *dev)
{
	return MANGO_MGMT_MPIPE_QUEUE_SIZE -
	       mango_mgmt_mpipe_hw_tx_available(dev);
}

size_t mango_mgmt_mpipe_hw_rx_fill(struct mango_mgmt_dev *dev)
{
	return mango_mgmt_mpipe_hw_rx_available(dev);
}

long mango_mgmt_mpipe_hw_irq_count(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	return hw ? atomic_long_read(&hw->irq_count) : 0;
}

long mango_mgmt_mpipe_hw_tx_irq_count(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	return hw ? atomic_long_read(&hw->tx_irq_count) : 0;
}

long mango_mgmt_mpipe_hw_rx_irq_count(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	return hw ? atomic_long_read(&hw->rx_irq_count) : 0;
}

static const struct mango_mgmt_mpipe_hw_config
	mango_mgmt_mpipe_hw_default_config = {
		.tx_callback = NULL,
		.rx_callback = NULL,
	};

static int mpipe_hw_poll_thread(void *data)
{
	struct mango_mgmt_dev *dev = data;

	while (!kthread_should_stop()) {
		mango_compat_usleep_range_idle(100, 200);
		mango_mgmt_mpipe_hw_irq_handler(dev);
	}
	return 0;
}

int mango_mgmt_mpipe_hw_init(struct mango_mgmt_dev *dev,
			     const struct mango_mgmt_mpipe_hw_config *config)
{
	struct mango_mgmt_mpipe_hw_device *hw =
		kzalloc(sizeof(*hw), GFP_KERNEL);

	if (!hw)
		return -ENOMEM;

	hw->config = config ?: &mango_mgmt_mpipe_hw_default_config;

	hw->regs = mango_mgmt_transport_is_soc_device(dev)
			   ? &mango_mgmt_mpipe_hw_regs_soc
			   : &mango_mgmt_mpipe_hw_regs_host;

	atomic_set(&hw->tx_low_wm, 0);
	atomic_set(&hw->rx_high_wm, (int)MANGO_MGMT_MPIPE_QUEUE_SIZE);

	dev->mgmt.hw = hw;

#ifdef DEBUG_MANGO_MGMT_MPIPE
	hw->trace.TX.buf = (u32 *)__get_free_page(GFP_KERNEL | __GFP_ZERO);
	hw->trace.RX.buf = (u32 *)__get_free_page(GFP_KERNEL | __GFP_ZERO);
	if (!hw->trace.TX.buf || !hw->trace.RX.buf)
		dev_warn(dev->dev,
			 "MPIPE trace alloc failed, tracing disabled\n");
#endif

	return 0;
}

void mango_mgmt_mpipe_hw_exit(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	if (!hw)
		return;

	mango_mgmt_mpipe_hw_disable_tx_irq(dev);
	mango_mgmt_mpipe_hw_disable_rx_irq(dev);

#ifdef DEBUG_MANGO_MGMT_MPIPE
	mpipe_hw_trace_dump(dev, hw, TX);
	mpipe_hw_trace_dump(dev, hw, RX);

	free_page((unsigned long)hw->trace.TX.buf);
	free_page((unsigned long)hw->trace.RX.buf);
#endif

	kfree(hw);
	dev->mgmt.hw = NULL;
}

int mango_mgmt_mpipe_hw_poll_start(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;
	struct task_struct *thread;
	int node = dev_to_node(dev->dev);

	thread = kthread_run(mpipe_hw_poll_thread, dev, "mango_mpipe_poll");
	if (IS_ERR(thread)) {
		dev_err(dev->dev, "MPIPE poll thread failed: %ld\n",
			PTR_ERR(thread));
		return PTR_ERR(thread);
	}

	if (node >= 0)
		set_cpus_allowed_ptr(thread, cpumask_of_node(node));
	hw->poll_thread = thread;
	return 0;
}

void mango_mgmt_mpipe_hw_poll_stop(struct mango_mgmt_dev *dev)
{
	struct mango_mgmt_mpipe_hw_device *hw = dev->mgmt.hw;

	if (!hw->poll_thread)
		return;

	kthread_stop(hw->poll_thread);
	hw->poll_thread = NULL;
}
