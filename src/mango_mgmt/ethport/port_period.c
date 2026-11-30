// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/workqueue.h>

#include "ethport_internal.h"
#include "smi_port.h"
#include "smi_pub_sect.h"
#include "smi_sensor.h"
#include "smi_top.h"

const char *const mango_mgmt_ethport_oper_words[] = {
	[0] = "unknown",
	[SMI_PORT_OPER_UP] = "up",
	[SMI_PORT_OPER_DOWN] = "down",
	[SMI_PORT_OPER_INITIALIZING] = "initializing",
	[SMI_PORT_OPER_RECOVERING] = "recovering",
	[SMI_PORT_OPER_DIAGNOSTIC] = "diagnostic",
};

#define MGMT_ETHPORT_PERIOD_MS 1000
#define MGMT_ETHPORT_PERIOD_LONG_MS 1250
#define MGMT_ETHPORT_FRESH_NS                                                  \
	(3ULL * MGMT_ETHPORT_PERIOD_LONG_MS * NSEC_PER_MSEC)

void ethport_publish(struct mango_mgmt_ethport *port)
{
	port->dirty = false;
	port->store.publication_seq++;
	write_seqlock_bh(&port->pub_lock);
	port->pub = port->store;
	write_sequnlock_bh(&port->pub_lock);
}

bool ethport_read_link(struct mango_mgmt_ethport *port,
		       struct pf_dev_struct *pf_dev)
{
	struct mango_mgmt_ethport_link *link = &port->store.link;
	struct smi_qsfp_status qsfp;
	int ret = smi_pf_dev_qsfp(pf_dev, port->place.hw_port, &qsfp, NULL);

	if (ret && ret != -ENODATA)
		return false;
	link->absent = ret == -ENODATA;
	link->up = !ret && qsfp.link_up;
	link->speed_mbps = ret ? 0 : qsfp.speed_gbps * 1000;
	link->at_ns = ktime_get_boottime_ns();
	return true;
}

static bool ethport_fresh(u64 at_ns, u64 now_ns)
{
	return at_ns &&
	       (at_ns >= now_ns || now_ns - at_ns <= MGMT_ETHPORT_FRESH_NS);
}

bool mango_mgmt_ethport_events_take(struct mango_mgmt_ethport_events *ev,
				    u64 gen, const u32 *counts)
{
	bool start = ev->gen != gen;
	int idx;

	for (idx = 0; !start && idx < MGMT_ETHPORT_NEVENTS; idx++)
		start = counts[idx] < ev->last[idx];
	for (idx = 0; idx < MGMT_ETHPORT_NEVENTS; idx++) {
		if (start) {
			if (ev->gen)
				ev->base[idx] += ev->last[idx] - ev->ref[idx];
			ev->ref[idx] = counts[idx];
		}
		ev->last[idx] = counts[idx];
	}
	ev->gen = gen;
	return start;
}

static void ethport_count(struct mango_mgmt_ethport *port, u64 gen,
			  const struct smi_pub_port_status *status)
{
	struct mango_mgmt_ethport_events *ev = &port->events;
	int idx;

	if (mango_mgmt_ethport_events_take(ev, gen, status->events))
		port->store.gaps++;
	for (idx = 0; idx < MGMT_ETHPORT_NEVENTS; idx++)
		port->store.events[idx] =
			ev->base[idx] + ev->last[idx] - ev->ref[idx];
	port->store.events_has = true;
}

static bool ethport_read_status(struct mango_mgmt_ethport *port,
				struct pf_dev_struct *pf_dev,
				struct mango_mgmt_ethport_key *key)
{
	struct mango_mgmt_ethport_set *set = port->set;
	struct smi_pub_port_status *status = (void *)set->scratch;
	struct mango_mgmt_ethport_judged *judged = &port->store.judged;
	u64 now = ktime_get_boottime_ns();
	struct ethport_session *session = &port->session;
	int ret = smi_port_status(pf_dev, port->place.hw_port, set->scratch,
				  session->status_len);

	if (ret == -ENODATA)
		goto no_judgment;
	if (ret)
		return false;

	if (!session->status_seen || status->prefix.seq != session->seq)
		judged->fresh_ns = now;
	session->status_seen = true;
	session->seq = status->prefix.seq;
	if (smi_port_status_ok(status, sizeof(*status)))
		goto no_judgment;
	judged->readable = true;
	judged->oper = status->oper < ARRAY_SIZE(mango_mgmt_ethport_oper_words)
			       ? status->oper
			       : 0;
	judged->mac_ready = status->mac_ready == 1;
	judged->status = *status;
	key->reset_seq = status->reset_seq;
	key->config_seq = status->config_seq;
	key->ready = judged->mac_ready && ethport_fresh(judged->fresh_ns, now);
	key->fec_live = status->oper == SMI_PORT_OPER_UP &&
			(status->fec == SMI_PORT_FEC_RS528 ||
			 status->fec == SMI_PORT_FEC_RS544);
	ethport_count(port, key->gen, status);
	return true;

no_judgment:
	judged->readable = false;
	judged->oper = 0;
	judged->mac_ready = false;
	return true;
}

void mango_mgmt_ethport_observe(struct mango_mgmt_ethport *port,
				struct mango_mgmt_ethport_key *key)
{
	struct mango_mgmt_ethport_set *set = port->set;
	struct pf_dev_struct *pf_dev;

	spin_lock(&set->attach_lock);
	pf_dev = set->attach.pf_dev;
	key->gen = set->attach.gen;
	spin_unlock(&set->attach_lock);
	key->reset_seq = 0;
	key->config_seq = 0;
	key->ready = false;
	key->fec_live = false;
	if (port->session.status_len && pf_dev &&
	    ethport_read_status(port, pf_dev, key))
		port->dirty = true;
}

void mango_mgmt_ethport_view(const struct mango_mgmt_ethport *port, u64 now_ns,
			     struct mango_mgmt_ethport_view *view)
{
	const struct mango_mgmt_ethport_sample *sample = &port->pub;
	unsigned int seq;

	do {
		seq = read_seqbegin(&port->pub_lock);
		view->by_status = sample->by_status;
		view->placed = port->place.placed;
		view->judged = sample->judged;
		view->link = sample->link;
		view->record = sample->record;
		view->down_has = ethport_sample_value(
			sample, MGMT_ETHPORT_E_LINK_DOWN, &view->link_downs);
	} while (read_seqretry(&port->pub_lock, seq));
	view->oper = ethport_fresh(view->judged.fresh_ns, now_ns)
			     ? view->judged.oper
			     : 0;
	view->link_err = view->link.absent ? -EOPNOTSUPP : 0;
	if (!view->link_err && !ethport_fresh(view->link.at_ns, now_ns))
		view->link_err = -ENODATA;
}

u8 mango_mgmt_ethport_oper(const struct mango_mgmt_ethport *port, u64 now_ns)
{
	struct mango_mgmt_ethport_view view;

	mango_mgmt_ethport_view(port, now_ns, &view);
	return view.oper;
}

bool ethport_all_followed(struct mango_mgmt_ethport_set *set)
{
	unsigned int i;

	for (i = 0; i < set->layout.nports; i++)
		if (!READ_ONCE(set->port[i].session.status_len))
			return false;
	return true;
}

bool ethport_all_ready(struct mango_mgmt_ethport_set *set)
{
	u64 now = ktime_get_boottime_ns();
	unsigned int i, seq;

	if (!ethport_all_followed(set))
		return false;
	for (i = 0; i < set->layout.nports; i++) {
		const struct mango_mgmt_ethport *port = &set->port[i];
		struct mango_mgmt_ethport_judged judged;

		do {
			seq = read_seqbegin(&port->pub_lock);
			judged = port->pub.judged;
		} while (read_seqretry(&port->pub_lock, seq));
		if (!judged.mac_ready || !ethport_fresh(judged.fresh_ns, now))
			return false;
	}
	return true;
}

static u32 ethport_read_revision(struct mango_mgmt_ethport_set *set,
				 void __iomem *win)
{
	const struct mango_mgmt_mac *mac = set->layout.mac;
	const struct mango_mgmt_mac_regs *regs = NULL;
	unsigned int i;
	bool seen;
	u32 rev;

	spin_lock(&set->attach_lock);
	seen = set->attach.rev_seen;
	rev = set->attach.rev;
	spin_unlock(&set->attach_lock);
	if (seen)
		return rev;

	rev = readl(win + MGMT_ETHPORT_MAC_REVISION);
	if (rev == U32_MAX)
		return rev;
	for (i = 0; i < mac->nregs; i++)
		if (mac->regs[i].revision == rev)
			regs = &mac->regs[i];

	spin_lock(&set->attach_lock);
	set->attach.rev = rev;
	set->attach.regs = regs;
	set->attach.rev_seen = true;
	spin_unlock(&set->attach_lock);
	return rev;
}

static bool ethport_observe_all(struct mango_mgmt_ethport_set *set)
{
	struct mango_mgmt_ethport_key key;
	unsigned int i;

	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		mutex_lock(&port->lock);
		mango_mgmt_ethport_observe(port, &key);
		if (port->dirty)
			ethport_publish(port);
		mutex_unlock(&port->lock);
	}
	return ethport_all_ready(set);
}

static bool ethport_may_collect(struct mango_mgmt_ethport_set *set,
				void __iomem *win, bool armed, bool ready)
{
	const struct mango_mgmt_mac *mac = set->layout.mac;
	u32 rev = U32_MAX;
	bool prepared, tell;

	if (!win)
		return false;
	if (ready)
		rev = ethport_read_revision(set, win);
	if (!armed)
		return false;
	spin_lock(&set->attach_lock);
	prepared = set->attach.mac_prepared;
	tell = ready && rev == U32_MAX && !set->attach.rev_unanswered;
	set->attach.rev_unanswered |= tell;
	spin_unlock(&set->attach_lock);
	if (tell)
		dev_warn(
			set->dev,
			"MAC window does not answer: revision reads all ones, read again each period");
	if (prepared)
		return true;
	if (rev == U32_MAX)
		return false;

	prepared = rev == mac->cells_rev;
	spin_lock(&set->attach_lock);
	if (prepared)
		set->attach.mac_prepared = true;
	else
		set->attach.armed = false;
	spin_unlock(&set->attach_lock);
	if (prepared)
		dev_info(set->dev, "port stats armed: %s rev 0x%08x", mac->type,
			 rev);
	else
		dev_warn(
			set->dev,
			"port stats disarmed: %s rev 0x%08x is not the counter table's (0x%x)",
			mac->type, rev, mac->cells_rev);
	return prepared;
}

static void ethport_tell(struct mango_mgmt_ethport *port)
{
	u8 oper = mango_mgmt_ethport_oper(port, ktime_get_boottime_ns());

	if (!port->session.status_len || oper == port->session.notified_oper)
		return;
	port->session.notified_oper = oper;
	smi_face_state_notify(port->set->dev, &port->session.state_file);
}

bool ethport_run_period(struct mango_mgmt_ethport_set *set)
{
	struct pf_dev_struct *pf_dev;
	bool armed, answers, ready, collect, wanted = false;
	void __iomem *win;
	unsigned int i;

	spin_lock(&set->attach_lock);
	pf_dev = set->attach.blocked ? NULL : set->attach.pf_dev;
	win = set->attach.win;
	armed = set->attach.armed;
	spin_unlock(&set->attach_lock);
	if (!pf_dev)
		return false;

	answers = smi_pf_dev_answers(pf_dev);
	ready = answers && ethport_observe_all(set);
	collect = answers && ethport_may_collect(set, win, armed, ready);

	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];
		bool changed = false, link;

		mutex_lock(&port->lock);
		link = answers && port->nhandles && !port->store.by_status;
		if (collect && (!set->needs_handle || port->nhandles))
			changed = set->layout.mac->collect(port, win);
		if (link)
			changed |= ethport_read_link(port, pf_dev);
		if (changed || port->dirty)
			ethport_publish(port);
		wanted |= port->session.status_len || link;
		mutex_unlock(&port->lock);
		ethport_tell(port);
	}
	for (i = 0; i < set->layout.nports; i++) {
		struct mango_mgmt_ethport *port = &set->port[i];

		if (answers && READ_ONCE(port->restore.due))
			ethport_restore(port);
		wanted |= READ_ONCE(port->restore.due);
	}
	return wanted;
}

static void ethport_requeue(struct mango_mgmt_ethport_set *set, bool wanted)
{
	spin_lock(&set->attach_lock);
	if (!set->attach.blocked && wanted) {
		queue_delayed_work(
			system_unbound_wq, &set->work,
			msecs_to_jiffies(set->long_period
						 ? MGMT_ETHPORT_PERIOD_LONG_MS
						 : MGMT_ETHPORT_PERIOD_MS));
		set->long_period = !set->long_period;
	}
	spin_unlock(&set->attach_lock);
}

void ethport_period_work(struct work_struct *work)
{
	struct mango_mgmt_ethport_set *set = container_of(
		to_delayed_work(work), struct mango_mgmt_ethport_set, work);

	ethport_requeue(set, ethport_run_period(set));
}

void ethport_kick(struct mango_mgmt_ethport_set *set)
{
	spin_lock(&set->attach_lock);
	if (set->attach.pf_dev && !set->attach.blocked)
		queue_delayed_work(system_unbound_wq, &set->work, 0);
	spin_unlock(&set->attach_lock);
}
