// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _SMI_TRANSPORT_H_
#define _SMI_TRANSPORT_H_

#include <linux/jiffies.h>
#include <linux/minmax.h>
#include <linux/types.h>
#include <linux/wait.h>

#include "fw_if.h"
#include "smi_boot.h"

struct smi_transport;

struct smi_transport_res {
	void __iomem *queue_base;
	uint32_t queue_len;
	void __iomem *payload_base;
	uint32_t payload_len;
	const bool *stop;
};
struct device;
struct smi_fw_version;

enum smi_region_type {
	SMI_REGION_DATA,
};

struct smi_transport *smi_transport_create(struct device *dev, FW_IF_TYPE type,
					   const struct smi_transport_res *res);

FW_IF_CFG *smi_transport_get_fal(struct smi_transport *tp);

struct device *smi_transport_dev(struct smi_transport *tp);

FW_IF_TYPE smi_transport_type(struct smi_transport *tp);

bool smi_transport_region_pa(struct smi_transport *tp, uint64_t *out);

int fw_if_err_to_errno(uint32_t err);

void smi_transport_set_halted(struct smi_transport *tp, bool halted);

bool smi_transport_halted(struct smi_transport *tp);

bool smi_transport_stopping(struct smi_transport *tp);
bool smi_transport_ending(struct smi_transport *tp);
#define SMI_STOP_POLL_MS (100)

static inline unsigned long smi_jiffies_left(unsigned long now,
					     unsigned long deadline)
{
	return time_before(now, deadline) ? deadline - now : 0;
}

static inline unsigned long smi_wait_left(unsigned long now,
					  unsigned long deadline)
{
	return min_t(unsigned long, smi_jiffies_left(now, deadline),
		     msecs_to_jiffies(SMI_STOP_POLL_MS));
}

void smi_transport_attached(struct smi_transport *tp);

int smi_transport_submit_begin(struct smi_transport *tp);

void smi_transport_submit_end(struct smi_transport *tp);

int smi_transport_window_read(struct smi_transport *tp, uint32_t off, void *dst,
			      size_t len);

int smi_transport_ro_read(struct smi_transport *tp, uint32_t off, void *dst,
			  size_t len);

int smi_transport_ro_read32(struct smi_transport *tp, uint32_t off,
			    uint32_t *out);

int smi_transport_take_log_view(struct smi_transport *tp,
				const struct smi_log_view *view);

uint32_t smi_transport_log_records(struct smi_transport *tp);

bool smi_transport_log_counted(struct smi_transport *tp);

int smi_transport_log_index(struct smi_transport *tp, uint32_t *out_index);

int smi_transport_log_head(struct smi_transport *tp);

int smi_transport_log_read_record(struct smi_transport *tp, uint32_t slot,
				  void *dst, size_t cap);

int smi_transport_get_region(struct smi_transport *tp,
			     enum smi_region_type type, uint32_t *addr,
			     uint32_t *len, unsigned long timeout,
			     bool uninterruptible);

uint32_t smi_transport_v2_slot_cnt(const struct smi_transport *tp);
void smi_transport_v2_slot(const struct smi_transport *tp, uint16_t cid,
			   uint32_t *slice_off, uint32_t *addr);
uint32_t smi_transport_v2_slice_len(const struct smi_transport *tp,
				    const struct smi_desc_verb *verb);

wait_queue_head_t *smi_transport_cid_wq(struct smi_transport *tp);
void smi_transport_cid_wake(struct smi_transport *tp);

void smi_transport_put_region(struct smi_transport *tp,
			      enum smi_region_type type, uint32_t addr);

void smi_transport_retire_region(struct smi_transport *tp,
				 enum smi_region_type type, uint32_t addr);

int smi_transport_build(struct smi_transport *tp, struct smi_fw_version *out);

const char *smi_transport_build_tag(struct smi_transport *tp);

uint32_t smi_transport_tx_capacity(struct smi_transport *tp);

const struct smi_desc_verb *smi_transport_verb(struct smi_transport *tp,
					       uint16_t opcode);

struct smi_desc_limits smi_transport_limits(struct smi_transport *tp);

const struct smi_boot_dialect *
smi_transport_dialect(const struct smi_transport *tp);

bool smi_transport_states_verbs(struct smi_transport *tp);

uint32_t smi_transport_verb_longest_ms(struct smi_transport *tp);

uint32_t smi_transport_gens(struct smi_transport *tp);

bool smi_transport_publishes(struct smi_transport *tp);

const struct smi_desc_port *smi_transport_ports(struct smi_transport *tp,
						uint32_t *cnt);
bool smi_transport_ports_whole(const struct smi_transport *tp);
const struct smi_desc_chain *smi_transport_desc(const struct smi_transport *tp);

const struct smi_pub_layout *smi_transport_pub(struct smi_transport *tp);

int smi_transport_read(struct smi_transport *tp, uint32_t offset, void *dst,
		       size_t len);

int smi_transport_write(struct smi_transport *tp, uint32_t offset,
			const void *src, size_t len);

int smi_transport_start(struct smi_transport *tp);

void smi_transport_stop(struct smi_transport *tp);

int smi_transport_check_compatibility(struct smi_transport *tp, uint16_t major,
				      uint16_t minor);

void smi_transport_invalidate_io(struct smi_transport *tp);

#endif
