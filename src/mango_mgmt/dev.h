// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_DEV_H_
#define _MANGO_MGMT_DEV_H_

#include <linux/device.h>
#include <linux/cdev.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/workqueue.h>

#define MANGO_MGMT_NAME "mango_mgmt"

struct mango_mgmt_transport;
struct mango_mgmt_monitor;
struct mango_mgmt_regmap;
struct pf_dev_struct;
struct mango_mgmt_ethport_set;
struct mango_mgmt_mpipe_hw_device;
struct mango_mgmt_cdev;
struct mango_mgmt_virtio_dev;
struct net_device;

enum mango_mgmt_side {
	MGMT_SIDE_HOST = 0,
	MGMT_SIDE_SOC,
};

enum mango_mgmt_smi_link {
	MGMT_SMI_NONE = 0,
	MGMT_SMI_GCQ,
};

enum mango_mgmt_irq_mode {
	MANGO_MGMT_IRQ_MODE_NONE = 0,
	MANGO_MGMT_IRQ_MODE_MSIX,
	MANGO_MGMT_IRQ_MODE_LEGACY,
	MANGO_MGMT_IRQ_MODE_POLLING,
};

struct mango_mgmt_desc {
	const struct mango_mgmt_regmap *regmap;
	enum mango_mgmt_side side;
	enum mango_mgmt_smi_link smi;
	enum mango_mgmt_irq_mode irq_mode;
	const char *role;
	u8 msix_tx_vec;
	u8 msix_rx_vec;
};

extern int mango_mgmt_irq_mode;
extern unsigned short mango_mgmt_rpc_port;
extern unsigned short mango_mgmt_term_port;

struct mango_mgmt_ident {
	u32 version;
	u32 configuration;
};

struct mango_mgmt_service {
	struct mango_mgmt_cdev *cdev;
	int devid;
	atomic_t ready;

	struct mango_mgmt_mpipe_hw_device *hw;
	struct net_device *netdev;
	struct mango_mgmt_virtio_dev *term;
};

struct mango_mgmt_dev {
	struct device *dev;
	const struct mango_mgmt_desc *desc;

	struct mango_mgmt_ident ident;

	struct mango_mgmt_transport *transport;
	struct mango_mgmt_monitor *monitor;

	struct mango_mgmt_service mgmt;
	struct pf_dev_struct __rcu *smi;
	struct mutex smi_lock;
	struct delayed_work smi_work;
	unsigned long smi_since;
	bool smi_stop;
	struct mango_mgmt_ethport_set *ethports;
};

struct mango_mgmt_dev *mango_mgmt_dev_alloc(struct device *,
					    struct mango_mgmt_transport *,
					    const struct mango_mgmt_desc *);
void mango_mgmt_dev_free(struct mango_mgmt_dev *);

bool mango_mgmt_dev_has_mpipe(struct mango_mgmt_dev *);

struct mango_mgmt_dev *mango_mgmt_dev_by_addr(const char *hw_addr);

#endif
