// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

#include "mango_dev_internal.h"
#include "smi/smi_api.h"

#if IS_ENABLED(CONFIG_NET_DEVLINK)

#include <net/devlink.h>

#include <mango_compat/devlink.h>

#define MANGO_DEV_REASON_LEN 64
#define MANGO_DEV_LABEL_LEN 16
#define MANGO_DEV_BDF_LEN 16

struct mango_dev_health_record {
	char reason[MANGO_DEV_REASON_LEN];
	char source[MANGO_DEV_LABEL_LEN];
	char src_aux[MANGO_DEV_LABEL_LEN];
	u64 code;
	bool has_code;
};

struct mango_dev_health {
	struct mango_dev *hw;
	struct devlink *devlink;
	struct devlink_health_reporter *fatal;
	struct device *anchor;
	struct delayed_work recover_work;
	bool recover_deferred;
	bool recover_stopped;

	unsigned int recover_attempts;
	unsigned long recover_window;
	bool recover_abandoned;

	spinlock_t fault_lock;
	bool fault_pending;
	u32 fault_seq;
	u32 evicted_seq;

	struct mutex record_lock;
	struct mango_dev_health_record record;
};

#define MANGO_DEV_HEALTH_GRACE_MS 0

#define MANGO_DEV_RECOVER_BUDGET 3
#define MANGO_DEV_RECOVER_WINDOW_MS (10 * 60 * 1000)

static struct mango_dev_health *
mango_dev_health_from_reporter(struct devlink_health_reporter *reporter)
{
	return devlink_health_reporter_priv(reporter);
}

static bool mango_dev_budget_take(struct mango_dev_health *health)
{
	unsigned long now = jiffies;

	if (health->recover_abandoned)
		return false;

	if (!health->recover_attempts ||
	    time_after(now,
		       health->recover_window +
			       msecs_to_jiffies(MANGO_DEV_RECOVER_WINDOW_MS))) {
		health->recover_window = now;
		health->recover_attempts = 0;
	}

	if (health->recover_attempts >= MANGO_DEV_RECOVER_BUDGET) {
		health->recover_abandoned = true;
		dev_err(health->hw->dev,
			"%u autonomous recoveries within %u s -- abandoning; device left down (clear with a manual reset)\n",
			health->recover_attempts,
			MANGO_DEV_RECOVER_WINDOW_MS / 1000);
		return false;
	}

	health->recover_attempts++;
	return true;
}

static bool mango_dev_alive_locked(struct mango_dev_health *health)
{
	struct mango_dev_func *f;

	if (list_empty(&health->hw->funcs))
		return false;
	list_for_each_entry (f, &health->hw->funcs, node)
		if (!READ_ONCE(f->present))
			return false;
	return !READ_ONCE(health->fault_pending);
}

void mango_dev_health_sync(struct mango_dev *hw)
{
	struct mango_dev_health *health = hw->health;

	lockdep_assert_held(&mango_dev_lock);

	if (!health || !health->fatal || READ_ONCE(hw->reset_in_flight))
		return;

	devlink_health_reporter_state_update(
		health->fatal, mango_dev_alive_locked(health)
				       ? DEVLINK_HEALTH_REPORTER_STATE_HEALTHY
				       : DEVLINK_HEALTH_REPORTER_STATE_ERROR);
}

static void mango_dev_fault_arm(struct mango_dev_health *health)
{
	spin_lock(&health->fault_lock);
	health->fault_seq++;
	WRITE_ONCE(health->fault_pending, true);
	spin_unlock(&health->fault_lock);
}

static u32 mango_dev_fault_seq(struct mango_dev_health *health)
{
	u32 seq;

	spin_lock(&health->fault_lock);
	seq = health->fault_seq;
	spin_unlock(&health->fault_lock);

	return seq;
}

void mango_dev_fault_evicted(struct mango_dev *hw)
{
	if (hw->health)
		hw->health->evicted_seq = mango_dev_fault_seq(hw->health);
}

static bool mango_dev_fault_settle(struct mango_dev_health *health, u32 seq)
{
	bool settled;

	spin_lock(&health->fault_lock);
	settled = health->fault_seq == seq;
	if (settled)
		WRITE_ONCE(health->fault_pending, false);
	spin_unlock(&health->fault_lock);

	return settled;
}

void mango_dev_fault_settle_evicted(struct mango_dev *hw)
{
	if (hw->health)
		mango_dev_fault_settle(hw->health, hw->health->evicted_seq);
}

void mango_dev_budget_clear(struct mango_dev *hw)
{
	struct mango_dev_health *health = hw->health;

	if (!health)
		return;

	health->recover_attempts = 0;
	health->recover_window = jiffies;
	health->recover_abandoned = false;

	spin_lock(&health->fault_lock);
	WRITE_ONCE(health->fault_pending, false);
	spin_unlock(&health->fault_lock);
}

static void mango_dev_record_reason(struct mango_dev_health *health, char *buf)
{
	mutex_lock(&health->record_lock);
	strscpy(buf, health->record.reason, MANGO_DEV_REASON_LEN);
	mutex_unlock(&health->record_lock);
}

static void mango_dev_recover_work_fn(struct work_struct *w)
{
	struct mango_dev_health *health = container_of(
		to_delayed_work(w), struct mango_dev_health, recover_work);
	char reason[MANGO_DEV_REASON_LEN];
	struct mango_dev *hw = health->hw;
	bool again = false;
	int ret;

	do {
		mutex_lock(&hw->reset_lock);
		if (READ_ONCE(health->recover_stopped)) {
			mutex_unlock(&hw->reset_lock);
			dev_info(
				hw->dev,
				"autonomous recovery dropped: module unload\n");
			return;
		}
		if (mango_dev_reset_claim(hw)) {
			mutex_unlock(&hw->reset_lock);
			if (!health->recover_deferred)
				dev_warn(
					hw->dev,
					"a reset fence holds the unit -- recovering once it clears\n");
			health->recover_deferred = true;
			queue_delayed_work(
				system_unbound_wq, &health->recover_work,
				msecs_to_jiffies(MANGO_DEV_RECOVER_RETRY_MS));
			return;
		}
		health->recover_deferred = false;
		if (READ_ONCE(hw->thermal_state) != MANGO_DEV_THERMAL_NONE) {
			mango_dev_reset_unclaim(hw);
			mutex_unlock(&hw->reset_lock);
			dev_info(
				hw->dev,
				"autonomous recovery skipped: over-temperature removal requested or attempted\n");
			mutex_lock(&mango_dev_lock);
			mango_dev_health_sync(hw);
			mutex_unlock(&mango_dev_lock);
			return;
		}
		if (!READ_ONCE(health->fault_pending)) {
			mango_dev_reset_unclaim(hw);
			mutex_unlock(&hw->reset_lock);
			return;
		}
		if (!mango_dev_budget_take(health)) {
			mango_dev_reset_unclaim(hw);
			mutex_unlock(&hw->reset_lock);
			mutex_lock(&mango_dev_lock);
			mango_dev_health_sync(hw);
			mutex_unlock(&mango_dev_lock);
			return;
		}
		mango_dev_record_reason(health, reason);
		dev_warn(hw->dev, "autonomous recovery %u/%u: %s\n",
			 health->recover_attempts, MANGO_DEV_RECOVER_BUDGET,
			 reason[0] ? reason : "hw fault");
		ret = mango_dev_reset_remove(hw, true);
		mango_dev_reset_unclaim(hw);
		again = !ret &&
			!mango_dev_fault_settle(health, health->evicted_seq);
		mutex_unlock(&hw->reset_lock);

		if (!ret && health->fatal)
			devlink_health_reporter_recovery_done(health->fatal);
		mutex_lock(&mango_dev_lock);
		mango_dev_health_sync(hw);
		mutex_unlock(&mango_dev_lock);

		if (ret == -ECANCELED)
			dev_warn(
				hw->dev,
				"autonomous recovery cancelled: an over-temperature removal was requested during it\n");
		else if (ret)
			dev_err(hw->dev,
				"autonomous recovery failed (%d); device left down\n",
				ret);
		else if (again)
			dev_warn(
				hw->dev,
				"a fault landed during re-enumeration -- recovering again\n");
		else
			dev_info(hw->dev, "autonomous recovery complete\n");
	} while (again);
}

static int mango_dev_health_recover(struct devlink_health_reporter *reporter,
				    void *priv_ctx)
{
	struct mango_dev_health *health =
		mango_dev_health_from_reporter(reporter);
	bool stopped;

	if (READ_ONCE(health->recover_abandoned))
		return -ENODEV;

	spin_lock(&health->fault_lock);
	stopped = health->recover_stopped;
	if (!stopped)
		queue_delayed_work(system_unbound_wq, &health->recover_work, 0);
	spin_unlock(&health->fault_lock);
	if (stopped)
		return -ESHUTDOWN;
	return -EINPROGRESS;
}

static void mango_dev_primary_bdf(const struct mango_dev *hw, char *buf,
				  size_t len)
{
	u8 devfn = hw->hw_id & 0xff;

	snprintf(buf, len, "%04x:%02x:%02x.%x", hw->domain,
		 PCI_BUS_NUM(hw->hw_id), PCI_SLOT(devfn), PCI_FUNC(devfn));
}

static void mango_dev_primary_bdf_put(struct devlink_fmsg *fmsg,
				      const struct mango_dev *hw)
{
	char bdf[MANGO_DEV_BDF_LEN];

	mango_dev_primary_bdf(hw, bdf, sizeof(bdf));
	devlink_fmsg_string_pair_put(fmsg, "primary_bdf", bdf);
}

static void mango_dev_dump_section_put(struct devlink_fmsg *fmsg,
				       const struct mango_dev_dump_section *sec)
{
	u32 nhdr = min_t(u32, sec->nhdr, MANGO_DEV_DUMP_MAX_KEYS);
	u32 nkeys = min_t(u32, sec->nchunk_keys, MANGO_DEV_DUMP_MAX_KEYS);
	u32 i, k;

	devlink_fmsg_pair_nest_start(fmsg, sec->name);
	devlink_fmsg_obj_nest_start(fmsg);
	for (i = 0; i < nhdr; i++)
		devlink_fmsg_u64_pair_put(fmsg, sec->hdr_keys[i],
					  sec->hdr_vals[i]);
	devlink_fmsg_arr_pair_nest_start(fmsg, "chunks");
	for (i = 0; i < sec->nchunks; i++) {
		const struct mango_dev_dump_chunk *c = &sec->chunks[i];

		devlink_fmsg_obj_nest_start(fmsg);
		for (k = 0; k < nkeys; k++)
			devlink_fmsg_u64_pair_put(fmsg, sec->chunk_keys[k],
						  c->keys[k]);
		devlink_fmsg_binary_pair_put(fmsg, sec->data_key, c->data,
					     min_t(u32, c->len,
						   MANGO_DEV_DUMP_CHUNK_MAX));
		devlink_fmsg_obj_nest_end(fmsg);
	}
	devlink_fmsg_arr_pair_nest_end(fmsg);
	devlink_fmsg_obj_nest_end(fmsg);
	devlink_fmsg_pair_nest_end(fmsg);
}

static void
mango_dev_health_dump_fill(struct mango_dev_health *health,
			   struct devlink_fmsg *fmsg,
			   const struct mango_dev_dump_section *attach)
{
	const struct mango_dev_health_record *rec = &health->record;

	mango_dev_primary_bdf_put(fmsg, health->hw);
	devlink_fmsg_string_pair_put(fmsg, "reason",
				     rec->reason[0] ? rec->reason : "none");
	if (rec->source[0])
		devlink_fmsg_string_pair_put(fmsg, "source", rec->source);
	if (rec->src_aux[0])
		devlink_fmsg_string_pair_put(fmsg, "source_aux", rec->src_aux);
	if (rec->has_code)
		devlink_fmsg_u64_pair_put(fmsg, "source_code", rec->code);
	if (attach)
		mango_dev_dump_section_put(fmsg, attach);
}

enum mango_dev_verdict {
	MANGO_DEV_VERDICT_NORMAL,
	MANGO_DEV_VERDICT_RECOVERABLE,
	MANGO_DEV_VERDICT_FATAL,
};

static bool mango_dev_roster_incomplete(unsigned int present,
					unsigned int total)
{
	return !total || present < total;
}

static enum mango_dev_verdict
mango_dev_verdict_of(struct mango_dev_health *health, unsigned int present,
		     unsigned int total)
{
	if (mango_dev_roster_incomplete(present, total) ||
	    health->recover_abandoned)
		return MANGO_DEV_VERDICT_FATAL;
	if (READ_ONCE(health->fault_pending))
		return MANGO_DEV_VERDICT_RECOVERABLE;
	return MANGO_DEV_VERDICT_NORMAL;
}

static const char *mango_dev_status(struct mango_dev_health *health,
				    unsigned int present, unsigned int total)
{
	if (READ_ONCE(health->hw->reset_in_flight))
		return "recovering";
	if (mango_dev_roster_incomplete(present, total) ||
	    READ_ONCE(health->fault_pending))
		return "error";
	return "healthy";
}

static const char *mango_dev_severity(enum mango_dev_verdict verdict)
{
	static const char *const names[] = {
		[MANGO_DEV_VERDICT_NORMAL] = "normal",
		[MANGO_DEV_VERDICT_RECOVERABLE] = "recoverable",
		[MANGO_DEV_VERDICT_FATAL] = "fatal",
	};

	return names[verdict];
}

static const char *mango_dev_remedy(enum mango_dev_verdict verdict)
{
	static const char *const names[] = {
		[MANGO_DEV_VERDICT_NORMAL] = "none",
		[MANGO_DEV_VERDICT_RECOVERABLE] = "devlink_recover",
		[MANGO_DEV_VERDICT_FATAL] = "operator_reset",
	};

	return names[verdict];
}

static void mango_dev_health_diagnose_fill(struct mango_dev_health *health,
					   struct devlink_fmsg *fmsg)
{
	char reason[MANGO_DEV_REASON_LEN];
	unsigned int present = 0, total = 0;
	enum mango_dev_verdict verdict;
	struct mango_dev_func *f;

	mutex_lock(&mango_dev_lock);
	list_for_each_entry (f, &health->hw->funcs, node) {
		total++;
		if (READ_ONCE(f->present))
			present++;
	}
	verdict = mango_dev_verdict_of(health, present, total);

	mango_dev_primary_bdf_put(fmsg, health->hw);
	devlink_fmsg_string_pair_put(fmsg, "status",
				     mango_dev_status(health, present, total));
	devlink_fmsg_string_pair_put(fmsg, "severity",
				     mango_dev_severity(verdict));
	devlink_fmsg_string_pair_put(fmsg, "remedy", mango_dev_remedy(verdict));
	devlink_fmsg_bool_pair_put(fmsg, "reset_in_flight",
				   READ_ONCE(health->hw->reset_in_flight));
	devlink_fmsg_u32_pair_put(fmsg, "reset_fences",
				  READ_ONCE(health->hw->reset_fences));
	devlink_fmsg_u32_pair_put(fmsg, "members_present", present);
	devlink_fmsg_u32_pair_put(fmsg, "members_total", total);
	devlink_fmsg_bool_pair_put(fmsg, "fault_pending",
				   READ_ONCE(health->fault_pending));
	devlink_fmsg_u32_pair_put(fmsg, "recover_attempts",
				  health->recover_attempts);
	devlink_fmsg_u32_pair_put(fmsg, "recover_budget",
				  MANGO_DEV_RECOVER_BUDGET);
	devlink_fmsg_bool_pair_put(fmsg, "recover_abandoned",
				   health->recover_abandoned);
	mango_dev_record_reason(health, reason);
	devlink_fmsg_string_pair_put(fmsg, "last_fault_reason",
				     reason[0] ? reason : "none");

	devlink_fmsg_arr_pair_nest_start(fmsg, "members");
	list_for_each_entry (f, &health->hw->funcs, node) {
		devlink_fmsg_obj_nest_start(fmsg);
		devlink_fmsg_string_pair_put(fmsg, "role", f->role);
		devlink_fmsg_string_pair_put(fmsg, "id", f->id);
		devlink_fmsg_bool_pair_put(fmsg, "present",
					   READ_ONCE(f->present));
		devlink_fmsg_obj_nest_end(fmsg);
	}
	mutex_unlock(&mango_dev_lock);
	devlink_fmsg_arr_pair_nest_end(fmsg);
}

static int mango_dev_health_dump(struct devlink_health_reporter *reporter,
				 struct devlink_fmsg *fmsg, void *priv_ctx)
{
	struct mango_dev_health *health =
		mango_dev_health_from_reporter(reporter);

	mutex_lock(&health->record_lock);
	mango_dev_health_dump_fill(health, fmsg, priv_ctx);
	mutex_unlock(&health->record_lock);
	return 0;
}

static int mango_dev_health_diagnose(struct devlink_health_reporter *reporter,
				     struct devlink_fmsg *fmsg)
{
	mango_dev_health_diagnose_fill(mango_dev_health_from_reporter(reporter),
				       fmsg);
	return 0;
}

static int mango_dev_health_recover_op(struct devlink_health_reporter *reporter,
				       void *priv_ctx,
				       struct netlink_ext_ack *extack)
{
	return mango_dev_health_recover(reporter, priv_ctx);
}

static int mango_dev_health_dump_op(struct devlink_health_reporter *reporter,
				    struct devlink_fmsg *fmsg, void *priv_ctx,
				    struct netlink_ext_ack *extack)
{
	return mango_dev_health_dump(reporter, fmsg, priv_ctx);
}

static int
mango_dev_health_diagnose_op(struct devlink_health_reporter *reporter,
			     struct devlink_fmsg *fmsg,
			     struct netlink_ext_ack *extack)
{
	return mango_dev_health_diagnose(reporter, fmsg);
}

static const struct devlink_health_reporter_ops mango_dev_fatal_ops = {
	.name = "fatal",
	.recover = mango_dev_health_recover_op,
	.dump = mango_dev_health_dump_op,
	.diagnose = mango_dev_health_diagnose_op,
#ifdef MANGO_COMPAT_DEVLINK_HEALTH_GRACE_IN_OPS
	.default_graceful_period = MANGO_DEV_HEALTH_GRACE_MS,
#endif
};

static int mango_dev_devlink_info_get(struct devlink *devlink,
				      struct devlink_info_req *req,
				      struct netlink_ext_ack *extack)
{
	struct mango_dev *hw = *(struct mango_dev **)devlink_priv(devlink);
	char bdf[MANGO_DEV_BDF_LEN];
	char addr[MANGO_DEV_BDF_LEN + 5];
	char version[16];
	int err;

	err = mango_compat_devlink_info_driver_name_put(req, "mango");
	if (err)
		return err;

	mango_dev_primary_bdf(hw, bdf, sizeof(bdf));
	snprintf(addr, sizeof(addr), "pcie:%s", bdf);
	if (mango_mgmt_smi_get_fw_version(addr, version, sizeof(version)))
		return 0;

	return devlink_info_version_running_put(
		req, DEVLINK_INFO_VERSION_GENERIC_FW_MGMT, version);
}

static const struct devlink_ops mango_dev_devlink_ops = {
	.info_get = mango_dev_devlink_info_get,
};

static struct bus_type mango_dev_bus_type = {
	.name = "mango_dev",
};

static int mango_dev_anchor_create(struct mango_dev_health *health)
{
	struct platform_device *pdev;
	struct device *dev;
	int ret;

	if (!health->hw->dev)
		return -ENODEV;

	pdev = platform_device_alloc("mango_dev_anchor", PLATFORM_DEVID_NONE);
	if (!pdev)
		return -ENOMEM;

	dev = &pdev->dev;
	dev->bus = &mango_dev_bus_type;
	dev->parent = health->hw->dev;

	ret = dev_set_name(dev, "%s", dev_name(health->hw->dev));
	if (!ret)
		ret = device_add(dev);
	if (ret) {
		platform_device_put(pdev);
		return ret;
	}

	health->anchor = dev;
	return 0;
}

static void mango_dev_anchor_destroy(struct mango_dev_health *health)
{
	if (!health->anchor)
		return;

	device_unregister(health->anchor);
	health->anchor = NULL;
}

int mango_dev_health_init(void)
{
	return bus_register(&mango_dev_bus_type);
}

void mango_dev_health_exit(void)
{
	bus_unregister(&mango_dev_bus_type);
}

void mango_dev_health_create(struct mango_dev *hw)
{
	struct mango_dev_health *health;
	struct devlink *dl;
	int ret;

	if (hw->xport != MANGO_DEV_XPORT_PCI)
		return;

	health = kzalloc(sizeof(*health), GFP_KERNEL);
	if (!health) {
		dev_warn(
			hw->dev,
			"health alloc failed; devlink health and autonomous recovery unavailable\n");
		return;
	}
	health->hw = hw;
	spin_lock_init(&health->fault_lock);
	mutex_init(&health->record_lock);
	INIT_DELAYED_WORK(&health->recover_work, mango_dev_recover_work_fn);
	health->recover_window = jiffies;

	ret = mango_dev_anchor_create(health);
	if (ret) {
		dev_warn(
			hw->dev,
			"devlink anchor unavailable (%d); health unavailable\n",
			ret);
		kfree(health);
		return;
	}

	dl = devlink_alloc(&mango_dev_devlink_ops, sizeof(struct mango_dev *),
			   health->anchor);
	if (!dl) {
		dev_warn(hw->dev, "devlink alloc failed; health unavailable\n");
		mango_dev_anchor_destroy(health);
		kfree(health);
		return;
	}
	*(struct mango_dev **)devlink_priv(dl) = hw;

	health->fatal = mango_compat_devlink_health_reporter_create(
		dl, &mango_dev_fatal_ops, MANGO_DEV_HEALTH_GRACE_MS, health);
	if (IS_ERR_OR_NULL(health->fatal)) {
		dev_err(hw->dev,
			"fatal reporter create failed; autonomous recovery unavailable\n");
		health->fatal = NULL;
	}

	if (mango_compat_devlink_register(dl)) {
		dev_err(hw->dev,
			"devlink register failed; health unavailable\n");
		if (health->fatal)
			devlink_health_reporter_destroy(health->fatal);
		devlink_free(dl);
		mango_dev_anchor_destroy(health);
		kfree(health);
		return;
	}

	health->devlink = dl;
	hw->health = health;
	dev_info(hw->dev, "devlink health at mango_dev/%s\n",
		 dev_name(health->anchor));
}

void mango_dev_health_destroy(struct mango_dev *hw)
{
	struct mango_dev_health *health = hw->health;

	if (!health)
		return;

	devlink_unregister(health->devlink);
	cancel_delayed_work_sync(&health->recover_work);
	if (health->fatal)
		devlink_health_reporter_destroy(health->fatal);
	devlink_free(health->devlink);
	mango_dev_anchor_destroy(health);

	hw->health = NULL;
	mutex_destroy(&health->record_lock);
	kfree(health);
}

void mango_dev_health_stop(struct mango_dev *hw)
{
	struct mango_dev_health *health = hw->health;

	if (!health)
		return;

	spin_lock(&health->fault_lock);
	WRITE_ONCE(health->recover_stopped, true);
	spin_unlock(&health->fault_lock);
}

void mango_dev_health_cancel(struct mango_dev *hw)
{
	if (hw->health)
		cancel_delayed_work_sync(&hw->health->recover_work);
}

void mango_dev_health_note(struct mango_dev *hw, const char *reason,
			   const char *source)
{
	struct mango_dev_health_record *rec;

	mutex_lock(&mango_dev_lock);
	if (hw->health) {
		rec = &hw->health->record;
		mutex_lock(&hw->health->record_lock);
		memset(rec, 0, sizeof(*rec));
		strscpy(rec->reason, reason, sizeof(rec->reason));
		strscpy(rec->source, source, sizeof(rec->source));
		mutex_unlock(&hw->health->record_lock);
	}
	mutex_unlock(&mango_dev_lock);
}

bool mango_dev_report_health(u16 domain, u8 bus, const char *reason,
			     const struct mango_dev_health_detail *detail)
{
	struct mango_dev *hw = mango_dev_find_slot(domain, bus);
	struct mango_dev_health_record *rec;
	struct mango_dev_health *health;
	char msg[MANGO_DEV_REASON_LEN];

	if (!hw || !hw->health || !hw->health->fatal)
		return false;

	health = hw->health;
	rec = &health->record;
	mutex_lock(&health->record_lock);
	memset(rec, 0, sizeof(*rec));
	strscpy(rec->reason, reason ? reason : "unspecified",
		sizeof(rec->reason));
	if (detail) {
		if (detail->source)
			strscpy(rec->source, detail->source,
				sizeof(rec->source));
		if (detail->src_aux)
			strscpy(rec->src_aux, detail->src_aux,
				sizeof(rec->src_aux));
		rec->code = detail->code;
		rec->has_code = detail->has_code;
	}
	strscpy(msg, rec->reason, sizeof(msg));
	mutex_unlock(&health->record_lock);
	mango_dev_fault_arm(health);
	devlink_health_report(health->fatal, msg,
			      detail ? (void *)detail->attach : NULL);
	return true;
}
EXPORT_SYMBOL_GPL(mango_dev_report_health);

#else

int mango_dev_health_init(void)
{
	return 0;
}

void mango_dev_health_exit(void)
{
}

void mango_dev_health_create(struct mango_dev *hw)
{
	if (hw->xport == MANGO_DEV_XPORT_PCI)
		dev_warn(
			hw->dev,
			"kernel has no devlink; health and autonomous recovery unavailable, recover with the node's reset attribute\n");
}

void mango_dev_health_destroy(struct mango_dev *hw)
{
}

void mango_dev_health_stop(struct mango_dev *hw)
{
}

void mango_dev_health_cancel(struct mango_dev *hw)
{
}

void mango_dev_budget_clear(struct mango_dev *hw)
{
}

void mango_dev_fault_evicted(struct mango_dev *hw)
{
}

void mango_dev_fault_settle_evicted(struct mango_dev *hw)
{
}

void mango_dev_health_sync(struct mango_dev *hw)
{
}

void mango_dev_health_note(struct mango_dev *hw, const char *reason,
			   const char *source)
{
}

bool mango_dev_report_health(u16 domain, u8 bus, const char *reason,
			     const struct mango_dev_health_detail *detail)
{
	return false;
}
EXPORT_SYMBOL_GPL(mango_dev_report_health);

#endif
