// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _SMC_PROXY_H_
#define _SMC_PROXY_H_

#include <linux/completion.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/types.h>

#include "contract/smi/smi_abi.h"

#include "fw_if.h"
#include "fw_if_gcq.h"
#include "smi.h"

typedef int(smc_proxy_event_callback)(uint8_t proxy_id, uint8_t event_id,
				      void *arg);

#define SMC_PROXY_MAX_CIDS (64)

#define SMC_PROXY_BODY_CIDS (SMC_PROXY_MAX_CIDS - 1)

enum smc_proxy_event {
	SMC_PROXY_EVENT_RESPONSE_COMPLETE = 0,
	SMC_PROXY_EVENT_RESPONSE_TIMEOUT,
	SMC_PROXY_EVENT_ORPHAN_ANSWERED,

	MAX_SMC_PROXY_EVENT
};

enum smc_cmd_state {
	SMC_CMD_FREE = 0,
	SMC_CMD_RESERVED,
	SMC_CMD_SUBMITTING,
	SMC_CMD_LIVE,
	SMC_CMD_DONE,
};

struct smi_transport;

struct smc_proxy_instance;

struct smi_pending {
	enum smc_cmd_state state;
	struct completion cmd_complete;
	uintptr_t cmd_deadline;
	int cmd_rcode;
	uint16_t cmd_cid;
	uint8_t completion[SMI_COMPLETION_FRAME_BYTES];
	void *cmd_arg;
	struct smc_proxy_instance *inst;
	bool cmd_suppress_dbg;
	bool timed_out;
	bool expired;
	bool orphaned;
	uint32_t fail_detail;
	bool (*matches_reply)(const struct smi_pending *cmd,
			      const uint8_t *entry, uint32_t len);
	uint32_t session;
};

struct smc_proxy_instance *smc_proxy_init(struct device *dev,
					  struct smi_transport *tp,
					  FW_IF_CFG *fw_if_handle,
					  uint32_t tx_capacity);

int smc_proxy_bind_callback(struct smc_proxy_instance *inst,
			    smc_proxy_event_callback *event_cb);

void smc_proxy_set_session(struct smc_proxy_instance *inst, u32 session,
			   bool (*ours)(const uint8_t *entry, u32 session));

u32 smc_proxy_session(const struct smc_proxy_instance *inst);

int smc_proxy_close(struct smc_proxy_instance *inst);

int smc_proxy_submit(struct smi_pending *cmd, const void *frame, uint16_t len);

bool smc_proxy_deadline_pending(struct smc_proxy_instance *inst);

bool smc_proxy_orphan(struct smi_pending *cmd);

int smc_proxy_request_abort(struct smi_pending *cmd);

int smc_proxy_drain_all(struct smc_proxy_instance *inst);

struct smi_pending *smc_proxy_cid_try(struct smc_proxy_instance *inst,
				      uint16_t body, bool has_body);

void smc_proxy_tag_release(struct smi_pending *cmd);

#endif
