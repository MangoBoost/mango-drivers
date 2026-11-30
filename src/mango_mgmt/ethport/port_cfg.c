// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "ethport_internal.h"
#include "smi_pub_sect.h"
#include "smi_rpc.h"
#include "smi_top.h"
#include "smi_uapi_v2.h"
#include "smi_verb.h"

#define MGMT_ETHPORT_CFG_CLAIMED                                               \
	(SMI_PORT_CFG_FEC | SMI_PORT_CFG_PAUSE | SMI_PORT_CFG_SPEED)

#define MGMT_ETHPORT_CFG_WAIT_WARN 10

#define MGMT_ETHPORT_SLOT_LEN 32

struct mango_mgmt_ethport_intents {
	struct list_head node;
	char slot[MGMT_ETHPORT_SLOT_LEN];
	struct smi_port_config intent[SMI_PORT_MAX];
};

static LIST_HEAD(mango_mgmt_ethport_intents_all);
static DEFINE_MUTEX(mango_mgmt_ethport_intents_lock);

static void ethport_intents_slot(struct device *dev, char *buf, size_t len)
{
	if (dev_is_pci(dev)) {
		struct pci_dev *pdev = to_pci_dev(dev);

		snprintf(buf, len, "pci %04x:%02x", pci_domain_nr(pdev->bus),
			 pdev->bus->number);
	} else {
		strscpy(buf, dev_name(dev), len);
	}
}

static struct mango_mgmt_ethport_intents *ethport_intents_find(const char *slot)
{
	struct mango_mgmt_ethport_intents *entry;

	lockdep_assert_held(&mango_mgmt_ethport_intents_lock);
	list_for_each_entry (entry, &mango_mgmt_ethport_intents_all, node)
		if (!strcmp(entry->slot, slot))
			return entry;
	return NULL;
}

static void ethport_intents_load(struct mango_mgmt_ethport_set *set)
{
	struct mango_mgmt_ethport_intents *entry;
	char slot[MGMT_ETHPORT_SLOT_LEN];

	ethport_intents_slot(set->dev, slot, sizeof(slot));
	mutex_lock(&mango_mgmt_ethport_intents_lock);
	entry = ethport_intents_find(slot);
	if (entry)
		memcpy(set->intent, entry->intent, sizeof(set->intent));
	mutex_unlock(&mango_mgmt_ethport_intents_lock);
}

static void ethport_intents_save(const struct mango_mgmt_ethport_set *set)
{
	struct mango_mgmt_ethport_intents *entry;
	char slot[MGMT_ETHPORT_SLOT_LEN];
	bool any_intent = false;
	unsigned int i;

	for (i = 0; i < SMI_PORT_MAX; i++)
		any_intent |= set->intent[i].change != 0;
	ethport_intents_slot(set->dev, slot, sizeof(slot));

	mutex_lock(&mango_mgmt_ethport_intents_lock);
	entry = ethport_intents_find(slot);
	if (!entry && any_intent) {
		entry = kzalloc(sizeof(*entry), GFP_KERNEL);
		if (entry) {
			strscpy(entry->slot, slot, sizeof(entry->slot));
			list_add(&entry->node, &mango_mgmt_ethport_intents_all);
		}
	}
	if (entry && any_intent) {
		memcpy(entry->intent, set->intent, sizeof(entry->intent));
	} else if (entry) {
		list_del(&entry->node);
		kfree(entry);
	}
	mutex_unlock(&mango_mgmt_ethport_intents_lock);
}

void mango_mgmt_ethport_intents_free(void)
{
	struct mango_mgmt_ethport_intents *entry, *next;

	mutex_lock(&mango_mgmt_ethport_intents_lock);
	list_for_each_entry_safe (entry, next, &mango_mgmt_ethport_intents_all,
				  node) {
		list_del(&entry->node);
		kfree(entry);
	}
	mutex_unlock(&mango_mgmt_ethport_intents_lock);
}

static void ethport_record_intent_locked(struct mango_mgmt_ethport *port,
					 const struct smi_port_config *req)
{
	struct smi_port_config *intent =
		&port->set->intent[port->place.hw_port];
	u32 fields = req->change & MGMT_ETHPORT_CFG_CLAIMED;

	lockdep_assert_held(&port->set->cfg_lock);
	if (fields & SMI_PORT_CFG_FEC)
		intent->cfg.fec = req->cfg.fec;
	if (fields & SMI_PORT_CFG_PAUSE)
		intent->cfg.pause = req->cfg.pause;
	if (fields & SMI_PORT_CFG_SPEED)
		intent->cfg.speed_mbps = req->cfg.speed_mbps;
	intent->change |= fields;
	port->restore.refused &= ~fields;
}

static u32 ethport_intent_diff(const struct smi_port_config *req,
			       const struct smi_pub_port_status *head)
{
	const struct smi_port_cfg *want = &req->cfg, *in_force = &head->cfg;

	return req->change &
	       ((want->admin != in_force->admin ? SMI_PORT_CFG_ADMIN : 0) |
		(want->fec != in_force->fec ? SMI_PORT_CFG_FEC : 0) |
		(want->pause != in_force->pause ? SMI_PORT_CFG_PAUSE : 0) |
		(want->speed_mbps != in_force->speed_mbps ? SMI_PORT_CFG_SPEED
							  : 0));
}

static bool ethport_cfg_unsure(const struct smi_verb_ans *ans)
{
	return ans->attempt.sent && (!ans->attempt.answered || ans->data_lost ||
				     (SMI_V2_STATUS_TIMEOUT == ans->status));
}

static int ethport_cfg_send(struct mango_mgmt_ethport *port,
			    struct pf_dev_struct *pf_dev,
			    const struct smi_port_config *req,
			    struct smi_verb_ans *ans)
{
	const int ret =
		smi_port_config(pf_dev, port->place.hw_port, req, false, ans);

	if (ethport_cfg_unsure(ans))
		WRITE_ONCE(port->restore.due, true);
	return ret ? ret : smi_port_errno(ans->status, ans->reason);
}

static int ethport_cfg_enter(struct mango_mgmt_ethport *port, const void *owner,
			     u32 fields, struct pf_dev_struct **pf_dev)
{
	struct mango_mgmt_ethport_set *set = port->set;

	if (mutex_lock_interruptible(&set->cfg_lock))
		return -EINTR;
	if (owner ? port->claim_owner != owner
		  : port->claim_owner && (fields & MGMT_ETHPORT_CFG_CLAIMED)) {
		mutex_unlock(&set->cfg_lock);
		return -EACCES;
	}
	*pf_dev = ethport_gate_enter(set);
	if (*pf_dev)
		return 0;
	mutex_unlock(&set->cfg_lock);
	return -ENODEV;
}

static void ethport_cfg_exit(struct mango_mgmt_ethport *port,
			     struct pf_dev_struct *pf_dev, bool unsure)
{
	ethport_gate_leave(pf_dev);
	mutex_unlock(&port->set->cfg_lock);
	if (unsure)
		ethport_kick(port->set);
}

static void ethport_config_stamp(struct smi_port_config *req,
				 const struct smi_pub_port_status *head)
{
	req->expected_config_seq = head->config_seq;
	req->expected_module_epoch = head->module_epoch;
}

static bool ethport_cfg_stated(const struct smi_desc_port *record,
			       const struct smi_port_cfg *cfg, u32 fields)
{
	if ((fields & SMI_PORT_CFG_SPEED) &&
	    !ethport_speed_stated(record->speeds, cfg->speed_mbps))
		return false;
	if ((fields & SMI_PORT_CFG_PAUSE) && (cfg->pause & ~record->pause))
		return false;
	if ((fields & SMI_PORT_CFG_FEC) &&
	    ((cfg->fec >= 32) || !(record->fec_mask & BIT(cfg->fec))))
		return false;
	return !(fields & SMI_PORT_CFG_ADMIN) || (cfg->admin <= 1);
}

static int ethport_set_req(const struct smi_desc_port *record,
			   const void *params, struct smi_port_config *req)
{
	const struct smi_ioc_port_set *in = params;

	req->change = in->mask;
	if (in->mask & SMI_PORT_SET_ADMIN)
		req->cfg.admin = in->admin;
	if (in->mask & SMI_PORT_SET_FEC)
		req->cfg.fec = in->fec;
	if (in->mask & SMI_PORT_SET_PAUSE)
		req->cfg.pause = in->pause;
	if (in->mask & SMI_PORT_SET_SPEED)
		req->cfg.speed_mbps = in->speed_mbps;
	req->expected_config_seq = in->expected_config_seq;
	req->expected_module_epoch = in->expected_module_epoch;
	return 0;
}

static int ethport_read_status_head(struct mango_mgmt_ethport *port,
				    struct pf_dev_struct *pf_dev,
				    struct smi_pub_port_status *head)
{
	int ret;

	if (!port->place.placed)
		return -ENOENT;
	ret = smi_port_status_head(pf_dev, port->place.hw_port, head);
	if (ret)
		return ret;
	if (smi_port_status_ok(head, sizeof(*head)))
		return -ENODATA;
	return head->config_seq & 1 ? -EBUSY : 0;
}

static int ethport_cfg_run(struct mango_mgmt_ethport *port, const void *owner,
			   u32 fields, ethport_cfg_build_t build,
			   const void *params, struct smi_call_result *answer)
{
	const struct smi_desc_port *record;
	struct smi_pub_port_status head;
	struct smi_port_config req, wire;
	struct smi_verb_ans ans = { 0 };
	struct pf_dev_struct *pf_dev;
	bool unsure = false;
	int ret;

	ret = ethport_cfg_enter(port, owner, fields, &pf_dev);
	if (ret)
		return ret;
	record = smi_port_desc(pf_dev, port->place.hw_port);
	if (!record) {
		ret = -EOPNOTSUPP;
		goto out;
	}
	ret = ethport_read_status_head(port, pf_dev, &head);
	if (ret == -EMSGSIZE || ret == -ENOENT)
		ret = -ENODATA;
	if (ret)
		goto out;
	req = (struct smi_port_config){ .cfg = head.cfg };
	ethport_config_stamp(&req, &head);
	ret = build(record, params, &req);
	if (!ret && !ethport_cfg_stated(record, &req.cfg, req.change))
		ret = -EINVAL;
	if (ret)
		goto out;
	wire = req;
	wire.change = ethport_intent_diff(&req, &head);
	if (answer) {
		ret = smi_port_config(pf_dev, port->place.hw_port, &wire, true,
				      &ans);
		ret = smi_call_result_of(ret, &ans, 0, answer);
	} else if (wire.change) {
		ret = ethport_cfg_send(port, pf_dev, &wire, &ans);
		unsure = ethport_cfg_unsure(&ans);
	}
	if (!answer && (!ret || unsure))
		ethport_record_intent_locked(port, &req);
out:
	ethport_cfg_exit(port, pf_dev, unsure);
	return ret;
}

int ethport_std_config(struct mango_mgmt_ethport *port, const void *owner,
		       ethport_cfg_build_t build, const void *params)
{
	if (!owner)
		return -EACCES;
	return ethport_cfg_run(port, owner, 0, build, params, NULL);
}

int mango_mgmt_ethport_port_set(struct mango_mgmt_ethport_set *set,
				const struct smi_ioc_port_set *in,
				struct smi_call_result *out)
{
	struct mango_mgmt_ethport *port = ethport_find(set, in->hw_port);

	if (!port || (in->mask & ~SMI_PORT_SET_ALL) ||
	    memchr_inv(in->rsvd, 0, sizeof(in->rsvd)))
		return -EINVAL;
	return ethport_cfg_run(port, NULL, in->mask, ethport_set_req, in, out);
}

int ethport_claim_control(struct mango_mgmt_port *handle, const void *owner)
{
	struct mango_mgmt_ethport *port = ethport_of(handle);
	int ret = 0;

	mutex_lock(&port->set->cfg_lock);
	if (port->claim_owner)
		ret = -EBUSY;
	else
		port->claim_owner = owner;
	mutex_unlock(&port->set->cfg_lock);
	return ret;
}

void ethport_release_control(struct mango_mgmt_port *handle, const void *owner)
{
	struct mango_mgmt_ethport *port = ethport_of(handle);

	mutex_lock(&port->set->cfg_lock);
	if (port->claim_owner == owner)
		port->claim_owner = NULL;
	mutex_unlock(&port->set->cfg_lock);
}

void ethport_unclaim(struct mango_mgmt_ethport *port)
{
	lockdep_assert_held(&port->set->cfg_lock);
	lockdep_assert_held(&port->lock);
	if (!port->claim_owner)
		return;
	dev_warn_once(
		port->set->dev,
		"hw_port %u: control claim left by its last handle: cleared",
		port->place.hw_port);
	port->claim_owner = NULL;
}

void ethport_cfg_init(struct mango_mgmt_ethport_set *set)
{
	mutex_init(&set->cfg_lock);
	ethport_intents_load(set);
}

void ethport_cfg_fini(struct mango_mgmt_ethport_set *set)
{
	ethport_intents_save(set);
	mutex_destroy(&set->cfg_lock);
}

static bool ethport_refused_for_good(const struct smi_verb_ans *ans)
{
	if (!ans->attempt.sent)
		return ans->attempt.refused;
	if (!ans->attempt.answered || ans->data_lost)
		return false;
	switch (ans->status) {
	case SMI_V2_STATUS_INVALID_VALUE:
	case SMI_V2_STATUS_BAD_OPCODE:
	case SMI_V2_STATUS_BAD_LENGTH:
	case SMI_V2_STATUS_BAD_FIELD:
	case SMI_V2_STATUS_OUT_OF_SERVICE:
		return true;
	default:
		return false;
	}
}

static bool ethport_restore_step_locked(struct mango_mgmt_ethport *port,
					struct pf_dev_struct *pf_dev,
					const struct smi_pub_port_status *head)
{
	struct mango_mgmt_ethport_set *set = port->set;
	u32 hw_port = port->place.hw_port, diff;
	struct smi_verb_ans ans = { 0 };
	struct smi_port_config req;
	int ret;

	lockdep_assert_held(&set->cfg_lock);
	req = set->intent[hw_port];
	diff = ethport_intent_diff(&req, head) & ~port->restore.refused;
	if (!diff)
		return true;
	req.change = diff;
	ethport_config_stamp(&req, head);
	ret = ethport_cfg_send(port, pf_dev, &req, &ans);
	if (ret && !ethport_refused_for_good(&ans)) {
		if (port->restore.waits < MGMT_ETHPORT_CFG_WAIT_WARN &&
		    ++port->restore.waits == MGMT_ETHPORT_CFG_WAIT_WARN)
			dev_warn(
				set->dev,
				"hw_port %u: setting 0x%x still waits for the card (%d)",
				hw_port, req.change, ret);
		return false;
	}
	if (ret) {
		port->restore.refused |= req.change;
		dev_warn(
			set->dev,
			"hw_port %u: setting 0x%x not taken again (%d): kept for the next attach",
			hw_port, req.change, ret);
	} else {
		dev_info(set->dev, "hw_port %u: setting 0x%x taken again",
			 hw_port, req.change);
	}
	return true;
}

void ethport_restore(struct mango_mgmt_ethport *port)
{
	struct mango_mgmt_ethport_set *set = port->set;
	struct smi_pub_port_status head;
	struct pf_dev_struct *pf_dev;
	int ret;

	if (!mutex_trylock(&set->cfg_lock))
		return;
	if (!set->intent[port->place.hw_port].change) {
		WRITE_ONCE(port->restore.due, false);
		goto unlock;
	}
	pf_dev = ethport_gate_enter(set);
	if (pf_dev) {
		ret = ethport_read_status_head(port, pf_dev, &head);
		if (ret == -EOPNOTSUPP || ret == -EMSGSIZE || ret == -ENOENT ||
		    (!ret && ethport_restore_step_locked(port, pf_dev, &head)))
			WRITE_ONCE(port->restore.due, false);
		ethport_gate_leave(pf_dev);
	}
unlock:
	mutex_unlock(&set->cfg_lock);
}
