// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_EXPORT_H_
#define _MANGO_CORE_EXPORT_H_

#include <linux/auxiliary_bus.h>
#include <linux/platform_device.h>
#include <linux/pci.h>
#include <linux/cdev.h>
#include <linux/sched.h>

#ifndef CONFIG_AUXILIARY_BUS
#error "mango_core needs CONFIG_AUXILIARY_BUS"
#endif

#define MANGO_CORE_NAME "mango_core"

#define MANGO_DMA_ST_MODE (0x1)
#define MANGO_DMA_MM_MODE (0x2)
#define MANGO_DMA_PFETCH_ENABLE (0x4)
#define MANGO_DMA_PFETCH_BYPASS (0x8)
#define MANGO_DMA_DESC_BYPASS (0x10)
#define MANGO_DMA_C2H (DMA_FROM_DEVICE)
#define MANGO_DMA_H2C (DMA_TO_DEVICE)

#define MANGO_DMA_ADDR_BITS 48

#define ASSERT_CONCAT_(a, b) a##b
#define ASSERT_CONCAT(a, b) ASSERT_CONCAT_(a, b)
#define CT_ASSERT(e)                                                           \
	enum { ASSERT_CONCAT(assert_line_, __LINE__) = 1 / (!!(e)) }

#define MANGO_PCIE_BAR0 (0)
#define MANGO_PCIE_BAR2 (2)
#define MANGO_PCIE_BAR4 (4)

#define MANGO_MMAP_OFFSET_TO_TYPE(offset)                                      \
	(((offset) >> MANGO_MMAP_TYPE_OFFSET) & MANGO_MMAP_TYPE_MASK)

#define MANGO_VERSION(M, m, p) (((M) << 16) | ((m) << 8) | (p))
#define MANGO_VERSION_MAJOR(v) (((v) >> 16) & 0xFF)
#define MANGO_VERSION_MINOR(v) (((v) >> 8) & 0xFF)
#define MANGO_VERSION_PATCH(v) ((v)&0xFF)

enum mango_core_type {
	MANGO_CORE_TYPE_PF = 0,
};

enum mango_device_type {
	MANGO_DEVICE_UNKNOWN = 0,
	MANGO_DEVICE_BNIC,
};

enum mango_aux_cmd {
	MANGO_AUX_CMD_NONE = 0,
	MANGO_AUX_CMD_RESET,
	MANGO_AUX_CMD_SRIOV,
	MANGO_AUX_CMD_FATAL,
};

enum mango_aux_type {
	MANGO_AUX_NET = 0,
	MANGO_AUX_MAX,
};

struct mango_core_transport;
struct mango_core_monitor;
struct mango_res;

struct mango_core_dev {
	enum mango_core_type type;

	struct device *dev;

	struct mango_core_transport *transport;
	struct mango_core_monitor *monitor;

	u32 shell_version;

	bool verbose;

	bool dead;
	bool dma_fenced;

	int num_irq;
	int dev_idx;
};

#define MANGO_AUX_IDX_SELF 0

struct mango_aux_dev {
	struct auxiliary_device adev;
	struct mango_core_dev *core;
	int aux_id;
	uint16_t adev_idx;
	bool detaching;
	void *dev;
	int (*cmd_handler)(struct mango_aux_dev *, enum mango_aux_cmd, void *);
	int (*mmap_handler)(struct mango_aux_dev *, struct vm_area_struct *vma);

	struct mango_res *res_pool;
};

enum mango_fail_source {
	MANGO_FAIL_FROM_QDMA,
	MANGO_FAIL_FROM_PCIE,
	MANGO_FAIL_FROM_AUX,
	MANGO_FAIL_FROM_THERMAL,
};

struct mango_core_failure {
	enum mango_fail_source source;
	enum mango_aux_type src_aux;
	u64 code;
	const char *summary;
};

static inline bool mango_core_failed(struct mango_core_dev *core)
{
	return !core || unlikely(READ_ONCE(core->dead));
}

bool mango_core_resetting(struct mango_core_dev *);

int mango_core_get_failure(struct mango_core_dev *,
			   struct mango_core_failure *);
void mango_core_report_failure(struct mango_core_dev *,
			       enum mango_aux_type src_aux, u64 code,
			       const char *reason);
int mango_core_request_reset(struct mango_core_dev *);
int mango_core_fence_dma(struct mango_core_dev *);

int mango_core_caution_raise(const char *reason);
void mango_core_caution_release(int cookie);
bool mango_core_caution(void);

bool mango_core_use_pcie(struct mango_core_dev *);

void mango_core_set_intr_handler(struct mango_core_dev *, int, irq_handler_t,
				 void *);
void mango_core_unregister_intr_handler(struct mango_core_dev *, int,
					irq_handler_t, void *);

bool mango_aux_dev_supported(struct mango_core_dev *, int);

#define MAX_PCIE_BAR (6)

void mango_core_bar_dump(struct mango_core_dev *, u32, u64, u32);

u64 mango_core_bar_addr(struct mango_core_dev *, u32);
size_t mango_core_bar_size(struct mango_core_dev *, u32);
void *mango_core_bar_data(struct mango_core_dev *, u32);

void mango_core_bar_write16(struct mango_core_dev *, u32, u64, u16);
u16 mango_core_bar_read16(struct mango_core_dev *, u32, u64);

void mango_core_bar_write32(struct mango_core_dev *, u32, u64, u32);
u32 mango_core_bar_read32(struct mango_core_dev *, u32, u64);

void mango_core_bar_write64(struct mango_core_dev *, u32, u64, u64);
u64 mango_core_bar_read64(struct mango_core_dev *, u32, u64);

int mango_core_enable_dma(struct mango_core_dev *, enum dma_data_direction, int,
			  unsigned long);
void mango_core_disable_dma(struct mango_core_dev *, enum dma_data_direction,
			    int);

struct mango_aux_dev *mango_core_aux_get(struct mango_core_dev *,
					 enum mango_aux_type);

struct devlink;
struct devlink *mango_core_get_devlink(struct mango_core_dev *);

struct dentry;
struct dentry *mango_core_debugfs_get_dev_root(struct mango_core_dev *);

bool mango_core_get_mac_addr(struct mango_core_dev *, const u8 **);
bool mango_core_get_serial_number(struct mango_core_dev *, const char **);
u32 mango_core_get_hw_port(struct mango_core_dev *);
u32 mango_core_get_func_id(struct mango_core_dev *);
enum mango_device_type mango_core_get_device_type(struct mango_core_dev *);
const char *mango_core_get_mgmt_addr(struct mango_core_dev *);
bool mango_core_match_card(struct mango_core_dev *, struct pci_dev *);
int mango_core_get_irq(struct mango_core_dev *, int);

int mango_core_reset_hw(struct mango_core_dev *, enum mango_aux_type);

typedef bool (*mango_hugetlb_walk_cb)(void *, unsigned long, phys_addr_t,
				      struct page *);

struct mango_hugetlb_walk {
	struct device *dev;
	mango_hugetlb_walk_cb cb;
	void *cb_data;
};

void mango_hugetlb_traverse(struct mango_hugetlb_walk *, struct task_struct *);

#define mango_auxiliary_driver_register(aux)                                   \
	__auxiliary_driver_register(aux, THIS_MODULE, "mango_aux")

#define mango_auxiliary_driver(aux_drv)                                        \
	module_driver(aux_drv, mango_auxiliary_driver_register,                \
		      auxiliary_driver_unregister)

#endif
