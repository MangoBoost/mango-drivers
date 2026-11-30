// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/err.h>
#include <linux/errno.h>
#include <linux/jiffies.h>
#include <linux/slab.h>

#include "smi_gate.h"
#include "smi_log.h"
#include "smi_rpc.h"
#include "smi_top.h"

static DEFINE_MUTEX(smi_files_lock);

void smi_gate_init(struct smi_gate *gate)
{
	spin_lock_init(&gate->lock);
	init_waitqueue_head(&gate->wq);
	INIT_LIST_HEAD(&gate->files);
	bitmap_zero(gate->ctx_map, SMI_CTX_CNT);
}

int smi_gate_enter(struct pf_dev_struct *pf_dev, bool protect)
{
	int ret = 0;

	spin_lock(&pf_dev->gate.lock);
	if (pf_dev->gate.closed) {
		ret = -ENODEV;
	} else {
		pf_dev->gate.inflight++;
		pf_dev->gate.protect += protect;
	}
	spin_unlock(&pf_dev->gate.lock);
	return ret;
}

void smi_gate_exit(struct pf_dev_struct *pf_dev, bool protect)
{
	spin_lock(&pf_dev->gate.lock);
	pf_dev->gate.inflight--;
	pf_dev->gate.protect -= protect;
	wake_up_all(&pf_dev->gate.wq);
	spin_unlock(&pf_dev->gate.lock);
}

static bool smi_gate_closed(struct pf_dev_struct *pf_dev)
{
	bool closed;

	spin_lock(&pf_dev->gate.lock);
	closed = pf_dev->gate.closed;
	spin_unlock(&pf_dev->gate.lock);
	return closed;
}

static bool smi_gate_quiet(struct pf_dev_struct *pf_dev, bool protect)
{
	bool quiet;

	spin_lock(&pf_dev->gate.lock);
	quiet = protect ? !pf_dev->gate.protect : !pf_dev->gate.inflight;
	spin_unlock(&pf_dev->gate.lock);
	return quiet;
}

int smi_gate_lock_protected(struct pf_dev_struct *pf_dev, struct mutex *lock)
{
	int ret = smi_gate_enter(pf_dev, true);

	if (ret)
		return ret;
	if (mutex_lock_interruptible(lock)) {
		smi_gate_exit(pf_dev, true);
		return -EINTR;
	}
	return 0;
}

void smi_gate_unlock_protected(struct pf_dev_struct *pf_dev, struct mutex *lock)
{
	mutex_unlock(lock);
	smi_gate_exit(pf_dev, true);
}

int smi_gate_try_shut(struct pf_dev_struct *pf_dev)
{
	int ret = 0;

	if (!pf_dev)
		return 0;
	spin_lock(&pf_dev->gate.lock);
	if (pf_dev->gate.protect)
		ret = -EBUSY;
	else
		pf_dev->gate.closed = true;
	spin_unlock(&pf_dev->gate.lock);
	return ret;
}

void smi_gate_shut(struct pf_dev_struct *pf_dev)
{
	spin_lock(&pf_dev->gate.lock);
	pf_dev->gate.closed = true;
	spin_unlock(&pf_dev->gate.lock);
}

bool smi_gate_wait_protected(struct pf_dev_struct *pf_dev, unsigned int ms)
{
	return wait_event_timeout(pf_dev->gate.wq, smi_gate_quiet(pf_dev, true),
				  msecs_to_jiffies(ms)) > 0;
}

void smi_gate_drain(struct pf_dev_struct *pf_dev)
{
	wait_event(pf_dev->gate.wq, smi_gate_quiet(pf_dev, false));
}

struct smi_file *smi_file_open(struct inode *inode)
{
	struct pf_dev_struct *pf_dev =
		get_pf_dev_entry(inode, PF_DEV_CACHE_INODE);
	struct smi_file *file;
	int ret = -ENODEV;

	if (!pf_dev)
		return ERR_PTR(-ENODEV);
	file = kzalloc(sizeof(*file), GFP_KERNEL);
	if (!file) {
		put_pf_dev_entry(pf_dev);
		return ERR_PTR(-ENOMEM);
	}
	kref_init(&file->ref);
	mutex_init(&file->lock);

	mutex_lock(&smi_files_lock);
	spin_lock(&pf_dev->gate.lock);
	if (!pf_dev->gate.closed) {
		kref_get(&file->ref);
		list_add(&file->node, &pf_dev->gate.files);
		rcu_assign_pointer(file->pf_dev, pf_dev);
		ret = 0;
	}
	spin_unlock(&pf_dev->gate.lock);
	mutex_unlock(&smi_files_lock);
	put_pf_dev_entry(pf_dev);

	if (ret) {
		mutex_destroy(&file->lock);
		kfree(file);
		return ERR_PTR(ret);
	}
	return file;
}

static void smi_file_free(struct kref *ref)
{
	struct smi_file *file = container_of(ref, struct smi_file, ref);

	mutex_destroy(&file->lock);
	kfree(file);
}

static void smi_file_unlist_locked(struct smi_file *file)
{
	if (rcu_access_pointer(file->pf_dev)) {
		list_del_init(&file->node);
		RCU_INIT_POINTER(file->pf_dev, NULL);
		kref_put(&file->ref, smi_file_free);
	}
}

struct pf_dev_struct *smi_file_enter(struct smi_file *file, bool protect)
{
	struct pf_dev_struct *pf_dev;

	rcu_read_lock();
	pf_dev = rcu_dereference(file->pf_dev);
	if (pf_dev && smi_gate_enter(pf_dev, protect))
		pf_dev = NULL;
	rcu_read_unlock();
	return pf_dev;
}

int smi_file_ctx_locked(struct smi_file *file, struct pf_dev_struct *pf_dev,
			u8 *ctx)
{
	struct smi_gate *gate = &pf_dev->gate;
	unsigned long id;
	int ret = 0;

	lockdep_assert_held(&file->lock);
	spin_lock(&gate->lock);
	if (gate->closed) {
		ret = -ENODEV;
	} else if (!file->ctx) {
		id = find_next_zero_bit(gate->ctx_map, SMI_CTX_CNT, 1);
		if (id < SMI_CTX_CNT) {
			__set_bit(id, gate->ctx_map);
			file->ctx = (u8)id;
		} else {
			ret = -EBUSY;
		}
	}
	spin_unlock(&gate->lock);
	if (!ret)
		*ctx = file->ctx;
	return ret;
}

static bool smi_file_ctx_held(struct smi_file *file)
{
	bool held;

	mutex_lock(&file->lock);
	held = file->ctx;
	mutex_unlock(&file->lock);
	return held;
}

static bool smi_file_ctx_end(struct smi_file *file,
			     struct pf_dev_struct *pf_dev, bool closing)
{
	struct smi_verb_req req = { .opcode = SMI_V2_OPCODE_RELEASE,
				    .name = "release",
				    .refusal_is_answer = true };
	struct smi_verb_ans ans = { 0 };
	bool ended = true;
	int ret;

	mutex_lock(&file->lock);
	if (!closing && smi_gate_closed(pf_dev)) {
		ended = !file->ctx;
	} else if (file->ctx) {
		req.ctx = file->ctx;
		ret = smi_verb_run(pf_dev, &req, &ans);
		SMI_DEV_INFO(pf_dev->dev, "context %u released at %s -> %d",
			     file->ctx,
			     closing ? "the session's close"
				     : "its file's close",
			     ret);
		if (!ret || closing) {
			spin_lock(&pf_dev->gate.lock);
			__clear_bit(file->ctx, pf_dev->gate.ctx_map);
			spin_unlock(&pf_dev->gate.lock);
		}
		file->ctx = 0;
	}
	mutex_unlock(&file->lock);
	return ended;
}

void smi_file_release(struct smi_file *file)
{
	struct pf_dev_struct *pf_dev = smi_file_enter(file, false);
	bool kept;

	if (pf_dev) {
		kept = !smi_file_ctx_end(file, pf_dev, false);
		smi_gate_exit(pf_dev, false);
	} else {
		kept = smi_file_ctx_held(file);
	}
	if (!kept) {
		mutex_lock(&smi_files_lock);
		smi_file_unlist_locked(file);
		mutex_unlock(&smi_files_lock);
	}
	kref_put(&file->ref, smi_file_free);
}

void smi_gate_end_contexts(struct pf_dev_struct *pf_dev)
{
	struct smi_file *file, *next;

	mutex_lock(&smi_files_lock);
	file = list_first_entry_or_null(&pf_dev->gate.files, struct smi_file,
					node);
	while (file) {
		kref_get(&file->ref);
		mutex_unlock(&smi_files_lock);
		smi_file_ctx_end(file, pf_dev, true);
		mutex_lock(&smi_files_lock);
		if (list_empty(&file->node))
			next = list_first_entry_or_null(&pf_dev->gate.files,
							struct smi_file, node);
		else if (list_is_last(&file->node, &pf_dev->gate.files))
			next = NULL;
		else
			next = list_next_entry(file, node);
		kref_put(&file->ref, smi_file_free);
		file = next;
	}
	mutex_unlock(&smi_files_lock);
}

void smi_gate_drop_files(struct pf_dev_struct *pf_dev)
{
	struct smi_file *file, *next;

	mutex_lock(&smi_files_lock);
	list_for_each_entry_safe (file, next, &pf_dev->gate.files, node)
		smi_file_unlist_locked(file);
	mutex_unlock(&smi_files_lock);
	synchronize_rcu();
}
