// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_CMD_H
#define SMI_CMD_H

#include <linux/errno.h>
#include <linux/types.h>

#include "contract/smi/smi_abi_v2.h"

#include "fw_if.h"
#include "smi_cmd_id.h"
#include "smi_resource.h"
#include "smi_sensor_model.h"

struct smc_control_ctx;

#define SMI_HB_TOKEN_MISMATCH (-EREMCHG)

struct completion;
struct device;
struct smi_cmd;
struct smi_pending;
struct smi_pub_layout;
struct smi_transport;

struct smi_cmd *smi_cmd_init(struct device *dev,
			     struct smi_cmd_resource_view *view,
			     FW_IF_TYPE type, uint8_t attach_reason);
uint32_t smi_cmd_session(const struct smi_cmd *cmd);
void smi_cmd_set_session(struct smi_cmd *cmd, uint32_t session,
			 bool (*ours)(const uint8_t *entry, uint32_t session));
uint8_t smi_cmd_attach_reason(const struct smi_cmd *cmd);
struct smi_cmd *smi_cmd_bring_up(struct device *dev, struct smi_transport *tp);
void smi_cmd_deinit(struct smi_cmd *cmd);
struct smi_attempt;
int smi_cmd_send_slice(struct smi_cmd *cmd, int cmd_id, uint32_t flags,
		       const void *arg, void *data, uint32_t size,
		       struct smi_attempt *attempt);
int smi_cmd_send(struct smi_cmd *cmd, int cmd_id, uint32_t flags, void *data,
		 uint32_t size);
void smi_cmd_dump_log(struct smi_cmd *cmd);
int smi_cmd_check_compatibility(struct smi_cmd *cmd, uint16_t major,
				uint16_t minor);

void smi_cmd_quiesce(struct smi_cmd *cmd);

bool smi_cmd_deadline_pending(void *handle);

int smi_cmd_settle(struct smi_cmd *cmd);

struct device *smi_cmd_dev(const struct smi_cmd *cmd);

struct smi_transport *smi_cmd_tp(const struct smi_cmd *cmd);

bool smi_cmd_session_over(const struct smi_cmd *cmd);

struct smi_verb_req;
struct smi_verb_ans;

int smi_cmd_send_verb(struct smi_cmd *cmd, const struct smi_verb_req *req,
		      struct smi_verb_ans *ans);

bool smi_cmd_verb(struct smi_cmd *cmd, uint16_t opcode,
		  struct smi_desc_verb *out);

uint32_t smi_cmd_eeprom_bytes(struct smi_cmd *cmd);

int smi_cmd_identity(struct smi_cmd *cmd, struct smc_control_ctx *smc_ctx,
		     struct smi_fw_version *out);

bool smi_cmd_publishes(struct smi_cmd *cmd);

const struct smi_pub_layout *smi_cmd_pub(struct smi_cmd *cmd);

int smi_cmd_wait(struct smi_transport *tp, struct completion *done,
		 unsigned long wait_deadline, bool interruptible);

struct smi_pending *smi_cmd_cid_wait(struct smi_cmd *cmd, bool has_body,
				     unsigned long deadline,
				     bool uninterruptible);

bool smi_cmd_log_detail(struct device *dev, struct smi_transport *tp,
			const char *name, int ret, uint32_t fail_detail);

bool smi_cmd_stopping(struct smi_cmd *cmd);
void smi_cmd_attached(struct smi_cmd *cmd);

int smi_cmd_user_verbs(struct smi_cmd *cmd, uint8_t **out, size_t *len);

const char *smi_cmd_build_tag(struct smi_cmd *cmd);

uint16_t smi_cmd_gens_bit(const struct smi_cmd *cmd);

int smi_cmd_repo_read(struct smi_cmd *cmd, struct smc_control_ctx *smc_ctx,
		      const struct smi_repo_desc *desc, struct smi_repo *repo);

bool smi_cmd_window_answers(struct smi_cmd *cmd);

#endif
