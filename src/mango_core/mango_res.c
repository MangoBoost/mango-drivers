// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/slab.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/seq_file.h>
#include <linux/debugfs.h>
#include <linux/module.h>
#include <linux/iommu.h>
#include <linux/dma-map-ops.h>

#include "mango_res.h"
#include "dev.h"
#include "debugfs.h"

struct mango_res {
	struct kref kref;
	enum mango_res_state state;

	const char *type;
	const char *name;
	unsigned long flags;
	void *ptr;

	const struct mango_res_ops *ops;
	void (*release_simple)(void *);
	struct module *dtor_owner;
	bool dtor_pinned;
	bool dtor_disowned;

	struct mango_core_dev *core;
	u16 q_domain;
	u8 q_bus;
	bool q_anchored;
	struct device *q_dev;
	bool q_group_at_park;
	struct iommu_domain *q_domain_at_park;
	bool q_translated;
	const struct dma_map_ops *q_ops_at_park;
	bool q_range_map_at_park;
	bool q_retired;
	bool q_retained;
	u64 q_park_seq;
	struct mango_res *parent;
	struct list_head sibling;

	bool is_pool;
	bool dma_unsafe;
	struct list_head children;
	spinlock_t lock;
	struct dentry *dbg;
};

static struct kmem_cache *mango_res_cache;
static struct dentry *mango_res_debugfs_quarantine;

static LIST_HEAD(mango_res_dma_quarantine);
static DEFINE_SPINLOCK(mango_res_dma_quarantine_lock);
static atomic64_t mango_res_park_seq = ATOMIC64_INIT(0);

static bool mango_res_core_fenced(struct mango_core_dev *core)
{
	return core && smp_load_acquire(&core->dma_fenced);
}

static void mango_res_dma_anchor(struct mango_res *r)
{
	struct pci_dev *pdev = r->core ? MANGO_CORE_TO_PCIE(r->core) : NULL;
	struct iommu_domain *domain;

	if (pdev) {
		r->q_domain = pci_domain_nr(pdev->bus);
		r->q_bus = pdev->bus->number;
		r->q_anchored = true;
		r->q_dev = get_device(&pdev->dev);

		domain = iommu_get_domain_for_dev(&pdev->dev);
		r->q_group_at_park = pdev->dev.iommu_group != NULL;
		r->q_domain_at_park = domain;
		r->q_translated =
			domain && (domain->type & __IOMMU_DOMAIN_DMA_API);
		r->q_ops_at_park = get_dma_ops(&pdev->dev);
		r->q_range_map_at_park = pdev->dev.dma_range_map != NULL;
	}
}

static bool mango_res_attached_as_parked(const struct mango_res *r)
{
	return !r->q_group_at_park ||
	       (r->q_dev->iommu_group &&
		iommu_get_domain_for_dev(r->q_dev) == r->q_domain_at_park &&
		get_dma_ops(r->q_dev) == r->q_ops_at_park);
}

static bool mango_res_pin_dtor(struct mango_res *r)
{
	if (!r->dtor_owner)
		return true;

	if (try_module_get(r->dtor_owner)) {
		r->dtor_pinned = true;
		return true;
	}
	return false;
}

static int mango_res_module_going(struct notifier_block *nb,
				  unsigned long state, void *data)
{
	struct module *mod = data;
	struct mango_res *r;
	unsigned long flags;
	int disowned = 0;

	if (state != MODULE_STATE_GOING)
		return NOTIFY_DONE;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry (r, &mango_res_dma_quarantine, sibling) {
		bool stale = false;

		if (r->dtor_owner == mod && !r->dtor_pinned)
			stale = true;

		if (stale) {
			r->release_simple = NULL;
			r->ops = NULL;
			r->dtor_disowned = true;
			disowned++;
		}
	}
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	if (disowned)
		pr_warn("mango_res: module %s unloading with %d quarantined node(s) -- their payloads now leak to reboot (destructor text is going away)\n",
			mod->name, disowned);

	return NOTIFY_DONE;
}

static struct notifier_block mango_res_module_nb = {
	.notifier_call = mango_res_module_going,
};

static int mango_res_dbg_show(struct seq_file *m, void *v)
{
	mango_res_dump(m->private, m);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mango_res_dbg);

static const char *mango_res_dtor_label(const struct mango_res *r)
{
	if (r->dtor_disowned)
		return "disowned";
	if (!r->dtor_owner)
		return "built-in";
	return r->dtor_owner->name;
}

static int mango_res_quarantine_show(struct seq_file *m, void *v)
{
	struct mango_res *r;
	unsigned long flags;
	int total = 0, pinned = 0, disowned = 0;

	seq_printf(m, "%-20s %-24s %4s %-9s %-16s %s\n", "TYPE", "NAME", "REFS",
		   "ANCHOR", "DEVICE", "DTOR");

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry (r, &mango_res_dma_quarantine, sibling) {
		const char *type =
			r->dtor_disowned ? "<gone>" : (r->type ?: "?");
		const char *name =
			r->dtor_disowned ? "<gone>" : (r->name ?: "-");
		char slot[12] = "-";

		if (r->q_anchored)
			snprintf(slot, sizeof(slot), "%04x:%02x", r->q_domain,
				 r->q_bus);

		seq_printf(m, "%-20s %-24s %4d %-9s %-16s %s%s%s%s", type, name,
			   kref_read(&r->kref), slot,
			   r->q_dev ? dev_name(r->q_dev) : "-",
			   mango_res_dtor_label(r),
			   r->dtor_pinned ? " (pinned)" : "",
			   r->q_retired ? " retired" : "",
			   r->q_translated ? " translated" : "");
		if (r->ops && r->ops->dump)
			r->ops->dump(r->ptr, m);
		seq_putc(m, '\n');
		total++;
		pinned += r->dtor_pinned;
		disowned += r->dtor_disowned;
	}
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	seq_printf(m, "total %d node(s), %d pinned, %d disowned\n", total,
		   pinned, disowned);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mango_res_quarantine);

int mango_res_register(void)
{
	mango_res_cache =
		kmem_cache_create("mango_res", sizeof(struct mango_res), 0,
				  SLAB_HWCACHE_ALIGN, NULL);
	if (!mango_res_cache)
		return -ENOMEM;

	if (mango_core_debugfs_root())
		mango_res_debugfs_quarantine =
			debugfs_create_file("quarantine", 0444,
					    mango_core_debugfs_root(), NULL,
					    &mango_res_quarantine_fops);

	register_module_notifier(&mango_res_module_nb);
	return 0;
}

void mango_res_unregister(void)
{
	unregister_module_notifier(&mango_res_module_nb);
	debugfs_remove(mango_res_debugfs_quarantine);
	mango_res_debugfs_quarantine = NULL;
	if (!list_empty(&mango_res_dma_quarantine)) {
		pr_warn("mango_res: DMA quarantine non-empty at unload -- leaking retained buffers to reboot (device DMA never fenced)\n");
		return;
	}
	kmem_cache_destroy(mango_res_cache);
	mango_res_cache = NULL;
}

static struct mango_res *mango_res_node_alloc(struct mango_core_dev *core,
					      const char *type,
					      const char *name,
					      unsigned long flags, bool is_pool)
{
	struct mango_res *r;

	if (WARN_ON(!mango_res_cache))
		return NULL;

	r = kmem_cache_zalloc(mango_res_cache, GFP_KERNEL);
	if (!r)
		return NULL;

	kref_init(&r->kref);
	r->state = MANGO_RES_LIVE;
	r->core = core;
	r->type = type;
	r->name = name;
	r->flags = flags;
	r->is_pool = is_pool;
	INIT_LIST_HEAD(&r->sibling);
	INIT_LIST_HEAD(&r->children);
	spin_lock_init(&r->lock);
	return r;
}

static void mango_res_node_release(struct kref *kref)
{
	struct mango_res *r = container_of(kref, struct mango_res, kref);

	WARN_ON(r->is_pool && !list_empty(&r->children));

	if (!r->is_pool) {
		if (r->ops && r->ops->release)
			r->ops->release(r->ptr);
		else if (r->release_simple)
			r->release_simple(r->ptr);
	}
	if (r->dtor_pinned)
		module_put(r->dtor_owner);
	if (r->q_dev)
		put_device(r->q_dev);
	debugfs_remove(r->dbg);
	r->state = MANGO_RES_DEAD;
	kmem_cache_free(mango_res_cache, r);
}

struct mango_res *mango_res_get(struct mango_res *r)
{
	if (r && kref_get_unless_zero(&r->kref))
		return r;
	return NULL;
}
EXPORT_SYMBOL(mango_res_get);

void mango_res_put(struct mango_res *r)
{
	if (r)
		kref_put(&r->kref, mango_res_node_release);
}
EXPORT_SYMBOL(mango_res_put);

enum mango_res_state mango_res_state(struct mango_res *r)
{
	return r ? r->state : MANGO_RES_DEAD;
}
EXPORT_SYMBOL(mango_res_state);

static void mango_res_attach(struct mango_res *pool, struct mango_res *child)
{
	unsigned long flags;

	child->parent = pool;
	spin_lock_irqsave(&pool->lock, flags);
	list_add_tail(&child->sibling, &pool->children);
	spin_unlock_irqrestore(&pool->lock, flags);
}

struct mango_res *mango_core_res_pool(struct mango_aux_dev *owner)
{
	if (!owner)
		return NULL;

	if (!owner->res_pool) {
		struct mango_res *p = mango_res_node_alloc(owner->core, "pool",
							   "aux-root", 0, true);
		struct dentry *dir =
			mango_core_debugfs_get_res_root(owner->core);

		if (p && dir)
			p->dbg = debugfs_create_file(dev_name(&owner->adev.dev),
						     0444, dir, p,
						     &mango_res_dbg_fops);
		owner->res_pool = p;
	}
	return owner->res_pool;
}
EXPORT_SYMBOL(mango_core_res_pool);

struct mango_res *mango_res_subpool(struct mango_res *parent,
				    const char *owner_name)
{
	struct mango_res *p;

	if (!parent)
		return NULL;
	p = mango_res_node_alloc(parent->core, "pool", owner_name, 0, true);
	if (p)
		mango_res_attach(parent, p);
	return p;
}
EXPORT_SYMBOL(mango_res_subpool);

struct mango_res *__mango_res_track(struct mango_res *pool, const char *type,
				    unsigned long flags, void *ptr,
				    const struct mango_res_ops *ops,
				    const char *name, struct module *owner)
{
	struct mango_res *r;

	if (!pool)
		return NULL;
	r = mango_res_node_alloc(pool->core, type, name, flags, false);
	if (!r)
		return NULL;
	r->ptr = ptr;
	r->ops = ops;
	r->dtor_owner = owner;
	mango_res_attach(pool, r);
	return r;
}
EXPORT_SYMBOL(__mango_res_track);

struct mango_res *__mango_res_track_ptr(struct mango_res *pool,
					const char *type, unsigned long flags,
					void *ptr, void (*release)(void *),
					const char *name, struct module *owner)
{
	struct mango_res *r;

	if (!pool)
		return NULL;
	r = mango_res_node_alloc(pool->core, type, name, flags, false);
	if (!r)
		return NULL;
	r->ptr = ptr;
	r->release_simple = release;
	r->dtor_owner = owner;
	mango_res_attach(pool, r);
	return r;
}
EXPORT_SYMBOL(__mango_res_track_ptr);

static void __mango_res_reclaim(struct mango_res *pool,
				enum mango_res_reclaim_mode mode,
				bool dma_fenced);

static bool mango_res_quarantine_publish(struct mango_res *r)
{
	const char *type = r->dtor_disowned ? "<gone>" : (r->type ?: "?");
	const char *name = r->dtor_disowned ? "<gone>" : (r->name ?: "?");
	unsigned long flags;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	if (mango_res_core_fenced(r->core)) {
		spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);
		return false;
	}
	if (r->core)
		dev_dbg(r->core->dev,
			"res: quarantined F_DMA '%s/%s' -- device DMA not fenced; retained until fence, reset or reboot\n",
			type, name);
	r->q_park_seq = atomic64_inc_return(&mango_res_park_seq);
	list_add_tail(&r->sibling, &mango_res_dma_quarantine);
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	return true;
}

static void mango_res_reclaim_one(struct mango_res *r,
				  enum mango_res_reclaim_mode mode,
				  bool dma_fenced)
{
	if (r->is_pool)
		__mango_res_reclaim(r, mode, dma_fenced);

	if (r->state == MANGO_RES_LIVE) {
		if (mode == MANGO_RECLAIM_FORCED && r->ops && r->ops->abandon) {
			r->ops->abandon(r->ptr);
			r->state = MANGO_RES_ABANDONED;
		} else if (r->ops && r->ops->quiesce) {
			r->ops->quiesce(r->ptr);
			r->state = MANGO_RES_QUIESCED;
		} else {
			r->state = (mode == MANGO_RECLAIM_FORCED)
					   ? MANGO_RES_ABANDONED
					   : MANGO_RES_QUIESCED;
		}
	}

	if (!r->is_pool && (r->flags & MANGO_RES_F_DMA) && !dma_fenced) {
		if (!mango_res_pin_dtor(r)) {
			r->ops = NULL;
			r->release_simple = NULL;
			r->dtor_disowned = true;
		}

		r->state = MANGO_RES_QUARANTINED;
		mango_res_dma_anchor(r);
		if (mango_res_quarantine_publish(r))
			return;
	}

	kref_put(&r->kref, mango_res_node_release);
}

static void __mango_res_reclaim(struct mango_res *pool,
				enum mango_res_reclaim_mode mode,
				bool dma_fenced)
{
	unsigned long flags;
	struct mango_res *child;

	for (;;) {
		spin_lock_irqsave(&pool->lock, flags);
		if (list_empty(&pool->children)) {
			spin_unlock_irqrestore(&pool->lock, flags);
			break;
		}
		child = list_last_entry(&pool->children, struct mango_res,
					sibling);
		list_del_init(&child->sibling);
		spin_unlock_irqrestore(&pool->lock, flags);

		mango_res_reclaim_one(child, mode, dma_fenced);
	}
}

void mango_res_reclaim(struct mango_res *pool, enum mango_res_reclaim_mode mode)
{
	if (!pool)
		return;
	__mango_res_reclaim(pool, mode,
			    !pool->dma_unsafe ||
				    mango_res_core_fenced(pool->core));
}
EXPORT_SYMBOL(mango_res_reclaim);

void mango_res_free(struct mango_res *r)
{
	struct mango_res *pool;
	unsigned long flags;
	bool dma_fenced;

	if (!r)
		return;

	pool = r->parent;
	if (pool) {
		spin_lock_irqsave(&pool->lock, flags);
		if (list_empty(&r->sibling)) {
			spin_unlock_irqrestore(&pool->lock, flags);
			return;
		}
		list_del_init(&r->sibling);
		spin_unlock_irqrestore(&pool->lock, flags);
	}

	dma_fenced =
		mango_res_core_fenced(r->core) ||
		(!mango_core_failed(r->core) && !(pool && pool->dma_unsafe));

	mango_res_reclaim_one(r, MANGO_RECLAIM_ORDERLY, dma_fenced);
}
EXPORT_SYMBOL(mango_res_free);

void mango_res_mark_dma_unsafe(struct mango_res *pool)
{
	if (!pool)
		return;
	pool->dma_unsafe = true;
	if (pool->core)
		dev_warn(
			pool->core->dev,
			"res: pool '%s' marked DMA-unsafe -- F_DMA resources will be retained on reclaim\n",
			pool->name ? pool->name : "?");
}
EXPORT_SYMBOL(mango_res_mark_dma_unsafe);

bool mango_res_pool_dma_unsafe(struct mango_res *pool)
{
	return pool && pool->dma_unsafe;
}
EXPORT_SYMBOL(mango_res_pool_dma_unsafe);

static struct mango_res *
mango_res_dma_quarantine_common(struct mango_core_dev *core, void *ptr,
				void (*release)(void *), const char *name,
				struct module *owner)
{
	struct mango_res *r;

	r = mango_res_node_alloc(core, "dma-quarantine", name, MANGO_RES_F_DMA,
				 false);
	if (!r)
		return NULL;

	r->ptr = ptr;
	r->release_simple = release;
	r->state = MANGO_RES_QUARANTINED;

	r->dtor_owner = owner;
	if (!mango_res_pin_dtor(r)) {
		r->release_simple = NULL;
		r->dtor_disowned = true;
	}

	mango_res_dma_anchor(r);
	if (!mango_res_quarantine_publish(r))
		kref_put(&r->kref, mango_res_node_release);

	return r;
}

struct mango_res *__mango_res_dma_quarantine_ptr(struct mango_res *pool,
						 void *ptr,
						 void (*release)(void *),
						 const char *name,
						 struct module *owner)
{
	return mango_res_dma_quarantine_common(pool ? pool->core : NULL, ptr,
					       release, name, owner);
}
EXPORT_SYMBOL(__mango_res_dma_quarantine_ptr);

struct mango_res *
__mango_res_dma_quarantine_core_ptr(struct mango_core_dev *core, void *ptr,
				    void (*release)(void *), const char *name,
				    struct module *owner)
{
	return mango_res_dma_quarantine_common(core, ptr, release, name, owner);
}
EXPORT_SYMBOL(__mango_res_dma_quarantine_core_ptr);

void mango_res_quarantine_drain_core(struct mango_core_dev *core)
{
	struct mango_res *r, *tmp;
	unsigned long flags;
	int freed = 0, kept = 0;
	LIST_HEAD(drain);
	LIST_HEAD(keep);

	if (WARN_ONCE(!mango_res_core_fenced(core),
		      "mango_res: drain refused, DMA fence not confirmed\n"))
		return;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry_safe (r, tmp, &mango_res_dma_quarantine, sibling)
		if (r->q_anchored && !r->q_retired && r->core == core &&
		    r->q_dev == core->dev)
			list_move_tail(&r->sibling, &drain);
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	list_for_each_entry_safe (r, tmp, &drain, sibling) {
		if (!mango_res_attached_as_parked(r)) {
			list_move_tail(&r->sibling, &keep);
			kept++;
			continue;
		}
		list_del_init(&r->sibling);
		kref_put(&r->kref, mango_res_node_release);
		freed++;
	}

	if (kept) {
		spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
		list_splice_tail(&keep, &mango_res_dma_quarantine);
		spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);
	}

	if (freed)
		dev_info(
			core->dev,
			"res: freed %d quarantined F_DMA node(s) after DMA fence\n",
			freed);
	if (kept)
		dev_warn(
			core->dev,
			"res: %d quarantined F_DMA node(s) kept after DMA fence (attachment changed)\n",
			kept);
}
EXPORT_SYMBOL(mango_res_quarantine_drain_core);

bool mango_res_quarantine_core_pending(struct mango_core_dev *core)
{
	struct mango_res *r;
	unsigned long flags;
	bool pending = false;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry (r, &mango_res_dma_quarantine, sibling) {
		if (r->q_anchored && !r->q_retired && r->core == core) {
			pending = true;
			break;
		}
	}
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	return pending;
}

void mango_res_retire_core(struct mango_core_dev *core)
{
	struct mango_res *r;
	unsigned long flags;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry (r, &mango_res_dma_quarantine, sibling)
		if (r->core == core && !r->q_retired)
			r->q_retired = true;
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);
}

u64 mango_res_park_seq_now(void)
{
	return atomic64_read(&mango_res_park_seq);
}
EXPORT_SYMBOL(mango_res_park_seq_now);

void mango_res_dma_release_quarantine(struct mango_core_dev *core)
{
	struct mango_res *r, *tmp;
	unsigned long flags;
	int freed = 0, kept = 0;
	LIST_HEAD(to_free);
	LIST_HEAD(keep);

	if (!core)
		return;

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry_safe (r, tmp, &mango_res_dma_quarantine, sibling)
		if (r->q_anchored ? r->q_dev == core->dev
				  : r->core == core && !r->q_retired)
			list_move_tail(&r->sibling, &to_free);
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	list_for_each_entry_safe (r, tmp, &to_free, sibling) {
		if (r->q_anchored && r->q_group_at_park &&
		    (r->q_retired || !mango_res_attached_as_parked(r))) {
			list_move_tail(&r->sibling, &keep);
			kept++;
			continue;
		}
		list_del_init(&r->sibling);
		kref_put(&r->kref, mango_res_node_release);
		freed++;
	}

	if (kept) {
		spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
		list_splice_tail(&keep, &mango_res_dma_quarantine);
		spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);
	}

	if (freed || kept)
		dev_info(
			core->dev,
			"res: after reset: freed %d, kept %d quarantined F_DMA node(s)\n",
			freed, kept);
}
EXPORT_SYMBOL(mango_res_dma_release_quarantine);

static bool mango_res_free_after_removal(const struct mango_res *r)
{
	if (r->q_range_map_at_park || r->q_translated)
		return false;
	if (!r->q_group_at_park)
		return true;
	return !r->q_ops_at_park && !r->q_dev->iommu_group &&
	       !get_dma_ops(r->q_dev);
}

void mango_res_dma_release_quarantine_bus(u16 domain, u8 bus,
					  u64 park_seq_limit)
{
	struct mango_res *r, *tmp;
	unsigned long flags;
	int freed = 0, retained = 0;
	LIST_HEAD(to_free);

	spin_lock_irqsave(&mango_res_dma_quarantine_lock, flags);
	list_for_each_entry_safe (r, tmp, &mango_res_dma_quarantine, sibling) {
		if (!r->q_anchored || r->q_domain != domain ||
		    r->q_bus != bus || r->q_park_seq > park_seq_limit)
			continue;
		if (mango_res_free_after_removal(r)) {
			list_move_tail(&r->sibling, &to_free);
		} else if (!r->q_retained) {
			r->q_retained = true;
			retained++;
		}
	}
	spin_unlock_irqrestore(&mango_res_dma_quarantine_lock, flags);

	list_for_each_entry_safe (r, tmp, &to_free, sibling) {
		list_del_init(&r->sibling);
		kref_put(&r->kref, mango_res_node_release);
		freed++;
	}
	if (retained)
		pr_warn("mango_res: slot %04x:%02x after bus reset: reclaimed %d, retained %d quarantined F_DMA node(s)\n",
			domain, bus, freed, retained);
	else if (freed)
		pr_info("mango_res: slot %04x:%02x after bus reset: reclaimed %d, retained %d quarantined F_DMA node(s)\n",
			domain, bus, freed, retained);
}
EXPORT_SYMBOL(mango_res_dma_release_quarantine_bus);

void mango_res_revoke_user_maps(struct mango_res *pool)
{
	struct mango_res *child;

	if (!pool)
		return;

	list_for_each_entry (child, &pool->children, sibling) {
		if (child->is_pool) {
			mango_res_revoke_user_maps(child);
		} else if ((child->flags & MANGO_RES_F_USER_MAP) &&
			   child->ops && child->ops->revoke) {
			child->ops->revoke(child->ptr);
		}
	}
}
EXPORT_SYMBOL(mango_res_revoke_user_maps);

static const char *mango_res_state_str(enum mango_res_state s)
{
	switch (s) {
	case MANGO_RES_LIVE:
		return "live";
	case MANGO_RES_QUIESCED:
		return "quiesced";
	case MANGO_RES_ABANDONED:
		return "abandoned";
	case MANGO_RES_QUARANTINED:
		return "quarantined";
	case MANGO_RES_DEAD:
		return "dead";
	}
	return "?";
}

static void mango_res_dump_level(struct mango_res *pool, struct seq_file *m,
				 int depth)
{
	unsigned long flags;
	struct mango_res *child;

	spin_lock_irqsave(&pool->lock, flags);
	list_for_each_entry (child, &pool->children, sibling) {
		seq_printf(m, "%*s%-20s %-24s %-9s refs=%d flags=0x%lx",
			   depth * 2, "", child->type ? child->type : "?",
			   child->name ? child->name : "-",
			   mango_res_state_str(child->state),
			   kref_read(&child->kref), child->flags);
		if (child->ops && child->ops->dump)
			child->ops->dump(child->ptr, m);
		seq_putc(m, '\n');
		if (child->is_pool)
			mango_res_dump_level(child, m, depth + 1);
	}
	spin_unlock_irqrestore(&pool->lock, flags);
}

void mango_res_dump(struct mango_res *pool, struct seq_file *m)
{
	if (!pool)
		return;
	seq_printf(m, "%-20s %-24s %-9s\n", "TYPE", "NAME", "STATE");
	mango_res_dump_level(pool, m, 0);
}
EXPORT_SYMBOL(mango_res_dump);
