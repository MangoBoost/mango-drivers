// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_DEV_H_
#define _MANGO_CORE_DEV_H_

#include "export.h"
#include "transport.h"
#include "monitor.h"

#define MAX_IRQ_VECS (64)

struct mango_core_dev *mango_core_dev_alloc(struct device *,
					    struct mango_core_transport *);
int mango_core_dev_init(struct mango_core_dev *);
void mango_core_dev_free(struct mango_core_dev *);
#if defined(CONFIG_PCI_IOV)
int mango_core_dev_sriov_enable(struct mango_core_dev *, int);
#endif
int mango_core_dev_reset(struct mango_core_dev *);
void mango_core_dev_reset_prepare(struct mango_core_dev *);
void mango_core_dev_reset_done(struct mango_core_dev *);
int mango_core_reset_hw(struct mango_core_dev *, enum mango_aux_type);

bool mango_core_monitor_is_open(struct mango_core_dev *);

void mango_core_latch_failure_pcie(struct mango_core_dev *, u32 aer_status,
				   const char *summary);

int mango_res_register(void);
void mango_res_unregister(void);

void mango_core_caution_registry_destroy(void);

irqreturn_t mango_core_intr_handler(int, void *);

long mango_core_common_ioctl(struct mango_core_dev *, struct file *,
			     unsigned int, unsigned long);
void mango_core_dev_release_irqs(struct mango_core_dev *, struct file *);

void mango_core_dev_hw_id_write(struct mango_core_dev *, u32);
u32 mango_core_dev_hw_id_read(struct mango_core_dev *);

int mango_core_dev_shell_regmap_format_name(struct mango_core_dev *core,
					    char *buf, size_t len);
u32 mango_core_dev_shell_version(struct mango_core_dev *core);

bool mango_core_dev_shell_needs_mgmt(struct mango_core_dev *core);

int mango_core_slot_reset_own(struct mango_core_dev *core,
			      enum mango_aux_type type);

int mango_core_dev_shell_way_id_read(struct mango_core_dev *core, u32 *val);
void mango_core_dev_shell_forget_mgmt_addr(struct mango_core_dev *core);

#endif
