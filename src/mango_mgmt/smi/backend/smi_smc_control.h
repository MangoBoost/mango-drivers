// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_SMC_CONTROL_H
#define SMI_SMC_CONTROL_H

#include <linux/bits.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smc_proxy.h"
#include "smi_api.h"
#include "smi_cmd_id.h"
#include "smi_facts.h"
#include "smi_log.h"
#include "smi_sensor_model.h"
#include "smi_verb.h"

struct smi_init_data;
struct smi_cmd;
struct smi_desc_chain;
struct pf_dev_struct;

struct smc_control_ctx;

struct device *smi_smc_dev(struct smc_control_ctx *smc);

#define SMI_ERR(smc_ctx, fmt, arg...)                                          \
	SMI_DEV_ERR(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_ERR_ONCE(smc_ctx, fmt, arg...)                                     \
	SMI_DEV_ERR_ONCE(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_ERR_RATELIMITED(smc_ctx, fmt, arg...)                              \
	SMI_DEV_ERR_RATELIMITED(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_INFO(smc_ctx, fmt, arg...)                                         \
	SMI_DEV_INFO(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_WARN(smc_ctx, fmt, arg...)                                         \
	SMI_DEV_WARN(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_DBG(smc_ctx, fmt, arg...)                                          \
	SMI_DEV_DBG(smi_smc_dev(smc_ctx), fmt, ##arg)
#define SMI_VDBG(smc_ctx, fmt, arg...)                                         \
	SMI_DEV_VDBG(smi_smc_dev(smc_ctx), fmt, ##arg)

enum smc_event_id {
	SMC_EVENT_ID_HEARTBEAT_EXPIRED = 0,
	SMC_EVENT_ID_HEARTBEAT_VALIDATION,
	SMC_EVENT_ID_HEARTBEAT_FATAL,
	SMC_EVENT_ID_CARD_RESTARTED,
	SMC_EVENT_ID_POLL,
	SMC_EVENT_ID_MAX,
};

typedef void (*smc_event_callback)(enum smc_event_id id, void *data);

struct smi_attempt;

int smi_submit_command_slice(struct smc_control_ctx *smc_ctx, int cmd_id,
			     uint32_t flags, const void *arg, uint8_t *data_buf,
			     uint32_t data_size, struct smi_attempt *attempt);

static inline int smi_submit_command(struct smc_control_ctx *smc_ctx,
				     int cmd_id, uint32_t flags,
				     uint8_t *data_buf, uint32_t data_size)
{
	return smi_submit_command_slice(smc_ctx, cmd_id, flags, NULL, data_buf,
					data_size, NULL);
}

int smi_smc_call(struct smc_control_ctx *smc, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans);

bool smi_smc_verb(struct smc_control_ctx *smc, uint16_t opcode,
		  struct smi_desc_verb *out);

#define SMC_CMD_FLAG_NONE 0x00

void smi_smc_facts(struct smc_control_ctx *smc, struct smi_smc_facts *out);

int smi_smc_pub_get(struct smc_control_ctx *smc, uint16_t kind, uint16_t inst,
		    uint32_t at, void *buf, size_t len);
int smi_smc_pub_len(struct smc_control_ctx *smc, uint16_t kind, uint16_t inst);
int smi_smc_pub_card(struct smc_control_ctx *smc, struct smi_pub_card *out,
		     size_t len);
bool smi_smc_stopping(struct smc_control_ctx *smc);
bool smi_smc_halted(struct smc_control_ctx *smc);
void smi_smc_attached(struct smc_control_ctx *smc);

const struct smi_desc_port *smi_smc_ports(struct smc_control_ctx *smc,
					  uint32_t *cnt);
int smi_smc_user_verbs(struct smc_control_ctx *smc, uint8_t **out, size_t *len);
const struct smi_desc_chain *smi_smc_desc(struct smc_control_ctx *smc);

int smi_smc_repo_read(struct smc_control_ctx *smc,
		      const struct smi_repo_desc *desc, struct smi_repo *repo);
int smi_smc_repo_refresh(struct smc_control_ctx *smc, struct smi_repo *repos,
			 uint32_t cnt, uint32_t asked);

void smi_smc_quiesce(struct smc_control_ctx *smc);
void smi_smc_disconnect(struct smc_control_ctx *smc);
void smi_smc_discovery_done(struct smc_control_ctx *smc);

bool smi_smc_deadline_pending(struct smc_control_ctx *smc);

int smi_smc_teardown(struct pf_dev_struct *pf_dev);

int smi_smc_setup(struct pf_dev_struct *pf_dev, struct smi_init_data *init_data,
		  smc_event_callback event_cb);

#endif
