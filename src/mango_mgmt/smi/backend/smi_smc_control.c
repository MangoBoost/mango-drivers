// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/kthread.h>
#include <linux/mm.h>
#include <linux/pci.h>
#include <linux/sched.h>
#include <linux/types.h>
#include <linux/vmalloc.h>

#include "contract/smi/smi_abi.h"
#include "contract/smi/smi_abi_v2_kernel.h"

#include "transport/smi_pub.h"
#include "transport/smi_transport.h"

#include "smi_cmd.h"
#include "smi_smc_internal.h"
#include "smi_top.h"

#define HEARTBEAT_REQUEST_INTERVAL (5000)
#define LOGGING_SLEEP_INTERVAL (3000)

#define HEARTBEAT_FAIL_THRESHOLD (3)

static bool sleep_with_stop_check(unsigned int ms)
{
	set_current_state(TASK_IDLE);
	if (!kthread_should_stop())
		schedule_timeout(msecs_to_jiffies(ms));
	__set_current_state(TASK_RUNNING);
	return kthread_should_stop();
}

#define SMI_PING_EVERY (6)

enum heartbeat_tick {
	HEARTBEAT_TICK_ROSE,
	HEARTBEAT_TICK_STILL,
	HEARTBEAT_TICK_UNKNOWN,
};

static enum heartbeat_tick heartbeat_tick_look(struct smc_control_ctx *smc_ctx,
					       uint32_t *last_tick,
					       bool *seeded,
					       unsigned int *interval)
{
	struct smi_pub_card blk;
	int ret = smi_smc_pub_card(smc_ctx, &blk, SMI_PUB_CARD_POLL_BYTES);

	if (ret) {
		SMI_VDBG(smc_ctx, "Status unreadable (%d)", ret);
		return HEARTBEAT_TICK_UNKNOWN;
	}

	if (blk.pass_limit_ms) {
		const unsigned int least = (unsigned int)blk.pass_limit_ms * 2u;

		if (*interval < least) {
			SMI_INFO(smc_ctx,
				 "card ticks every %u ms; polling every %u ms",
				 blk.pass_limit_ms, least);
			*interval = least;
		}
	}

	if (!*seeded) {
		*seeded = true;
		*last_tick = blk.tick;
		return HEARTBEAT_TICK_UNKNOWN;
	}

	if (blk.tick == *last_tick)
		return HEARTBEAT_TICK_STILL;

	*last_tick = blk.tick;
	return HEARTBEAT_TICK_ROSE;
}

static int heartbeat_health_thread(void *data)
{
	struct smc_control_ctx *smc_ctx = data;
	uint8_t request_id = 0;
	int ret = 0;
	int fail_count = 0;
	bool fatal_event_raised = false;
	bool end_announced = false;
	bool watch_tick = false;
	const char *ended = NULL;
	uint32_t last_tick = 0;
	bool tick_seeded = false;
	unsigned int cycle = 0;
	unsigned int interval = HEARTBEAT_REQUEST_INTERVAL;

	watch_tick = smi_cmd_publishes(smc_ctx->cmd);
	if (watch_tick)
		SMI_DBG(smc_ctx,
			"liveness from the published tick; ping every %d s",
			(HEARTBEAT_REQUEST_INTERVAL / 1000) * SMI_PING_EVERY);

	while (!kthread_should_stop()) {
		if (!fatal_event_raised &&
		    (fail_count < HEARTBEAT_FAIL_THRESHOLD)) {
			if (!smi_cmd_window_answers(smc_ctx->cmd)) {
				ended = "the window no longer answers";
			} else if (watch_tick &&
				   (0 != (cycle++ % SMI_PING_EVERY))) {
				switch (heartbeat_tick_look(smc_ctx, &last_tick,
							    &tick_seeded,
							    &interval)) {
				case HEARTBEAT_TICK_ROSE:
					fail_count = 0;
					break;
				case HEARTBEAT_TICK_STILL:
					SMI_ERR(smc_ctx,
						"published tick has not advanced (%u)",
						last_tick);
					if (smc_ctx->event_cb)
						smc_ctx->event_cb(
							SMC_EVENT_ID_HEARTBEAT_EXPIRED,
							smc_ctx->pf_dev);
					fail_count++;
					break;
				default:
					break;
				}
			} else {
				ret = smi_submit_command(smc_ctx,
							 SMC_CMD_ID_HEARTBEAT,
							 request_id, NULL, 0);
				if (smi_cmd_aborted(ret)) {
					SMI_DBG(smc_ctx,
						"heartbeat aborted (%d): waiting to be stopped",
						ret);
					break;
				} else if (ret == SMI_HB_TOKEN_MISMATCH) {
					PR_ERR("Heartbeat validation failed!");
					if (smc_ctx->event_cb) {
						smc_ctx->event_cb(
							SMC_EVENT_ID_HEARTBEAT_VALIDATION,
							smc_ctx->pf_dev);
					}
					fail_count++;
				} else if (ret) {
					if (smi_cmd_deadline_pending(
						    smc_ctx->cmd)) {
						SMI_VDBG(
							smc_ctx,
							"heartbeat unanswered (%d) while a request still has time",
							ret);
					} else if (watch_tick &&
						   (heartbeat_tick_look(
							    smc_ctx, &last_tick,
							    &tick_seeded,
							    &interval) ==
						    HEARTBEAT_TICK_ROSE)) {
						SMI_VDBG(
							smc_ctx,
							"heartbeat unanswered (%d) while the tick still rises",
							ret);
					} else {
						PR_ERR("Failed to get the heartbeat msg!");
						if (smc_ctx->event_cb) {
							smc_ctx->event_cb(
								SMC_EVENT_ID_HEARTBEAT_EXPIRED,
								smc_ctx->pf_dev);
						}
						fail_count++;
					}
				} else {
					fail_count = 0;
				}

				request_id += 1;
			}
		} else {
			if (!fatal_event_raised) {
				PR_ERR("Heartbeat fail count above threshold! Raising fatal event...");
				smc_ctx->event_cb(SMC_EVENT_ID_HEARTBEAT_FATAL,
						  smc_ctx->pf_dev);
				fatal_event_raised = true;
			}
		}

		if (!ended && smi_cmd_session_over(smc_ctx->cmd))
			ended = "the card holds no session for this host";

		if (ended && !end_announced) {
			SMI_ERR(smc_ctx, "session ended: %s (tick %u)", ended,
				last_tick);
			if (smc_ctx->event_cb)
				smc_ctx->event_cb(SMC_EVENT_ID_CARD_RESTARTED,
						  smc_ctx->pf_dev);
			end_announced = true;
			fatal_event_raised = true;
		}

		if (sleep_with_stop_check(interval))
			break;
	}

	while (!sleep_with_stop_check(interval))
		;
	return 0;
}

static int logging_thread(void *data)
{
	struct smc_control_ctx *smc_ctx = data;
	struct pf_dev_struct *pf_dev = smc_ctx->pf_dev;

	wait_event_interruptible(smc_ctx->log_init_wq,
				 smc_ctx->log_init_done ||
					 kthread_should_stop());
	if (kthread_should_stop())
		return 0;

	while (!kthread_should_stop()) {
		if (!pf_dev || smi_pf_dev_refusal(pf_dev)) {
			if (pf_dev && smc_ctx->event_cb)
				smc_ctx->event_cb(SMC_EVENT_ID_POLL, pf_dev);
			if (sleep_with_stop_check(LOGGING_SLEEP_INTERVAL))
				break;
			continue;
		}

		smi_cmd_dump_log(smc_ctx->cmd);

		if (smc_ctx->event_cb)
			smc_ctx->event_cb(SMC_EVENT_ID_POLL, pf_dev);

		if (sleep_with_stop_check(LOGGING_SLEEP_INTERVAL))
			break;
	}
	return 0;
}

struct device *smi_smc_dev(struct smc_control_ctx *smc)
{
	return smc ? smc->dev : NULL;
}

void smi_smc_facts(struct smc_control_ctx *smc, struct smi_smc_facts *out)
{
	if (!out)
		return;

	memset(out, 0, sizeof(*out));
	if (!smc)
		return;

	out->version = smc->version;
	strscpy(out->build_tag, smi_cmd_build_tag(smc->cmd),
		sizeof(out->build_tag));
	out->gens_bit = smi_cmd_gens_bit(smc->cmd);
	out->eeprom_bytes = smi_cmd_eeprom_bytes(smc->cmd);
	out->publishes = smi_cmd_publishes(smc->cmd);
	out->boot_id = smi_cmd_pub(smc->cmd)->boot;
	out->boot_reason = smi_cmd_pub(smc->cmd)->boot_reason;
	out->ports_whole = smi_transport_ports_whole(smi_cmd_tp(smc->cmd));
	out->locates = smi_cmd_verb(smc->cmd, SMI_V2_OPCODE_LED_CTL, NULL);
	out->present = true;
}

int smi_smc_pub_get(struct smc_control_ctx *smc, uint16_t kind, uint16_t inst,
		    uint32_t at, void *buf, size_t len)
{
	return smc ? smi_pub_get(smi_cmd_tp(smc->cmd), kind, inst, at, buf, len)
		   : -ENODEV;
}

int smi_smc_pub_card(struct smc_control_ctx *smc, struct smi_pub_card *out,
		     size_t len)
{
	struct smi_transport *tp = smc ? smi_cmd_tp(smc->cmd) : NULL;

	if (!tp)
		return -ENODEV;
	if (smi_transport_halted(tp))
		return -ESHUTDOWN;
	return smi_pub_card_head(tp, smi_transport_pub(tp), out, len);
}

int smi_smc_pub_len(struct smc_control_ctx *smc, uint16_t kind, uint16_t inst)
{
	return smc ? smi_pub_len(smi_cmd_tp(smc->cmd), kind, inst)
		   : -EOPNOTSUPP;
}

bool smi_smc_stopping(struct smc_control_ctx *smc)
{
	return smc && smi_cmd_stopping(smc->cmd);
}

bool smi_smc_halted(struct smc_control_ctx *smc)
{
	return smi_transport_halted(smc ? smi_cmd_tp(smc->cmd) : NULL);
}

void smi_smc_attached(struct smc_control_ctx *smc)
{
	if (smc)
		smi_cmd_attached(smc->cmd);
}

const struct smi_desc_port *smi_smc_ports(struct smc_control_ctx *smc,
					  uint32_t *cnt)
{
	return smi_transport_ports(smc ? smi_cmd_tp(smc->cmd) : NULL, cnt);
}

const struct smi_desc_chain *smi_smc_desc(struct smc_control_ctx *smc)
{
	return smc ? smi_transport_desc(smi_cmd_tp(smc->cmd)) : NULL;
}

int smi_smc_user_verbs(struct smc_control_ctx *smc, uint8_t **out, size_t *len)
{
	return smc ? smi_cmd_user_verbs(smc->cmd, out, len) : -ENODEV;
}

int smi_smc_repo_read(struct smc_control_ctx *smc,
		      const struct smi_repo_desc *desc, struct smi_repo *repo)
{
	return smc ? smi_cmd_repo_read(smc->cmd, smc, desc, repo) : -ENODEV;
}

void smi_smc_quiesce(struct smc_control_ctx *smc)
{
	if (smc)
		smi_cmd_quiesce(smc->cmd);
}

void smi_smc_disconnect(struct smc_control_ctx *smc)
{
	if (smc)
		smi_cmd_deinit(smc->cmd);
}

bool smi_smc_deadline_pending(struct smc_control_ctx *smc)
{
	return smc && smi_cmd_deadline_pending(smc->cmd);
}

void smi_smc_discovery_done(struct smc_control_ctx *smc)
{
	if (!smc)
		return;

	smc->log_init_done = true;
	wake_up_interruptible(&smc->log_init_wq);
}

static void smi_cmd_abort_count(struct pf_dev_struct *pf_dev, int ret)
{
	const enum smi_cmd_abort_reason reason = smi_cmd_abort_reason(ret);

	if (pf_dev && (reason != SMI_CMD_ABORT_MAX))
		atomic64_inc(&pf_dev->cmd_aborted[reason]);
}

static int smc_admit(struct smc_control_ctx *smc_ctx)
{
	int ret;

	if (!smc_ctx)
		return -ENODEV;

	ret = smi_pf_dev_refusal(smc_ctx->pf_dev);
	if (ret)
		smi_cmd_abort_count(smc_ctx->pf_dev, ret);
	return ret;
}

static int smc_counted(struct smc_control_ctx *smc_ctx, int ret)
{
	if (smi_cmd_aborted(ret))
		smi_cmd_abort_count(smc_ctx->pf_dev, ret);

	return ret;
}

int smi_submit_command_slice(struct smc_control_ctx *smc_ctx, int cmd_id,
			     uint32_t flags, const void *arg, uint8_t *data_buf,
			     uint32_t data_size, struct smi_attempt *attempt)
{
	int ret = smc_admit(smc_ctx);

	if (ret)
		return ret;

	return smc_counted(smc_ctx,
			   smi_cmd_send_slice(smc_ctx->cmd, cmd_id, flags, arg,
					      data_buf, data_size, attempt));
}

int smi_smc_call(struct smc_control_ctx *smc, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans)
{
	int ret = smc_admit(smc);

	if (ret)
		return ret;

	return smc_counted(smc, smi_cmd_send_verb(smc->cmd, req, ans));
}

bool smi_smc_verb(struct smc_control_ctx *smc, uint16_t opcode,
		  struct smi_desc_verb *out)
{
	return smc && smi_cmd_verb(smc->cmd, opcode, out);
}

int smi_smc_setup(struct pf_dev_struct *pf_dev, struct smi_init_data *init_data,
		  smc_event_callback event_cb)
{
	struct device *dev = pf_dev->dev;
	struct smc_control_ctx **smc_ctx = &pf_dev->smc_ctx;
	int ret = 0;
	int id_ret;
	struct smi_fw_version identity = { 0 };
	uint8_t link_major = 0;
	uint8_t link_minor = 0;
	const char *smc_hb_thread_name = "smc heartbeat";
	const char *smc_log_thread_name = "smc logging";

	if (!init_data)
		return -EINVAL;

	dev_vdbg(dev, "Setting up SMC\n");

	*smc_ctx =
		devm_kzalloc(dev, sizeof(struct smc_control_ctx), GFP_KERNEL);
	if (!(*smc_ctx)) {
		ret = -ENOMEM;
		goto fail;
	}

	(*smc_ctx)->dev = dev;
	(*smc_ctx)->pf_dev = pf_dev;

	init_waitqueue_head(&((*smc_ctx)->log_init_wq));

	(*smc_ctx)->cmd = smi_cmd_init(dev, init_data->msg_view,
				       init_data->transport_type,
				       init_data->attach_reason);
	if (IS_ERR((*smc_ctx)->cmd)) {
		ret = PTR_ERR((*smc_ctx)->cmd);
		(*smc_ctx)->cmd = NULL;
		goto fail;
	}

	(*smc_ctx)->logging_thread =
		kthread_create(logging_thread, *smc_ctx, smc_log_thread_name);

	if (IS_ERR((*smc_ctx)->logging_thread)) {
		dev_err(dev, "Unable to create the %s thread\n",
			smc_log_thread_name);
		ret = PTR_ERR((*smc_ctx)->logging_thread);
		(*smc_ctx)->logging_thread = NULL;
		goto fail;
	} else {
		dev_vdbg(dev, "Successfully created %s thread\n",
			 smc_log_thread_name);
		wake_up_process((*smc_ctx)->logging_thread);
	}

	ret = smi_cmd_settle((*smc_ctx)->cmd);
	if (ret)
		goto fail;

	id_ret = smi_cmd_identity((*smc_ctx)->cmd, *smc_ctx, &identity);
	if (id_ret && !smi_cmd_aborted(id_ret))
		SMI_WARN(*smc_ctx,
			 "no version from this card (%d); reporting none",
			 id_ret);
	link_major = identity.link_ver_major;
	link_minor = identity.link_ver_minor;

	(*smc_ctx)->version.ver_major = identity.ver_major;
	(*smc_ctx)->version.ver_minor = identity.ver_minor;
	(*smc_ctx)->version.ver_patch = identity.ver_patch;
	memcpy((*smc_ctx)->version.ver_date, identity.ver_date,
	       sizeof((*smc_ctx)->version.ver_date));

	dev_vdbg(dev,
		 "smc version = %d.%d.%d-%02x%02x%02x link version = %d.%d\n",
		 identity.ver_major, identity.ver_minor, identity.ver_patch,
		 identity.ver_date[0], identity.ver_date[1],
		 identity.ver_date[2], link_major, link_minor);

	if (link_major || link_minor)
		(void)smi_cmd_check_compatibility((*smc_ctx)->cmd, link_major,
						  link_minor);

	(*smc_ctx)->event_cb = event_cb;
	(*smc_ctx)->heartbeat_thread = kthread_create(
		heartbeat_health_thread, *smc_ctx, smc_hb_thread_name);

	if (IS_ERR((*smc_ctx)->heartbeat_thread)) {
		dev_err(dev, "Unable to create the %s thread\n",
			smc_hb_thread_name);
		ret = PTR_ERR((*smc_ctx)->heartbeat_thread);
		(*smc_ctx)->heartbeat_thread = NULL;
		goto fail;
	} else {
		dev_vdbg(dev, "Successfully created %s thread\n",
			 smc_hb_thread_name);
		wake_up_process((*smc_ctx)->heartbeat_thread);
	}

	return SUCCESS;

fail:
	smi_smc_teardown(pf_dev);
	return ret;
}

int smi_smc_teardown(struct pf_dev_struct *pf_dev)
{
	struct smc_control_ctx **smc_ctx;

	if (!pf_dev)
		return -EINVAL;

	smc_ctx = &pf_dev->smc_ctx;

	if (*smc_ctx) {
		smi_cmd_quiesce((*smc_ctx)->cmd);

		if ((*smc_ctx)->heartbeat_thread) {
			kthread_stop((*smc_ctx)->heartbeat_thread);
			(*smc_ctx)->heartbeat_thread = NULL;
		}
		if ((*smc_ctx)->logging_thread) {
			kthread_stop((*smc_ctx)->logging_thread);
			(*smc_ctx)->logging_thread = NULL;
		}

		smi_cmd_deinit((*smc_ctx)->cmd);
		kvfree((*smc_ctx)->pub_scratch.sect);
		kvfree((*smc_ctx)->pub_scratch.slot);
		kvfree((*smc_ctx)->pub_scratch.info.buf);

		*smc_ctx = NULL;
	}

	return 0;
}
