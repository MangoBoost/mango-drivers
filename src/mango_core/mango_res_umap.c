// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/slab.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/mm.h>
#include <linux/sched/mm.h>

#include "mango_res.h"
#include "dev.h"

struct mango_umap_head {
	struct kref kref;
	spinlock_t lock;
	struct list_head vmas;
	bool revoked;
	const char *name;
};

struct mango_umap {
	struct mango_umap_head *head;
	struct vm_area_struct *vma;
	struct mm_struct *mm;
	struct list_head list;
	bool zapped;
};

static void mango_umap_head_free(struct kref *kref)
{
	struct mango_umap_head *head =
		container_of(kref, struct mango_umap_head, kref);

	WARN_ON(!list_empty(&head->vmas));
	kfree(head);
}

static struct mango_umap *mango_umap_add(struct mango_umap_head *head,
					 struct vm_area_struct *vma)
{
	struct mango_umap *u;
	unsigned long flags;

	u = kzalloc(sizeof(*u), GFP_KERNEL);
	if (!u)
		return NULL;

	u->head = head;
	u->vma = vma;
	u->mm = vma->vm_mm;

	kref_get(&head->kref);
	spin_lock_irqsave(&head->lock, flags);
	list_add_tail(&u->list, &head->vmas);
	u->zapped = head->revoked;
	spin_unlock_irqrestore(&head->lock, flags);

	if (u->zapped)
		zap_vma_ptes(vma, vma->vm_start, vma->vm_end - vma->vm_start);
	return u;
}

static void mango_umap_vm_open(struct vm_area_struct *vma)
{
	struct mango_umap *u = vma->vm_private_data;
	struct mango_umap *nu;

	if (!u)
		return;

	nu = mango_umap_add(u->head, vma);
	if (!nu) {
		WARN_ONCE(
			1,
			"mango_res: umap alloc failed on vma split/copy -- zapping the new mapping\n");
		zap_vma_ptes(vma, vma->vm_start, vma->vm_end - vma->vm_start);
	}
	vma->vm_private_data = nu;
}

static void mango_umap_vm_close(struct vm_area_struct *vma)
{
	struct mango_umap *u = vma->vm_private_data;
	struct mango_umap_head *head;
	unsigned long flags;

	if (!u)
		return;

	head = u->head;
	spin_lock_irqsave(&head->lock, flags);
	list_del_init(&u->list);
	spin_unlock_irqrestore(&head->lock, flags);

	vma->vm_private_data = NULL;
	kfree(u);
	kref_put(&head->kref, mango_umap_head_free);
}

static vm_fault_t mango_umap_vm_fault(struct vm_fault *vmf)
{
	return VM_FAULT_SIGBUS;
}

static const struct vm_operations_struct mango_umap_vm_ops = {
	.open = mango_umap_vm_open,
	.close = mango_umap_vm_close,
	.fault = mango_umap_vm_fault,
};

static void mango_umap_revoke(void *ptr)
{
	struct mango_umap_head *head = ptr;
	unsigned long flags;

	spin_lock_irqsave(&head->lock, flags);
	head->revoked = true;

	for (;;) {
		struct mango_umap *u, *victim = NULL;
		struct mm_struct *mm;

		list_for_each_entry (u, &head->vmas, list) {
			if (!u->zapped) {
				victim = u;
				break;
			}
		}
		if (!victim)
			break;

		mm = victim->mm;
		if (!mmget_not_zero(mm)) {
			victim->zapped = true;
			continue;
		}
		spin_unlock_irqrestore(&head->lock, flags);

		mmap_read_lock(mm);
		spin_lock_irqsave(&head->lock, flags);
		list_for_each_entry (u, &head->vmas, list) {
			if (u == victim && !u->zapped) {
				u->zapped = true;
				spin_unlock_irqrestore(&head->lock, flags);
				zap_vma_ptes(u->vma, u->vma->vm_start,
					     u->vma->vm_end - u->vma->vm_start);
				spin_lock_irqsave(&head->lock, flags);
				break;
			}
		}
		spin_unlock_irqrestore(&head->lock, flags);
		mmap_read_unlock(mm);
		mmput(mm);
		spin_lock_irqsave(&head->lock, flags);
	}

	spin_unlock_irqrestore(&head->lock, flags);

	pr_warn("mango_res: revoked user mappings '%s' (subsequent access -> SIGBUS)\n",
		head->name ? head->name : "?");
}

static void mango_umap_release(void *ptr)
{
	struct mango_umap_head *head = ptr;

	kref_put(&head->kref, mango_umap_head_free);
}

static const struct mango_res_ops mango_umap_res_ops = {
	.quiesce = mango_umap_revoke,
	.revoke = mango_umap_revoke,
	.release = mango_umap_release,
};

int mango_res_user_mmap_attach(struct mango_res *pool,
			       struct vm_area_struct *vma, const char *name)
{
	struct mango_umap_head *head;
	struct mango_umap *u;
	struct mango_res *node;

	if (!pool || !vma)
		return -EINVAL;

	WARN_ONCE(!(vma->vm_flags & VM_DONTCOPY),
		  "mango_res: user mmap '%s' without VM_DONTCOPY\n",
		  name ? name : "?");

	head = kzalloc(sizeof(*head), GFP_KERNEL);
	if (!head)
		return -ENOMEM;

	kref_init(&head->kref);
	spin_lock_init(&head->lock);
	INIT_LIST_HEAD(&head->vmas);
	head->name = name;

	node = mango_res_track(pool, "user-mmap", MANGO_RES_F_USER_MAP, head,
			       &mango_umap_res_ops, name);
	if (!node) {
		kfree(head);
		return -ENOMEM;
	}

	u = mango_umap_add(head, vma);
	if (!u)
		return -ENOMEM;

	vma->vm_private_data = u;
	vma->vm_ops = &mango_umap_vm_ops;
	return 0;
}
EXPORT_SYMBOL(mango_res_user_mmap_attach);
