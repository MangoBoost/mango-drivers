// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/overflow.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/timekeeping.h>

#include "ethport_internal.h"
#include "smi_gate.h"
#include "smi_port.h"
#include "smi_top.h"

const struct mango_mgmt_ethport_layout mango_mgmt_ethport_layout_links = {
	.nports = 2,
	.place = { { 0 }, { 1 } },
};

const struct mango_mgmt_ethport_layout mango_mgmt_ethport_layout_dcmac_2x200g = {
	.nports = 2,
	.mac = &mango_mgmt_mac_dcmac,
	.max_speed_mbps = 200000,
	.place = { { 0, 0, 2 }, { 1, 2, 2 } },
};

#define MGMT_ETHPORT_X_NAME(name, flags) [MGMT_ETHPORT_CELL_##name] = #name,
static const char *const mango_mgmt_ethport_file_names[MGMT_ETHPORT_NFILES] = {
	[MGMT_ETHPORT_Q_STORE_EPOCH] = "store_epoch",
	[MGMT_ETHPORT_Q_PUBLICATION_SEQ] = "publication_seq",
	[MGMT_ETHPORT_Q_STATS_AGE_MS] = "stats_age_ms",
	[MGMT_ETHPORT_Q_STATS_GAPS] = "stats_gaps",
	[MGMT_ETHPORT_Q_STATS_LOWER_BOUND] = "stats_lower_bound",
	[MGMT_ETHPORT_E_LINK_DOWN] = "link_down_events",
	[MGMT_ETHPORT_E_LOCAL_FAULT] = "local_fault_events",
	[MGMT_ETHPORT_E_REMOTE_FAULT] = "remote_fault_events",
	[MGMT_ETHPORT_E_HI_BER] = "hi_ber_events",
	[MGMT_ETHPORT_E_FEC_HI_SER] = "fec_hi_ser_events",
	[MGMT_ETHPORT_E_REINIT] = "reinit_events",
	MGMT_ETHPORT_VOCAB(MGMT_ETHPORT_X_NAME)
};
#undef MGMT_ETHPORT_X_NAME

#define MGMT_ETHPORT_X_FLAGS(name, flags) flags,
const u8 mango_mgmt_ethport_cell_flags[MGMT_ETHPORT_NCELLS] = {
	MGMT_ETHPORT_VOCAB(MGMT_ETHPORT_X_FLAGS)
};
#undef MGMT_ETHPORT_X_FLAGS

static LIST_HEAD(mango_mgmt_ethport_sets);
static DEFINE_MUTEX(mango_mgmt_ethport_sets_lock);

static bool mango_mgmt_ethport_stats_on = true;

static void ethport_sset_fix(struct mango_mgmt_ethport *port)
{
	const struct mango_mgmt_mac *mac = port->set->layout.mac;
	unsigned int i;

	for (i = 0; mac && i < mac->ncells; i++) {
		u16 cell = mac->cells[i].id;

		if ((mango_mgmt_ethport_cell_flags[cell] &
		     MGMT_ETHPORT_F_SSET) &&
		    ethport_cell_open(port, cell))
			port->sset.ids[port->sset.count++] = cell;
	}
	if (port->sset.count) {
		port->sset.ids[port->sset.count++] = MGMT_ETHPORT_Q_STATS_GAPS;
		port->sset.ids[port->sset.count++] =
			MGMT_ETHPORT_Q_STATS_LOWER_BOUND;
	}
	port->sset.fixed = true;
}

static const u32 mango_mgmt_ethport_mbps[] = {
#define MGMT_X(name, bit, mb) [bit] = (mb),
	SMI_PORT_SPEED_LIST(MGMT_X)
#undef MGMT_X
};

bool ethport_speed_stated(u32 speeds, u32 mbps)
{
	unsigned int bit;

	for (bit = 0; bit < ARRAY_SIZE(mango_mgmt_ethport_mbps); bit++)
		if ((speeds & BIT(bit)) && mango_mgmt_ethport_mbps[bit] == mbps)
			return true;
	return false;
}

static u32 ethport_speed_max(const struct smi_desc_port *record)
{
	u32 top = 0;
	unsigned int bit;

	for (bit = 0; bit < ARRAY_SIZE(mango_mgmt_ethport_mbps); bit++)
		if (record->speeds & BIT(bit))
			top = max(top, mango_mgmt_ethport_mbps[bit]);
	return top;
}

void mango_mgmt_ethport_layout_of(
	struct mango_mgmt_ethport_layout *out,
	const struct mango_mgmt_ethport_layout *fallback,
	struct pf_dev_struct *pf_dev)
{
	const struct mango_mgmt_mac *mac = fallback->mac;
	u32 hw_port, i;

	*out = (struct mango_mgmt_ethport_layout){
		.max_speed_mbps = fallback->max_speed_mbps,
	};
	for (hw_port = 0; hw_port < SMI_PORT_MAX; hw_port++) {
		struct mango_mgmt_ethport_place *place =
			&out->place[out->nports];
		const struct smi_desc_port *record =
			smi_port_desc(pf_dev, hw_port);

		if (!record)
			continue;
		out->max_speed_mbps =
			max(out->max_speed_mbps, ethport_speed_max(record));
		place->hw_port = hw_port;
		place->placed = record->mac_kind != SMI_PORT_MAC_NONE;
		if (mac && (record->mac_kind != mac->desc_type ||
			    !mac->place(record, place)))
			mac = NULL;
		out->nports++;
	}
	if (!out->nports) {
		if (!pf_dev || !smi_pf_dev_v2(pf_dev))
			*out = *fallback;
		return;
	}
	out->mac = mac;
	for (i = 0; !mac && i < out->nports; i++) {
		out->place[i].mac_first_client = out->place[i].mac_clients = 0;
		out->place[i].lane_cells = false;
	}
}

bool mango_mgmt_ethport_layout_same(
	const struct mango_mgmt_ethport_layout *layout,
	const struct mango_mgmt_ethport_layout *other)
{
	return layout->nports == other->nports && layout->mac == other->mac &&
	       layout->max_speed_mbps == other->max_speed_mbps &&
	       !memcmp(layout->place, other->place,
		       layout->nports * sizeof(layout->place[0]));
}

struct mango_mgmt_ethport *ethport_find(struct mango_mgmt_ethport_set *set,
					u32 hw_port)
{
	unsigned int i;

	for (i = 0; i < set->layout.nports; i++)
		if (set->port[i].place.hw_port == hw_port)
			return &set->port[i];
	return NULL;
}

static void ethport_set_free(struct mango_mgmt_ethport_set *set)
{
	ethport_cfg_fini(set);
	kfree(set);
}

struct mango_mgmt_ethport_set *
mango_mgmt_ethport_set_create(struct device *dev,
			      const struct mango_mgmt_ethport_layout *fallback,
			      struct pf_dev_struct *pf_dev, bool needs_handle)
{
	struct mango_mgmt_ethport_layout layout;
	struct mango_mgmt_ethport_set *set;
	unsigned int i;
	int ret;

	mango_mgmt_ethport_layout_of(&layout, fallback, pf_dev);
	if (fallback->mac && !layout.mac)
		dev_warn(dev,
			 "Port records place a MAC %s cannot run: no counters",
			 fallback->mac->type);

	set = kzalloc(struct_size(set, port, layout.nports), GFP_KERNEL);
	if (!set)
		return ERR_PTR(-ENOMEM);
	set->layout = layout;
	set->fallback_layout = fallback;
	set->dev = dev;
	set->needs_handle = needs_handle;
	spin_lock_init(&set->attach_lock);
	init_rwsem(&set->win_lock);
	INIT_DELAYED_WORK(&set->work, ethport_period_work);
	ethport_cfg_init(set);

	for (i = 0; i < layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		port->set = set;
		port->handle.ops = &mango_mgmt_ethport_ops;
		port->place = layout.place[i];
		mutex_init(&port->lock);
		seqlock_init(&port->pub_lock);
		do
			port->store_epoch = get_random_u64();
		while (!port->store_epoch);
		port->store.publication_seq = 1;
		port->pub = port->store;
		port->rebase = true;
	}

	ret = ethport_files_create(set);
	if (ret) {
		ethport_set_free(set);
		return ERR_PTR(ret);
	}

	mutex_lock(&mango_mgmt_ethport_sets_lock);
	list_add(&set->node, &mango_mgmt_ethport_sets);
	mutex_unlock(&mango_mgmt_ethport_sets_lock);
	return set;
}

void mango_mgmt_ethport_set_destroy(struct mango_mgmt_ethport_set *set)
{
	unsigned int i;

	if (!set)
		return;
	for (i = 0; i < set->layout.nports; i++)
		WARN_ON(set->port[i].nhandles);
	mutex_lock(&mango_mgmt_ethport_sets_lock);
	list_del(&set->node);
	mutex_unlock(&mango_mgmt_ethport_sets_lock);

	mango_mgmt_ethport_set_detach(set);
	ethport_files_remove(set);
	ethport_set_free(set);
}

static void ethport_bind_status(struct mango_mgmt_ethport *port,
				struct pf_dev_struct *pf_dev)
{
	struct ethport_session *session = &port->session;
	u32 hw_port = port->place.hw_port;
	int len = smi_port_status_len(pf_dev, hw_port);
	bool fits = len > 0 && len <= MGMT_ETHPORT_STATUS_MAX;

	lockdep_assert_held(&port->lock);
	if (len >= 0 && !fits)
		dev_warn(
			port->set->dev,
			"hw_port %u: PortStatus of %d B out of reach: not followed, MAC window shut",
			hw_port, len);
	session->has_status = len >= 0;
	session->status_len = fits ? len : 0;
	WRITE_ONCE(port->restore.due, session->has_status);
	port->restore.waits = 0;
	port->restore.refused = 0;
}

static void ethport_bind_record(struct mango_mgmt_ethport *port,
				struct pf_dev_struct *pf_dev)
{
	struct ethport_session *session = &port->session;
	struct smi_desc_port record = { 0 };
	const struct smi_desc_port *desc;

	lockdep_assert_held(&port->lock);
	desc = smi_port_desc(pf_dev, port->place.hw_port);
	if (desc)
		record = *desc;
	if (port->store.by_status != session->has_status ||
	    memcmp(&port->store.record, &record, sizeof(record))) {
		port->store.by_status = session->has_status;
		port->store.record = record;
		ethport_publish(port);
	}
}

static bool ethport_arm(struct mango_mgmt_ethport_set *set, bool on)
{
	set->attach.armed = on && set->attach.pf_dev && set->attach.win &&
			    !set->attach.blocked;
	return set->attach.armed;
}

static bool ethport_join(struct mango_mgmt_ethport_set *set,
			 struct pf_dev_struct *pf_dev, void __iomem *win,
			 u64 len, const bool *on)
{
	struct mango_mgmt_ethport_layout layout;
	const struct mango_mgmt_mac *mac;
	bool has_handle = false, follows = false, due = false;
	unsigned int i;

	if (!set || !smi_pf_dev_answers(pf_dev))
		return false;
	mango_mgmt_ethport_layout_of(&layout, set->fallback_layout, pf_dev);
	if (!mango_mgmt_ethport_layout_same(&layout, &set->layout)) {
		dev_warn(set->dev, "port layout changed: rebind to take it");
		return false;
	}
	mac = set->layout.mac;
	if (mac && win && len < mac->window) {
		dev_warn(set->dev, "MAC window 0x%llx < %s register space 0x%x",
			 len, mac->type, mac->window);
		win = NULL;
	}
	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		mutex_lock(&port->lock);
		port->rebase = true;
		ethport_bind_status(port, pf_dev);
		ethport_bind_record(port, pf_dev);
		mutex_unlock(&port->lock);
		if (port->session.has_status)
			ethport_session_files(port);
		follows |= port->session.status_len != 0;
		due |= READ_ONCE(port->restore.due);
	}

	spin_lock(&set->attach_lock);
	set->attach.pf_dev = pf_dev;
	set->attach.win = mac ? win : NULL;
	set->attach.gen++;
	set->attach.blocked = false;
	set->attach.mac_prepared = false;
	set->attach.rev_seen = false;
	set->attach.rev_unanswered = false;
	set->attach.regs = NULL;
	ethport_arm(set, READ_ONCE(*on));
	spin_unlock(&set->attach_lock);

	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		mutex_lock(&port->lock);
		has_handle |= port->nhandles;
		mutex_unlock(&port->lock);
	}
	return has_handle || follows || due;
}

void mango_mgmt_ethport_set_attach(struct mango_mgmt_ethport_set *set,
				   struct pf_dev_struct *pf_dev,
				   void __iomem *win, u64 len)
{
	if (ethport_join(set, pf_dev, win, len, &mango_mgmt_ethport_stats_on))
		ethport_kick(set);
}

void mango_mgmt_ethport_set_block(struct mango_mgmt_ethport_set *set)
{
	if (!set)
		return;
	spin_lock(&set->attach_lock);
	set->attach.blocked = true;
	spin_unlock(&set->attach_lock);
}

void mango_mgmt_ethport_set_detach(struct mango_mgmt_ethport_set *set)
{
	unsigned int i;

	if (!set)
		return;
	mango_mgmt_ethport_set_block(set);
	cancel_delayed_work_sync(&set->work);

	down_write(&set->win_lock);
	spin_lock(&set->attach_lock);
	set->attach.pf_dev = NULL;
	set->attach.win = NULL;
	set->attach.armed = false;
	spin_unlock(&set->attach_lock);
	up_write(&set->win_lock);

	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		smi_face_state_remove(set->dev, &port->session.state_file);
		mutex_lock(&port->lock);
		port->session = (struct ethport_session){ 0 };
		if (port->store.judged.fresh_ns) {
			port->store.judged =
				(struct mango_mgmt_ethport_judged){ 0 };
			ethport_publish(port);
		}
		mutex_unlock(&port->lock);
	}
}

struct pf_dev_struct *ethport_gate_enter(struct mango_mgmt_ethport_set *set)
{
	struct pf_dev_struct *pf_dev;

	spin_lock(&set->attach_lock);
	pf_dev = smi_pf_dev_get(set->attach.pf_dev);
	spin_unlock(&set->attach_lock);
	if (pf_dev && smi_gate_enter(pf_dev, false)) {
		put_pf_dev_entry(pf_dev);
		pf_dev = NULL;
	}
	return pf_dev;
}

void ethport_gate_leave(struct pf_dev_struct *pf_dev)
{
	smi_gate_exit(pf_dev, false);
	put_pf_dev_entry(pf_dev);
}

const char *mango_mgmt_ethport_file_name(unsigned int id)
{
	return id < MGMT_ETHPORT_NFILES ? mango_mgmt_ethport_file_names[id]
					: NULL;
}

bool ethport_sample_value(const struct mango_mgmt_ethport_sample *sample,
			  unsigned int id, u64 *val)
{
	switch (id) {
	case MGMT_ETHPORT_Q_PUBLICATION_SEQ:
		*val = sample->publication_seq;
		return true;
	case MGMT_ETHPORT_Q_STATS_GAPS:
		*val = sample->gaps;
		return true;
	case MGMT_ETHPORT_Q_STATS_LOWER_BOUND:
		*val = sample->lower_bound;
		return true;
	default:
		break;
	}
	if (id >= MGMT_ETHPORT_E_LINK_DOWN) {
		*val = sample->events[id - MGMT_ETHPORT_E_LINK_DOWN];
		return sample->events_has;
	}
	if (id >= MGMT_ETHPORT_NCELLS) {
		*val = 0;
		return false;
	}
	*val = sample->val[id];
	return test_bit(id, sample->has);
}

int mango_mgmt_ethport_value(const struct mango_mgmt_ethport *port,
			     unsigned int id, u64 *val)
{
	bool age = id == MGMT_ETHPORT_Q_STATS_AGE_MS;
	u64 sampled, accept_ns;
	unsigned int seq;
	bool has;

	if (id >= MGMT_ETHPORT_NFILES)
		return -EINVAL;
	if (id == MGMT_ETHPORT_Q_STORE_EPOCH) {
		*val = port->store_epoch;
		return 0;
	}

	do {
		seq = read_seqbegin(&port->pub_lock);
		accept_ns = port->pub.accept_ns;
		has = age ? accept_ns != 0
			  : ethport_sample_value(&port->pub, id, &sampled);
	} while (read_seqretry(&port->pub_lock, seq));

	if (!has)
		return -ENODATA;
	if (age)
		sampled = div_u64(ktime_get_boottime_ns() - accept_ns,
				  NSEC_PER_MSEC);
	*val = sampled;
	return 0;
}

int mango_mgmt_ethport_host_set(struct pf_dev_struct *pf_dev,
				const struct smi_ioc_port_set *in,
				struct smi_call_result *out)
{
	struct mango_mgmt_ethport_set *set, *found = NULL;

	mutex_lock(&mango_mgmt_ethport_sets_lock);
	list_for_each_entry (set, &mango_mgmt_ethport_sets, node) {
		spin_lock(&set->attach_lock);
		if (set->attach.pf_dev == pf_dev)
			found = set;
		spin_unlock(&set->attach_lock);
		if (found)
			break;
	}
	mutex_unlock(&mango_mgmt_ethport_sets_lock);
	return found ? mango_mgmt_ethport_port_set(found, in, out)
		     : -EOPNOTSUPP;
}

static struct mango_mgmt_ethport *
ethport_hold(struct mango_mgmt_ethport_set *set, u32 hw_port, bool *first)
{
	struct mango_mgmt_ethport *port = ethport_find(set, hw_port);

	if (!port)
		return NULL;
	mutex_lock(&port->lock);
	*first = !port->nhandles++;
	if (!port->sset.fixed)
		ethport_sset_fix(port);
	mutex_unlock(&port->lock);
	return port;
}

static struct mango_mgmt_port *ethport_hand_out(struct mango_mgmt_ethport *port,
						bool first)
{
	struct pf_dev_struct *pf_dev;

	if (!port)
		return ERR_PTR(-ENODEV);
	if (!first)
		return &port->handle;
	pf_dev = ethport_gate_enter(port->set);
	if (pf_dev) {
		mutex_lock(&port->lock);
		if (!port->store.by_status && ethport_read_link(port, pf_dev))
			ethport_publish(port);
		mutex_unlock(&port->lock);
		ethport_gate_leave(pf_dev);
	}
	ethport_kick(port->set);
	return &port->handle;
}

struct mango_mgmt_port *mango_mgmt_port_get(const char *mgmt_addr, u32 hw_port)
{
	struct mango_mgmt_ethport *port = NULL;
	struct mango_mgmt_ethport_set *set;
	struct smi_addr addr;
	bool first = false;

	if (smi_addr_parse(mgmt_addr, &addr))
		return ERR_PTR(-ENODEV);
	mutex_lock(&mango_mgmt_ethport_sets_lock);
	list_for_each_entry (set, &mango_mgmt_ethport_sets, node)
		if (smi_addr_holds(&addr, set->dev)) {
			port = ethport_hold(set, hw_port, &first);
			break;
		}
	mutex_unlock(&mango_mgmt_ethport_sets_lock);
	return ethport_hand_out(port, first);
}
EXPORT_SYMBOL_GPL(mango_mgmt_port_get);

void mango_mgmt_port_put(struct mango_mgmt_port *handle)
{
	struct mango_mgmt_ethport *port;

	if (IS_ERR_OR_NULL(handle))
		return;
	port = ethport_of(handle);
	mutex_lock(&port->set->cfg_lock);
	mutex_lock(&port->lock);
	if (!WARN_ON(!port->nhandles) && !--port->nhandles) {
		if (port->set->needs_handle)
			port->rebase = true;
		ethport_unclaim(port);
	}
	mutex_unlock(&port->lock);
	mutex_unlock(&port->set->cfg_lock);
}
EXPORT_SYMBOL_GPL(mango_mgmt_port_put);

void mango_mgmt_ethport_set_switch(struct mango_mgmt_ethport_set *set, bool on)
{
	spin_lock(&set->attach_lock);
	if (ethport_arm(set, on))
		mod_delayed_work(system_unbound_wq, &set->work, 0);
	spin_unlock(&set->attach_lock);
}

static int ethport_stats_set(const char *val, const struct kernel_param *kp)
{
	struct mango_mgmt_ethport_set *set;
	bool on;
	int ret = kstrtobool(val, &on);

	if (ret)
		return ret;
	mutex_lock(&mango_mgmt_ethport_sets_lock);
	WRITE_ONCE(mango_mgmt_ethport_stats_on, on);
	list_for_each_entry (set, &mango_mgmt_ethport_sets, node)
		mango_mgmt_ethport_set_switch(set, on);
	mutex_unlock(&mango_mgmt_ethport_sets_lock);
	return 0;
}

static const struct kernel_param_ops mango_mgmt_ethport_stats_ops = {
	.set = ethport_stats_set,
	.get = param_get_bool,
};
module_param_cb(port_stats, &mango_mgmt_ethport_stats_ops,
		&mango_mgmt_ethport_stats_on, 0644);
MODULE_PARM_DESC(
	port_stats,
	"Collect a card's port counters once its MAC is up (default 1); 0 stops every card's collection; a new attach follows it");
