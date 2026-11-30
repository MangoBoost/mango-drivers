// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_TOP_H
#define SMI_TOP_H

#include <asm/barrier.h>
#include <linux/atomic.h>
#include <linux/bits.h>
#include <linux/cdev.h>
#include <linux/compiler.h>
#include <linux/errno.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/semaphore.h>

#include "contract/smi/smi_abi.h"

#include "backend/transport/fal/fw_if.h"
#include "core/smi_gate.h"
#include "smi.h"
#include "smi_cmd_abort.h"
#include "smi_facts.h"
#include "smi_resource.h"

struct attribute_group;
struct smc_control_ctx;
struct smi_alarm;
struct smi_face_ops;
struct smi_frontend_ops;
struct smi_repo;

#define DEV_NAME_SIZE 50

struct smi_cdev_struct {
	char dev_name[DEV_NAME_SIZE];
	unsigned count;
	dev_t cdev_num;
	struct cdev *cdev;
	struct device *device;
	umode_t mode;
	bool listed;
};

struct smi_frontend {
	const struct smi_frontend_ops *ops;
	void *priv;
	struct device *hwmon;
	const struct smi_face_ops *face;
	void *face_priv;
};

enum pf_dev_state {
	PF_DEV_STATE_INIT = 0,
	PF_DEV_STATE_READY,
	PF_DEV_STATE_MISSING_INFO,
	PF_DEV_STATE_NO_SMC,
	PF_DEV_STATE_INIT_ERROR,
	PF_DEV_STATE_SHUTDOWN
};

#define SMI_PF_SERVING_STATES                                                  \
	(BIT(PF_DEV_STATE_READY) | BIT(PF_DEV_STATE_MISSING_INFO))

enum pf_dev_cache_type {
	PF_DEV_CACHE_INODE,
	PF_DEV_CACHE_DEV,
};

struct smi_reset_fence_ops {
	void *(*begin)(struct device *dev);
	void (*end)(void *fence);
};

struct pf_dev_struct {
	enum pf_dev_state state;
	struct smc_control_ctx *smc_ctx;
	const struct smi_reset_fence_ops *fence_ops;
	bool (*reattach)(struct device *dev);
	bool reattach_requested;
	struct mutex reattach_lock;
	uint16_t sensor_refresh;
	uint8_t num_sensor_repos;
	struct smi_repo *sensor_repos;
	struct mutex sensor_lock;
	struct smi_cdev_struct cdev;
	struct smi_gate gate;
	char slot_name[BDF_STR_LEN];
	struct smi_frontend frontend;
	struct smi_smc_facts facts;
	struct smi_alarm *alarm;
	struct list_head node;
	bool enabled;
	struct kref refcount;
	struct semaphore remove_sema;
	struct device *dev;
	void *devres_group;
	atomic64_t cmd_aborted[SMI_CMD_ABORT_MAX];
	struct mutex eeprom_lock;
	struct mutex flash_lock;
};

static inline void *smi_reset_fence(struct pf_dev_struct *pf_dev)
{
	return pf_dev->fence_ops ? pf_dev->fence_ops->begin(pf_dev->dev) : NULL;
}

static inline void smi_reset_unfence(struct pf_dev_struct *pf_dev, void *fence)
{
	if (pf_dev->fence_ops)
		pf_dev->fence_ops->end(fence);
}

static inline int smi_pf_dev_refusal(const struct pf_dev_struct *pf_dev)
{
	switch (pf_dev ? READ_ONCE(pf_dev->state) : PF_DEV_STATE_READY) {
	case PF_DEV_STATE_NO_SMC:
		return -ENODEV;
	case PF_DEV_STATE_SHUTDOWN:
		return -ECANCELED;
	default:
		return 0;
	}
}

static inline bool smi_pf_dev_ready(struct pf_dev_struct *pf_dev)
{
	return pf_dev && smp_load_acquire(&pf_dev->enabled) &&
	       (BIT(READ_ONCE(pf_dev->state)) & SMI_PF_SERVING_STATES);
}

static inline bool smi_pf_dev_answers(struct pf_dev_struct *pf_dev)
{
	return pf_dev && smp_load_acquire(&pf_dev->enabled) &&
	       !smi_pf_dev_refusal(pf_dev);
}

bool smi_pf_dev_v2(const struct pf_dev_struct *pf_dev);

struct smi_init_data {
	struct smi_cmd_resource_view *msg_view;
	FW_IF_TYPE transport_type;
	const struct smi_reset_fence_ops *fence_ops;
	bool (*reattach)(struct device *dev);
	uint8_t attach_reason;
};

struct pf_dev_struct *get_pf_dev_entry(void *cache,
				       enum pf_dev_cache_type cache_type);

struct smi_addr {
	bool mmio;
	unsigned int dom, bus, slot, func;
};
int smi_addr_parse(const char *hw_addr, struct smi_addr *addr);
bool smi_addr_holds(const struct smi_addr *addr, struct device *dev);

struct pf_dev_struct *smi_pf_dev_of_addr(const char *hw_addr);

struct pf_dev_struct *smi_pf_dev_get(struct pf_dev_struct *pf_dev);

void smi_pf_dev_for_each(void (*fn)(struct pf_dev_struct *pf_dev, void *arg),
			 void *arg);

void put_pf_dev_entry(struct pf_dev_struct *pf_dev);

struct pf_dev_struct *smi_device_init(struct device *dev,
				      struct smi_init_data *init_data);
struct pf_dev_struct *smi_device_init_unserved(struct device *dev);

void smi_device_close(struct pf_dev_struct *pf_dev);

void smi_device_remove(struct pf_dev_struct *pf_dev);

struct pf_dev_struct *smi_pf_dev_of(struct device *dev);

extern const struct attribute_group smi_driver_group;

int smi_pf_dev_locate(struct pf_dev_struct *pf_dev, uint16_t seconds);

void smi_device_quiesce(struct pf_dev_struct *pf_dev);

void smi_device_announce(struct pf_dev_struct *pf_dev);

void smi_device_hold_reattach(struct pf_dev_struct *pf_dev);

#endif
