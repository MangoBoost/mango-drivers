/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */
#ifndef _MANGO_RES_H_
#define _MANGO_RES_H_

#include <linux/types.h>
#include <linux/module.h>
#include "export.h"

struct mango_aux_dev;
struct seq_file;
struct vm_area_struct;

struct mango_res;

enum mango_res_state {
	MANGO_RES_LIVE,
	MANGO_RES_QUIESCED,
	MANGO_RES_ABANDONED,
	MANGO_RES_QUARANTINED,
	MANGO_RES_DEAD,
};
enum mango_res_state mango_res_state(struct mango_res *r);

struct mango_res_ops {
	void (*quiesce)(void *ptr);
	void (*abandon)(void *ptr);
	void (*release)(void *ptr);
	void (*revoke)(void *ptr);
	void (*dump)(void *ptr, struct seq_file *m);
};

struct mango_res *mango_res_get(struct mango_res *r);
void mango_res_put(struct mango_res *r);

struct mango_res *mango_core_res_pool(struct mango_aux_dev *owner);

struct mango_res *mango_res_subpool(struct mango_res *parent,
				    const char *owner_name);

#define MANGO_RES_F_DMA (1u << 0)
#define MANGO_RES_F_USER_MAP (1u << 1)
#define MANGO_RES_F_USER_OWNED (1u << 2)

struct mango_res *__mango_res_track(struct mango_res *pool, const char *type,
				    unsigned long flags, void *ptr,
				    const struct mango_res_ops *ops,
				    const char *name, struct module *owner);
#define mango_res_track(pool, type, flags, ptr, ops, name)                     \
	__mango_res_track(pool, type, flags, ptr, ops, name, THIS_MODULE)

struct mango_res *__mango_res_track_ptr(struct mango_res *pool,
					const char *type, unsigned long flags,
					void *ptr, void (*release)(void *),
					const char *name, struct module *owner);
#define mango_res_track_ptr(pool, type, flags, ptr, release, name)             \
	__mango_res_track_ptr(pool, type, flags, ptr, release, name,           \
			      THIS_MODULE)

enum mango_res_reclaim_mode {
	MANGO_RECLAIM_ORDERLY,
	MANGO_RECLAIM_FORCED,
};
void mango_res_reclaim(struct mango_res *pool,
		       enum mango_res_reclaim_mode mode);

void mango_res_free(struct mango_res *r);

void mango_res_mark_dma_unsafe(struct mango_res *pool);
bool mango_res_pool_dma_unsafe(struct mango_res *pool);

struct mango_res *__mango_res_dma_quarantine_ptr(struct mango_res *pool,
						 void *ptr,
						 void (*release)(void *),
						 const char *name,
						 struct module *owner);
#define mango_res_dma_quarantine_ptr(pool, ptr, release, name)                 \
	__mango_res_dma_quarantine_ptr(pool, ptr, release, name, THIS_MODULE)

struct mango_res *
__mango_res_dma_quarantine_core_ptr(struct mango_core_dev *core, void *ptr,
				    void (*release)(void *), const char *name,
				    struct module *owner);
#define mango_res_dma_quarantine_core_ptr(core, ptr, release, name)            \
	__mango_res_dma_quarantine_core_ptr(core, ptr, release, name,          \
					    THIS_MODULE)

void mango_res_dma_release_quarantine(struct mango_core_dev *core);

void mango_res_dma_release_quarantine_bus(u16 domain, u8 bus,
					  u64 park_seq_limit);

void mango_res_quarantine_drain_core(struct mango_core_dev *core);
bool mango_res_quarantine_core_pending(struct mango_core_dev *core);
void mango_res_retire_core(struct mango_core_dev *core);
u64 mango_res_park_seq_now(void);

void mango_res_revoke_user_maps(struct mango_res *pool);

int mango_res_user_mmap_attach(struct mango_res *pool,
			       struct vm_area_struct *vma, const char *name);

void mango_res_dump(struct mango_res *pool, struct seq_file *m);

#endif
