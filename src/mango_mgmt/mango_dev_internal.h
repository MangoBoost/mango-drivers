/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */
#ifndef MANGO_DEV_INTERNAL_H
#define MANGO_DEV_INTERNAL_H

#include <linux/device.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include "mango_dev.h"

#define MANGO_DEV_BDF_LEN 16
#define MANGO_DEV_ID_LEN 32
#define MANGO_DEV_RECOVER_RETRY_MS (5000)
#define MANGO_DEV_THERMAL_REASON_LEN 96

struct mango_dev_health;

enum mango_dev_thermal_state {
	MANGO_DEV_THERMAL_NONE = 0,
	MANGO_DEV_THERMAL_REQUESTED,
	MANGO_DEV_THERMAL_REMOVED,
};

enum mango_dev_xport {
	MANGO_DEV_XPORT_PCI = 0,
	MANGO_DEV_XPORT_MMIO,
};

struct mango_dev_func {
	struct list_head node;
	char role[8];
	char id[MANGO_DEV_ID_LEN];
	struct pci_dev *bridge;
	u8 sec_bus;
	bool present;
};

struct mango_dev {
	struct list_head node;
	enum mango_dev_xport xport;
	u32 hw_id;
	u16 domain;
	struct list_head funcs;
	struct device *dev;
	struct mutex reset_lock;
	struct mutex fence_lock;
	bool reset_in_flight;
	unsigned int reset_fences;
	struct mango_dev_health *health;
	struct delayed_work thermal_work;
	spinlock_t thermal_lock;
	enum mango_dev_thermal_state thermal_state;
	bool thermal_deferred;
	char thermal_reason[MANGO_DEV_THERMAL_REASON_LEN];
};

extern struct mutex mango_dev_lock;

int mango_dev_reset_remove(struct mango_dev *hw, bool rescan);
struct mango_dev *mango_dev_find_slot(u16 domain, u8 bus);
int mango_dev_reset_claim(struct mango_dev *hw);
void mango_dev_reset_unclaim(struct mango_dev *hw);

int mango_dev_health_init(void);
void mango_dev_health_exit(void);
void mango_dev_health_create(struct mango_dev *hw);
void mango_dev_health_destroy(struct mango_dev *hw);
void mango_dev_health_stop(struct mango_dev *hw);
void mango_dev_health_cancel(struct mango_dev *hw);
void mango_dev_budget_clear(struct mango_dev *hw);
void mango_dev_fault_evicted(struct mango_dev *hw);
void mango_dev_fault_settle_evicted(struct mango_dev *hw);
void mango_dev_health_sync(struct mango_dev *hw);
void mango_dev_health_note(struct mango_dev *hw, const char *reason,
			   const char *source);

static inline u8 mango_dev_primary_bus(const struct mango_dev *hw)
{
	return (hw->hw_id >> 8) & 0xff;
}

#endif
