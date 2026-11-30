/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_GATE_H
#define SMI_GATE_H

#include <linux/bitmap.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>

struct inode;
struct pf_dev_struct;

#define SMI_CTX_CNT (256)

struct smi_gate {
	spinlock_t lock;
	bool closed;
	u32 inflight;
	u32 protect;
	wait_queue_head_t wq;
	struct list_head files;
	DECLARE_BITMAP(ctx_map, SMI_CTX_CNT);
};

struct smi_file {
	struct kref ref;
	struct pf_dev_struct __rcu *pf_dev;
	struct list_head node;
	struct mutex lock;
	u8 ctx;
};

void smi_gate_init(struct smi_gate *gate);

int smi_gate_enter(struct pf_dev_struct *pf_dev, bool protect);
void smi_gate_exit(struct pf_dev_struct *pf_dev, bool protect);

int smi_gate_lock_protected(struct pf_dev_struct *pf_dev, struct mutex *lock);
void smi_gate_unlock_protected(struct pf_dev_struct *pf_dev,
			       struct mutex *lock);

int smi_gate_try_shut(struct pf_dev_struct *pf_dev);

void smi_gate_shut(struct pf_dev_struct *pf_dev);
void smi_gate_end_contexts(struct pf_dev_struct *pf_dev);
bool smi_gate_wait_protected(struct pf_dev_struct *pf_dev, unsigned int ms);
void smi_gate_drop_files(struct pf_dev_struct *pf_dev);
void smi_gate_drain(struct pf_dev_struct *pf_dev);

struct smi_file *smi_file_open(struct inode *inode);
struct pf_dev_struct *smi_file_enter(struct smi_file *file, bool protect);
void smi_file_release(struct smi_file *file);

int smi_file_ctx_locked(struct smi_file *file, struct pf_dev_struct *pf_dev,
			u8 *ctx);

#endif
