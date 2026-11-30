/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef MANGO_MGMT_ETHPORT_INTERNAL_H
#define MANGO_MGMT_ETHPORT_INTERNAL_H

#include <linux/bitmap.h>
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/rwsem.h>
#include <linux/seqlock.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/types.h>
#include <linux/workqueue.h>

#include "ethport.h"
#include "contract/smi/smi_abi_v2_kernel.h"
#include "port_api.h"
#include "smi_port.h"
#include "smi_face_files.h"
#include "vocab.h"

struct mango_mgmt_ethport;
struct smi_call_result;
struct smi_ioc_port_set;

enum mango_mgmt_ethport_dir {
	MGMT_ETHPORT_RX,
	MGMT_ETHPORT_TX,
	MGMT_ETHPORT_NDIR,
};

#define MGMT_ETHPORT_FEC_RS (BIT(SMI_PORT_FEC_RS528) | BIT(SMI_PORT_FEC_RS544))

struct mango_mgmt_ethport_place {
	u8 hw_port;
	u8 mac_first_client;
	u8 mac_clients;
	bool lane_cells;
	bool placed;
};

struct mango_mgmt_mac_cell {
	u16 id;
	u16 off;
	u8 width;
	u8 dir;
};

#define MGMT_ETHPORT_MAC_REVISION 0x0

struct mango_mgmt_mac_range {
	u32 start, end;
};

struct mango_mgmt_mac_regs {
	u32 revision;
	const struct mango_mgmt_mac_range *ranges;
	u32 nranges;
};

struct mango_mgmt_mac {
	const char *type;
	u8 desc_type;
	u32 window;
	const struct mango_mgmt_mac_cell *cells;
	u16 ncells;
	u32 cells_rev;
	const struct mango_mgmt_mac_regs *regs;
	u16 nregs;
	bool (*collect)(struct mango_mgmt_ethport *port, void __iomem *win);
	bool (*place)(const struct smi_desc_port *record,
		      struct mango_mgmt_ethport_place *place);
};

extern const struct mango_mgmt_mac mango_mgmt_mac_dcmac;

extern const u8 mango_mgmt_ethport_cell_flags[MGMT_ETHPORT_NCELLS];

enum mango_mgmt_ethport_file_id {
	MGMT_ETHPORT_Q_STORE_EPOCH = MGMT_ETHPORT_NCELLS,
	MGMT_ETHPORT_Q_PUBLICATION_SEQ,
	MGMT_ETHPORT_Q_STATS_AGE_MS,
	MGMT_ETHPORT_Q_STATS_GAPS,
	MGMT_ETHPORT_Q_STATS_LOWER_BOUND,
	MGMT_ETHPORT_E_LINK_DOWN,
	MGMT_ETHPORT_E_LOCAL_FAULT =
		MGMT_ETHPORT_E_LINK_DOWN + SMI_PORT_EV_LOCAL_FAULT,
	MGMT_ETHPORT_E_REMOTE_FAULT =
		MGMT_ETHPORT_E_LINK_DOWN + SMI_PORT_EV_REMOTE_FAULT,
	MGMT_ETHPORT_E_HI_BER = MGMT_ETHPORT_E_LINK_DOWN + SMI_PORT_EV_HI_BER,
	MGMT_ETHPORT_E_FEC_HI_SER =
		MGMT_ETHPORT_E_LINK_DOWN + SMI_PORT_EV_FEC_HI_SER,
	MGMT_ETHPORT_E_REINIT = MGMT_ETHPORT_E_LINK_DOWN + SMI_PORT_EV_REINIT,
	MGMT_ETHPORT_NFILES,
};

#define MGMT_ETHPORT_NEVENTS (MGMT_ETHPORT_NFILES - MGMT_ETHPORT_E_LINK_DOWN)

struct mango_mgmt_ethport_layout {
	u8 nports;
	const struct mango_mgmt_mac *mac;
	u32 max_speed_mbps;
	struct mango_mgmt_ethport_place place[SMI_PORT_MAX];
};

struct mango_mgmt_ethport_key {
	u64 gen;
	u32 reset_seq, config_seq;
	bool ready;
	bool fec_live;
};

enum mango_mgmt_dcmac_ustate {
	MGMT_DCMAC_BASELINE,
	MGMT_DCMAC_RUN,
	MGMT_DCMAC_RESYNC,
};

struct mango_mgmt_dcmac_unit {
	enum mango_mgmt_dcmac_ustate state;
	u64 pre_ns, post_ns;
	u64 cycles;
	u64 cycles_min, cycles_max;
	u64 span_max_ns;
	struct mango_mgmt_ethport_key key;
	u64 mark_ns;
	u64 accept_ns;
	u32 undecided;
};

struct mango_mgmt_dcmac_obs {
	u64 pre_ns, post_ns;
	bool stamp_ok;
	u64 cycles_before_read;
	u64 cycles_after_read;
	bool answered;
	struct mango_mgmt_ethport_key key_before;
	struct mango_mgmt_ethport_key key_after;
	u64 now_ns;
};

enum mango_mgmt_dcmac_verdict {
	MGMT_DCMAC_ACCEPT,
	MGMT_DCMAC_GAP_BOUNDARY,
	MGMT_DCMAC_GAP_KEY,
	MGMT_DCMAC_GAP_UNDECIDED,
	MGMT_DCMAC_GAP_UNREAD,
};

struct mango_mgmt_dcmac_port {
	struct mango_mgmt_dcmac_unit unit[MGMT_ETHPORT_NDIR];
	u64 snap[MGMT_ETHPORT_NCELLS];
	bool mode_bad;
};

struct mango_mgmt_ethport_link {
	bool absent;
	bool up;
	u32 speed_mbps;
	u64 at_ns;
};

struct mango_mgmt_ethport_judged {
	u8 oper;
	bool mac_ready;
	u64 fresh_ns;
	bool readable;
	struct smi_pub_port_status status;
};

struct mango_mgmt_ethport_sample {
	u64 val[MGMT_ETHPORT_NCELLS];
	DECLARE_BITMAP(has, MGMT_ETHPORT_NCELLS);
	u64 publication_seq;
	u64 gaps;
	u64 lower_bound;
	u64 accept_ns;
	struct mango_mgmt_ethport_link link;
	struct mango_mgmt_ethport_judged judged;
	u64 events[MGMT_ETHPORT_NEVENTS];
	bool events_has;
	bool by_status;
	struct smi_desc_port record;
};

struct mango_mgmt_ethport_view {
	bool by_status;
	bool placed;
	u8 oper;
	struct mango_mgmt_ethport_judged judged;
	struct mango_mgmt_ethport_link link;
	int link_err;
	struct smi_desc_port record;
	bool down_has;
	u64 link_downs;
};

struct mango_mgmt_ethport_events {
	u64 base[MGMT_ETHPORT_NEVENTS];
	u32 ref[MGMT_ETHPORT_NEVENTS];
	u32 last[MGMT_ETHPORT_NEVENTS];
	u64 gen;
};

struct mango_mgmt_ethport_file {
	struct device_attribute da;
	const struct mango_mgmt_ethport *port;
	u16 id;
};

struct ethport_session {
	bool has_status;
	u32 status_len;
	bool status_seen;
	u32 seq;
	struct smi_face_state state_file;
	u8 notified_oper;
};

struct ethport_restore {
	bool due;
	u16 waits;
	u32 refused;
};

struct ethport_counters_dir {
	char dir[24];
	struct attribute_group group;
	struct attribute_group event_group;
	struct attribute **attrs;
	struct mango_mgmt_ethport_file *files;
	bool events_made;
};

struct ethport_sset {
	bool fixed;
	u16 count;
	u16 ids[MGMT_ETHPORT_NFILES];
};

struct mango_mgmt_ethport {
	struct mango_mgmt_ethport_set *set;
	struct mango_mgmt_port handle;
	unsigned int nhandles;
	struct mango_mgmt_ethport_place place;
	u64 store_epoch;
	struct mutex lock;
	bool rebase;
	struct mango_mgmt_dcmac_port dcmac;
	struct mango_mgmt_ethport_sample store;
	bool dirty;
	struct mango_mgmt_ethport_events events;
	seqlock_t pub_lock;
	struct mango_mgmt_ethport_sample pub;
	struct ethport_session session;
	struct ethport_restore restore;
	const void *claim_owner;
	struct ethport_counters_dir counters;
	struct ethport_sset sset;
};

static inline bool ethport_cell_open(const struct mango_mgmt_ethport *port,
				     u16 cell)
{
	return !(mango_mgmt_ethport_cell_flags[cell] & MGMT_ETHPORT_F_LANE) ||
	       port->place.lane_cells;
}

#define MGMT_ETHPORT_STATUS_MAX 4096

struct ethport_attach {
	struct pf_dev_struct *pf_dev;
	void __iomem *win;
	u64 gen;
	bool blocked;
	bool armed;
	bool mac_prepared;
	bool rev_seen;
	u32 rev;
	const struct mango_mgmt_mac_regs *regs;
	bool rev_unanswered;
};

struct mango_mgmt_ethport_set {
	struct mango_mgmt_ethport_layout layout;
	const struct mango_mgmt_ethport_layout *fallback_layout;
	struct device *dev;
	struct list_head node;
	struct delayed_work work;
	spinlock_t attach_lock;
	struct ethport_attach attach;
	struct rw_semaphore win_lock;
	struct device_attribute type_attr;
	struct bin_attribute regs_attr;
	bool long_period;
	bool needs_handle;
	struct mutex cfg_lock;
	struct smi_port_config intent[SMI_PORT_MAX];
	u8 scratch[MGMT_ETHPORT_STATUS_MAX];
	struct mango_mgmt_ethport port[];
};

void mango_mgmt_ethport_layout_of(
	struct mango_mgmt_ethport_layout *out,
	const struct mango_mgmt_ethport_layout *fallback,
	struct pf_dev_struct *pf_dev);
bool mango_mgmt_ethport_layout_same(
	const struct mango_mgmt_ethport_layout *layout,
	const struct mango_mgmt_ethport_layout *other);

ssize_t mango_mgmt_ethport_set_regs_read(struct mango_mgmt_ethport_set *set,
					 char *buf, loff_t pos, size_t count);

const char *mango_mgmt_ethport_file_name(unsigned int id);
int mango_mgmt_ethport_value(const struct mango_mgmt_ethport *port,
			     unsigned int id, u64 *val);

bool ethport_sample_value(const struct mango_mgmt_ethport_sample *sample,
			  unsigned int id, u64 *val);

u8 mango_mgmt_ethport_oper(const struct mango_mgmt_ethport *port, u64 now_ns);
void mango_mgmt_ethport_view(const struct mango_mgmt_ethport *port, u64 now_ns,
			     struct mango_mgmt_ethport_view *view);
extern const struct mango_mgmt_port_ops mango_mgmt_ethport_ops;

static inline struct mango_mgmt_ethport *
ethport_of(struct mango_mgmt_port *handle)
{
	return container_of(handle, struct mango_mgmt_ethport, handle);
}

void mango_mgmt_ethport_observe(struct mango_mgmt_ethport *port,
				struct mango_mgmt_ethport_key *key);

bool mango_mgmt_ethport_events_take(struct mango_mgmt_ethport_events *ev,
				    u64 gen, const u32 *counts);

struct mango_mgmt_ethport *ethport_find(struct mango_mgmt_ethport_set *set,
					u32 hw_port);
struct pf_dev_struct *ethport_gate_enter(struct mango_mgmt_ethport_set *set);
void ethport_gate_leave(struct pf_dev_struct *pf_dev);

int mango_mgmt_ethport_port_set(struct mango_mgmt_ethport_set *set,
				const struct smi_ioc_port_set *in,
				struct smi_call_result *out);
typedef int (*ethport_cfg_build_t)(const struct smi_desc_port *record,
				   const void *params,
				   struct smi_port_config *req);
int ethport_std_config(struct mango_mgmt_ethport *port, const void *owner,
		       ethport_cfg_build_t build, const void *params);
int ethport_claim_control(struct mango_mgmt_port *handle, const void *owner);
void ethport_release_control(struct mango_mgmt_port *handle, const void *owner);
void ethport_unclaim(struct mango_mgmt_ethport *port);
bool ethport_speed_stated(u32 speeds, u32 mbps);
void ethport_cfg_init(struct mango_mgmt_ethport_set *set);
void ethport_cfg_fini(struct mango_mgmt_ethport_set *set);
void ethport_restore(struct mango_mgmt_ethport *port);

extern const char
	*const mango_mgmt_ethport_oper_words[SMI_PORT_OPER_DIAGNOSTIC + 1];
void ethport_publish(struct mango_mgmt_ethport *port);
bool ethport_read_link(struct mango_mgmt_ethport *port,
		       struct pf_dev_struct *pf_dev);
bool ethport_all_followed(struct mango_mgmt_ethport_set *set);
bool ethport_all_ready(struct mango_mgmt_ethport_set *set);
bool ethport_run_period(struct mango_mgmt_ethport_set *set);
void ethport_period_work(struct work_struct *work);
void ethport_kick(struct mango_mgmt_ethport_set *set);

int ethport_files_create(struct mango_mgmt_ethport_set *set);
void ethport_files_remove(struct mango_mgmt_ethport_set *set);
void ethport_session_files(struct mango_mgmt_ethport *port);

void mango_mgmt_ethport_set_switch(struct mango_mgmt_ethport_set *set, bool on);

#endif
