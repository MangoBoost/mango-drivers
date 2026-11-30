// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/wait.h>

#include "contract/smi/smi_abi.h"
#include "contract/smi/smi_abi_v2.h"

#include "transport/smi_boot.h"
#include "transport/smi_transport.h"

#include "smi_card_log.h"
#include "smi_cmd.h"
#include "smc_proxy.h"
#include "smi_log.h"
#include "smi_sensor_model.h"
#include "smi_smc_internal.h"
#include "smi_v2_cmd.h"
#include "smi_verb.h"

#define REQUEST_MSQ_TIMEOUT (msecs_to_jiffies(5000))

#define SMI_SETTLE_RETRY_INTERVAL_MS (1000)
#define SMI_SETTLE_RETRIES                                                     \
	(SMI_BOOT_SERVE_BUDGET_MS / SMI_SETTLE_RETRY_INTERVAL_MS)

#define SMI_CMD_AGAIN_MS (20000)
#define SMI_CMD_PAUSE_MIN_MS (10)
#define SMI_CMD_PAUSE_MAX_MS (500)

struct smi_cmd {
	struct device *dev;
	struct smi_transport *tp;
	struct smc_proxy_instance *proxy;
	struct smi_card_log log;
	const struct smi_wire_ops *wire_ops;
	bool session_over;
	uint8_t attach_reason;
};

static const struct smi_wire_ops *const smi_wires[] = {
	&smi_v2_wire_ops,
};

struct device *smi_cmd_dev(const struct smi_cmd *cmd)
{
	return cmd ? cmd->dev : NULL;
}

struct smi_transport *smi_cmd_tp(const struct smi_cmd *cmd)
{
	return cmd ? cmd->tp : NULL;
}

bool smi_cmd_session_over(const struct smi_cmd *cmd)
{
	return cmd && READ_ONCE(cmd->session_over);
}

bool smi_cmd_verb(struct smi_cmd *cmd, uint16_t opcode,
		  struct smi_desc_verb *out)
{
	const struct smi_desc_verb *verb =
		cmd ? smi_transport_verb(cmd->tp, opcode) : NULL;

	if (verb && out)
		*out = *verb;
	return verb;
}

static int smc_proxy_callback(uint8_t proxy_id, uint8_t event_id, void *arg)
{
	struct smi_pending *smc_proxy_cmd = NULL;
	int ret = 0;

	if (!arg)
		return -EINVAL;

	smc_proxy_cmd = (struct smi_pending *)arg;

	switch (event_id) {
	case SMC_PROXY_EVENT_RESPONSE_COMPLETE:
		complete(&smc_proxy_cmd->cmd_complete);
		break;

	case SMC_PROXY_EVENT_RESPONSE_TIMEOUT:
		smc_proxy_cmd->timed_out = true;
		complete(&smc_proxy_cmd->cmd_complete);
		break;

	case SMC_PROXY_EVENT_ORPHAN_ANSWERED: {
		struct smi_cmd *cmd = smc_proxy_cmd->cmd_arg;

		smi_transport_cid_wake(cmd->tp);
	} break;

	default:
		ret = -EIO;
		break;
	}

	return ret;
}

struct smi_cmd_call {
	uint16_t opcode;
	const char *name;
	bool quiet_refusal;
	bool quiet_silence;
	enum smi_cmd_region region;
	bool user;
};

static bool smi_cmd_kernel_call(const struct smi_cmd_call *call)
{
	return !call->user;
}

static bool smi_cmd_again(const struct smi_cmd_ctx *ctx,
			  const struct smi_cmd_call *call)
{
	return ctx->nothing_taken && smi_cmd_kernel_call(call);
}

int smi_cmd_wait(struct smi_transport *tp, struct completion *done,
		 unsigned long wait_deadline, bool interruptible)
{
	long woke;

	for (;;) {
		const unsigned long left =
			smi_wait_left(jiffies, wait_deadline);

		if (!left)
			return try_wait_for_completion(done) ? 0 : -ETIMEDOUT;
		woke = interruptible
			       ? wait_for_completion_interruptible_timeout(done,
									   left)
			       : (long)wait_for_completion_timeout(done, left);
		if (woke > 0)
			return 0;
		if (woke < 0)
			return -EINTR;
		if (smi_transport_stopping(tp))
			return -ECANCELED;
	}
}

struct smi_pending *smi_cmd_cid_wait(struct smi_cmd *cmd, bool has_body,
				     unsigned long deadline,
				     bool uninterruptible)
{
	const uint16_t body =
		min_t(uint32_t, smi_transport_v2_slot_cnt(cmd->tp),
		      SMC_PROXY_BODY_CIDS);
	wait_queue_head_t *wq = smi_transport_cid_wq(cmd->tp);
	DEFINE_WAIT_FUNC(wait, woken_wake_function);
	struct smi_pending *p;
	long left;

	add_wait_queue(wq, &wait);
	for (;;) {
		p = smc_proxy_cid_try(cmd->proxy, body, has_body);
		if (p)
			break;
		if (smi_transport_ending(cmd->tp)) {
			p = ERR_PTR(-ECANCELED);
			break;
		}
		if (!uninterruptible && signal_pending(current)) {
			p = ERR_PTR(-EINTR);
			break;
		}
		left = smi_wait_left(jiffies, deadline);
		if (!left) {
			p = ERR_PTR(-ETIMEDOUT);
			break;
		}
		wait_woken(&wait,
			   uninterruptible ? TASK_UNINTERRUPTIBLE
					   : TASK_INTERRUPTIBLE,
			   left);
	}
	remove_wait_queue(wq, &wait);
	return p;
}

static int smi_cmd_pause(unsigned long retry_left, unsigned int *pause_ms,
			 bool media)
{
	const unsigned int ms =
		min_t(unsigned int, *pause_ms, jiffies_to_msecs(retry_left));

	*pause_ms = min_t(unsigned int, *pause_ms * 2, SMI_CMD_PAUSE_MAX_MS);
	if (media) {
		msleep(ms);
		return 0;
	}
	return msleep_interruptible(ms) ? -EINTR : 0;
}

bool smi_cmd_log_detail(struct device *dev, struct smi_transport *tp,
			const char *name, int ret, uint32_t fail_detail)
{
	if (!fail_detail)
		return false;

	switch (ret) {
	case -EINVAL:
		SMI_DEV_ERR(
			dev,
			"%s submit failed (%d): %u B request, medium carries %u B, abort",
			name, ret, fail_detail, smi_transport_tx_capacity(tp));
		return true;
	case -EIO:
		SMI_DEV_ERR(dev, "%s submit failed (%d): FW_IF write %u, abort",
			    name, ret, fail_detail);
		return true;
	case -EBUSY:
		SMI_DEV_ERR(
			dev,
			"%s submit failed (%d): no room on the medium by the deadline, abort",
			name, ret);
		return true;
	case -EPROTO:
		SMI_DEV_ERR(
			dev,
			"%s request failed (%d): answer of %u B, not one envelope",
			name, ret, fail_detail);
		return true;
	default:
		return false;
	}
}

static int smi_cmd_run(struct smi_cmd *cmd, const struct smi_cmd_desc *desc,
		       const struct smi_cmd_call *call, int cmd_id,
		       uint32_t flags, const void *arg, void *data_buf,
		       uint32_t data_size, struct smi_attempt *attempt)
{
	int ret = SUCCESS;
	int err;
	struct smi_desc_verb verb = { 0 };
	const bool listed =
		cmd->wire_ops->verb(cmd->tp, desc, call->opcode, &verb);
	struct smi_cmd_ctx ctx = { 0 };
	struct smi_pending *smc_proxy_cmd = NULL;
	struct completion *req_complete = NULL;
	bool region_acquired = false;
	enum smi_region_type region = SMI_REGION_DATA;
	const bool by_cid = smi_transport_v2_slot_cnt(cmd->tp);
	const bool media = (call->opcode == cmd->wire_ops->media_write_op);
	bool has_body;
	unsigned int pause_ms = SMI_CMD_PAUSE_MIN_MS;
	unsigned long cmd_timeout_jiffies = 0;
	unsigned long retry_budget_jiffies = 0;
	unsigned long retry_deadline = 0;
	unsigned long wait_deadline = 0;
	unsigned long now = 0;

	has_body = smi_verb_need(&verb) != 0;

	cmd_timeout_jiffies = verb.timeout_ms
				      ? msecs_to_jiffies(verb.timeout_ms)
				      : REQUEST_MSQ_TIMEOUT;
	retry_budget_jiffies = min_t(unsigned long, cmd_timeout_jiffies,
				     msecs_to_jiffies(SMI_CMD_AGAIN_MS));
	retry_deadline = jiffies + retry_budget_jiffies;

again:
	memset(&ctx, 0, sizeof(ctx));
	if (attempt)
		*attempt = (struct smi_attempt){ 0 };
	if (!listed) {
		SMI_DEV_DBG(cmd->dev, "%s: this card has no such verb",
			    call->name);
		if (attempt)
			attempt->refused = true;
		return -EOPNOTSUPP;
	}
	if ((desc->needs_data_buf && !data_buf) ||
	    (desc->needs_data_size && !data_size))
		return -EINVAL;
	smc_proxy_cmd = NULL;
	req_complete = NULL;
	region_acquired = false;

	ctx.dev = cmd->dev;
	ctx.tp = cmd->tp;
	ctx.verb = &verb;
	ctx.arg = arg;
	ctx.cmd_id = cmd_id;
	ctx.flags = flags;
	ctx.data_buf = data_buf;
	ctx.data_size = data_size;

	if (by_cid) {
		smc_proxy_cmd = smi_cmd_cid_wait(
			cmd, has_body, jiffies + cmd_timeout_jiffies, media);
		if (IS_ERR(smc_proxy_cmd)) {
			ret = PTR_ERR(smc_proxy_cmd);
			smc_proxy_cmd = NULL;
			if (ret == -EINTR || ret == -ECANCELED)
				SMI_DEV_DBG(cmd->dev,
					    "%s cid wait interrupted (%d)",
					    call->name, ret);
			else
				SMI_DEV_ERR(cmd->dev,
					    "%s: no cid came free (%d)",
					    call->name, ret);
			goto done;
		}
		if (has_body) {
			smi_transport_v2_slot(cmd->tp, smc_proxy_cmd->cmd_cid,
					      &ctx.slice_off,
					      &ctx.payload_address);
			ctx.payload_size =
				smi_transport_v2_slice_len(cmd->tp, &verb);
		}
	} else if (call->region != SMI_CMD_REGION_NONE) {
		ret = smi_transport_get_region(cmd->tp, region,
					       &ctx.payload_address,
					       &ctx.region_len,
					       cmd_timeout_jiffies, media);
		if (ret) {
			if (ret == -EINTR || ret == -ECANCELED)
				SMI_DEV_DBG(
					cmd->dev,
					"%s data region wait interrupted (%d)",
					call->name, ret);
			else
				SMI_DEV_ERR(
					cmd->dev,
					"Failed to acquire data semaphore (%d)",
					ret);
			goto done;
		}
		region_acquired = true;
	}

	ret = smi_transport_submit_begin(cmd->tp);
	if (ret) {
		if (ret == -ECANCELED)
			SMI_DEV_DBG(
				cmd->dev,
				"%s canceled before submit (service quiesced)",
				call->name);
		else
			SMI_DEV_ERR(cmd->dev, "%s submit gate failed (%d)",
				    call->name, ret);
		goto done;
	}

	if (desc->prep) {
		ret = desc->prep(&ctx);
		if (ret) {
			smi_transport_submit_end(cmd->tp);
			goto done;
		}
	}

	if (!by_cid) {
		smc_proxy_cmd =
			smc_proxy_cid_try(cmd->proxy, SMC_PROXY_MAX_CIDS, true);
		if (!smc_proxy_cmd) {
			smi_transport_submit_end(cmd->tp);
			SMI_DEV_ERR(cmd->dev, "Failed to claim a command slot");
			ret = -EBUSY;
			goto done;
		}
	}
	ctx.proxy_cmd = smc_proxy_cmd;
	req_complete = &smc_proxy_cmd->cmd_complete;

	smc_proxy_cmd->cmd_deadline = jiffies + cmd_timeout_jiffies;
	smc_proxy_cmd->cmd_arg = cmd;
	smc_proxy_cmd->cmd_suppress_dbg = true;

	ret = desc->build(&ctx);
	smi_transport_submit_end(cmd->tp);
	if (!ret && attempt)
		attempt->sent = true;

	if (ret) {
		if (ret == -ECANCELED)
			SMI_DEV_DBG(cmd->dev,
				    "%s canceled at submit (stopped or halted)",
				    call->name);
		else if (!smi_cmd_log_detail(cmd->dev, cmd->tp, call->name, ret,
					     smc_proxy_cmd->fail_detail))
			SMI_DEV_ERR(cmd->dev, "%s submit failed (%d), abort",
				    call->name, ret);
		smc_proxy_request_abort(smc_proxy_cmd);
		goto done;
	}

	now = jiffies;
	wait_deadline =
		smi_jiffies_left(now, smc_proxy_cmd->cmd_deadline)
			? smc_proxy_cmd->cmd_deadline + msecs_to_jiffies(100)
			: now + msecs_to_jiffies(1);
	ret = smi_cmd_wait(cmd->tp, req_complete, wait_deadline, call->user);
	if (ret) {
		if (ret == -ETIMEDOUT && call->quiet_silence)
			SMI_DEV_DBG(cmd->dev,
				    "%s timed out waiting for response",
				    call->name);
		else if (ret == -ETIMEDOUT)
			SMI_DEV_ERR(cmd->dev,
				    "%s timed out waiting for response",
				    call->name);
		goto gave_up;
	}

	if (smc_proxy_cmd->cmd_rcode == -ESHUTDOWN) {
		SMI_DEV_DBG(cmd->dev, "Request aborted (shutdown)");
		smc_proxy_request_abort(smc_proxy_cmd);
		ret = -ESHUTDOWN;
		goto done;
	}

	if (smc_proxy_cmd->timed_out) {
		if (call->quiet_silence)
			SMI_DEV_DBG(cmd->dev, "%s timed out", call->name);
		else
			SMI_DEV_ERR(cmd->dev, "%s timed out", call->name);
		ret = -ETIMEDOUT;
		goto gave_up;
	}

	if (smc_proxy_cmd->cmd_rcode != 0) {
		ret = (smc_proxy_cmd->cmd_rcode == -ETIME)
			      ? -ETIMEDOUT
			      : smc_proxy_cmd->cmd_rcode;
		if (!smi_cmd_log_detail(cmd->dev, cmd->tp, call->name, ret,
					smc_proxy_cmd->fail_detail))
			SMI_DEV_ERR(cmd->dev, "%s request failed (%d)",
				    call->name, ret);
		smc_proxy_request_abort(smc_proxy_cmd);
		goto done;
	}

	if (cmd_id != SMC_CMD_ID_HEARTBEAT)
		SMI_DEV_DBG(
			cmd->dev,
			"Command processed successfully, rcode: %d cmd_id: %d",
			smc_proxy_cmd->cmd_rcode, cmd_id);

	if (desc->respond) {
		if (attempt)
			attempt->answered = true;
		ret = desc->respond(&ctx);
		if (ctx.session_over)
			WRITE_ONCE(cmd->session_over, true);
		err = ret ? ret : ctx.answer_errno;
		if (attempt)
			attempt->refused =
				err && call->quiet_refusal && ctx.refused;
		if (err && (!smi_cmd_kernel_call(call) ||
			    (call->quiet_refusal && ctx.refused) ||
			    smi_cmd_again(&ctx, call)))
			SMI_DEV_DBG(cmd->dev,
				    "%s response returned %d (reason 0x%x)",
				    call->name, err, ctx.reason);
		else if (err)
			SMI_DEV_ERR_RATELIMITED(
				cmd->dev,
				"%s response failed (%d, reason 0x%x)",
				call->name, err, ctx.reason);
	}

	goto done;

gave_up:
	if (smi_transport_states_verbs(cmd->tp) &&
	    smc_proxy_orphan(smc_proxy_cmd))
		return ret;
	smc_proxy_request_abort(smc_proxy_cmd);
	if (region_acquired) {
		smi_transport_retire_region(cmd->tp, region,
					    ctx.payload_address);
		region_acquired = false;
	}

done:
	if (smc_proxy_cmd)
		smc_proxy_tag_release(smc_proxy_cmd);
	if (smc_proxy_cmd && by_cid)
		smi_transport_cid_wake(cmd->tp);
	if (region_acquired)
		smi_transport_put_region(cmd->tp, region, ctx.payload_address);

	if (smi_cmd_again(&ctx, call)) {
		const unsigned long retry_left =
			smi_jiffies_left(jiffies, retry_deadline);

		if (!retry_left) {
			SMI_DEV_ERR(cmd->dev,
				    "%s: the card took nothing for %u ms",
				    call->name,
				    jiffies_to_msecs(retry_budget_jiffies));
			if (attempt)
				attempt->refused = false;
			return ret;
		}
		err = smi_cmd_pause(retry_left, &pause_ms, media);
		if (err)
			return err;
		goto again;
	}

	return ret;
}

int smi_cmd_send_slice(struct smi_cmd *cmd, int cmd_id, uint32_t flags,
		       const void *arg, void *data_buf, uint32_t data_size,
		       struct smi_attempt *attempt)
{
	const struct smi_cmd_desc *desc;
	struct smi_cmd_call call;

	if (!cmd || !cmd->wire_ops)
		return -EINVAL;

	if (cmd_id == SMC_CMD_ID_UNKNOWN) {
		SMI_DEV_ERR(cmd->dev, "Unable to allocate command id");
		return -EIO;
	}

	if (cmd_id != SMC_CMD_ID_HEARTBEAT)
		SMI_DEV_DBG(cmd->dev,
			    "Submitting command [%d] flags 0x%08x resp len %d",
			    cmd_id, flags, data_size);

	desc = cmd->wire_ops->find(cmd_id);
	if (!desc) {
		SMI_DEV_DBG(cmd->dev,
			    "command id %d: no row in this generation", cmd_id);
		return -EOPNOTSUPP;
	}

	call = (struct smi_cmd_call){ .opcode = desc->opcode,
				      .name = desc->name,
				      .quiet_refusal =
					      desc->respond_error_is_data,
				      .quiet_silence = desc->silence_is_data,
				      .region = desc->region };
	return smi_cmd_run(cmd, desc, &call, cmd_id, flags, arg, data_buf,
			   data_size, attempt);
}

int smi_cmd_send_verb(struct smi_cmd *cmd, const struct smi_verb_req *req,
		      struct smi_verb_ans *ans)
{
	const struct smi_cmd_desc *desc;
	struct smi_cmd_call call;

	if (!cmd || !cmd->wire_ops || !req || !ans)
		return -EINVAL;

	desc = cmd->wire_ops->find(SMC_CMD_ID_RAW);
	if (!desc)
		return -EOPNOTSUPP;

	SMI_DEV_DBG(cmd->dev, "Submitting verb 0x%04x in %u+%u out %u",
		    req->opcode, req->hdr_len, req->data_len,
		    req->out_data_cap);

	call = (struct smi_cmd_call){ .opcode = req->opcode,
				      .name = req->name ? req->name
							: desc->name,
				      .quiet_refusal = req->refusal_is_answer,
				      .user = req->user };
	return smi_cmd_run(cmd, desc, &call, SMC_CMD_ID_RAW, 0, req, ans,
			   sizeof(*ans), &ans->attempt);
}

int smi_cmd_send(struct smi_cmd *cmd, int cmd_id, uint32_t flags,
		 void *data_buf, uint32_t data_size)
{
	return smi_cmd_send_slice(cmd, cmd_id, flags, NULL, data_buf, data_size,
				  NULL);
}

void smi_cmd_dump_log(struct smi_cmd *cmd)
{
	if (cmd)
		smi_card_log_read(&cmd->log, cmd->dev, cmd->tp);
}

struct smi_cmd *smi_cmd_bring_up(struct device *dev, struct smi_transport *tp)
{
	struct smc_proxy_instance *proxy;
	struct smi_cmd *cmd;
	int ret;

	cmd = devm_kzalloc(dev, sizeof(*cmd), GFP_KERNEL);
	if (!cmd)
		return ERR_PTR(-ENOMEM);
	cmd->dev = dev;
	cmd->tp = tp;
	smi_card_log_init(&cmd->log);

	ret = smi_transport_start(tp);
	if (ret)
		goto fail;

	SMI_DEV_DBG(dev, "Initializing SMC proxy for command-plane");
	proxy = smc_proxy_init(dev, tp, smi_transport_get_fal(tp),
			       smi_transport_tx_capacity(tp));
	if (IS_ERR(proxy)) {
		ret = PTR_ERR(proxy);
		goto fail;
	}
	cmd->proxy = proxy;

	ret = smc_proxy_bind_callback(cmd->proxy, smc_proxy_callback);
	if (ret)
		goto fail;
	return cmd;
fail:
	smi_cmd_deinit(cmd);
	return ERR_PTR(ret);
}

struct smi_cmd *smi_cmd_init(struct device *dev,
			     struct smi_cmd_resource_view *view,
			     FW_IF_TYPE type, uint8_t attach_reason)
{
	struct smi_transport *tp;
	struct smi_cmd *cmd;

	if (!dev)
		return ERR_PTR(-EINVAL);
	if (view &&
	    (view->queue_size > U32_MAX || view->payload_size > U32_MAX)) {
		SMI_DEV_ERR(dev,
			    "window over 4 GiB: queue %zu B, payload %zu B",
			    view->queue_size, view->payload_size);
		return ERR_PTR(-EINVAL);
	}

	{
		const struct smi_transport_res res = {
			view ? view->queue_base : NULL,
			view ? (uint32_t)view->queue_size : 0u,
			view ? view->payload_base : NULL,
			view ? (uint32_t)view->payload_size : 0u,
			view ? view->stop : NULL,
		};

		tp = smi_transport_create(dev, type, &res);
	}
	if (IS_ERR(tp))
		return ERR_CAST(tp);

	cmd = smi_cmd_bring_up(dev, tp);
	if (!IS_ERR(cmd))
		cmd->attach_reason = attach_reason;
	return cmd;
}

uint32_t smi_cmd_session(const struct smi_cmd *cmd)
{
	return cmd ? smc_proxy_session(cmd->proxy) : 0;
}

void smi_cmd_set_session(struct smi_cmd *cmd, uint32_t session,
			 bool (*ours)(const uint8_t *entry, uint32_t session))
{
	smc_proxy_set_session(cmd->proxy, session, ours);
	smi_card_log_forget(&cmd->log);
}

uint8_t smi_cmd_attach_reason(const struct smi_cmd *cmd)
{
	return cmd ? cmd->attach_reason : 0;
}

static void smi_cmd_unsettle(struct smi_cmd *cmd)
{
	if (!cmd || !cmd->wire_ops)
		return;

	cmd->wire_ops = NULL;
}

void smi_cmd_deinit(struct smi_cmd *cmd)
{
	int ret;

	if (!cmd)
		return;

	smi_cmd_unsettle(cmd);

	smi_transport_stop(cmd->tp);

	ret = smc_proxy_close(cmd->proxy);
	if (ret && ret != -EPERM)
		dev_err(cmd->dev, "Failed to close the smc proxy %d\n", ret);

	smi_card_log_stop(&cmd->log, cmd->dev, cmd->tp);
	smi_transport_invalidate_io(cmd->tp);
}

void smi_cmd_quiesce(struct smi_cmd *cmd)
{
	if (!cmd)
		return;

	smi_transport_stop(cmd->tp);
	smc_proxy_drain_all(cmd->proxy);
}

int smi_cmd_check_compatibility(struct smi_cmd *cmd, uint16_t major,
				uint16_t minor)
{
	if (!cmd)
		return -EINVAL;

	return smi_transport_check_compatibility(cmd->tp, major, minor);
}

bool smi_cmd_deadline_pending(void *handle)
{
	struct smi_cmd *cmd = (struct smi_cmd *)handle;

	return cmd ? smc_proxy_deadline_pending(cmd->proxy) : false;
}

uint32_t smi_cmd_eeprom_bytes(struct smi_cmd *cmd)
{
	return (cmd && cmd->wire_ops) ? cmd->wire_ops->eeprom_bytes(cmd) : 0u;
}

int smi_cmd_identity(struct smi_cmd *cmd, struct smc_control_ctx *smc_ctx,
		     struct smi_fw_version *out)
{
	if (!cmd || !out)
		return -EINVAL;
	if (!cmd->wire_ops)
		return -EOPNOTSUPP;

	return cmd->wire_ops->identity(smc_ctx, out);
}

bool smi_cmd_publishes(struct smi_cmd *cmd)
{
	return cmd && smi_transport_publishes(cmd->tp);
}

const struct smi_pub_layout *smi_cmd_pub(struct smi_cmd *cmd)
{
	return smi_transport_pub(cmd ? cmd->tp : NULL);
}

int smi_cmd_user_verbs(struct smi_cmd *cmd, uint8_t **out, size_t *len)
{
	return cmd ? smi_boot_user_verbs(cmd->tp, out, len) : -EINVAL;
}

const char *smi_cmd_build_tag(struct smi_cmd *cmd)
{
	return cmd ? smi_transport_build_tag(cmd->tp) : "";
}

uint16_t smi_cmd_gens_bit(const struct smi_cmd *cmd)
{
	return (cmd && cmd->wire_ops) ? cmd->wire_ops->gens_bit : 0;
}

int smi_cmd_repo_read(struct smi_cmd *cmd, struct smc_control_ctx *smc_ctx,
		      const struct smi_repo_desc *desc, struct smi_repo *repo)
{
	if (!cmd || !cmd->wire_ops || !cmd->wire_ops->repo_read)
		return -EOPNOTSUPP;

	return cmd->wire_ops->repo_read(smc_ctx, desc, repo);
}

int smi_smc_repo_refresh(struct smc_control_ctx *smc, struct smi_repo *repos,
			 uint32_t cnt, uint32_t asked)
{
	if (!smc || !smc->cmd || !smc->cmd->wire_ops)
		return -ENODEV;
	if ((asked >= cnt) || !smi_repo_records(&repos[asked]))
		return -EINVAL;

	return smc->cmd->wire_ops->repo_refresh(smc, repos, cnt, asked);
}

bool smi_cmd_window_answers(struct smi_cmd *cmd)
{
	return cmd && smi_boot_window_answers(cmd->tp);
}

static int smi_cmd_settle_once(struct smi_cmd *cmd)
{
	uint32_t gens;
	size_t i;
	int ret = -EOPNOTSUPP;

	gens = smi_transport_gens(cmd->tp);

	for (i = 0; i < ARRAY_SIZE(smi_wires); i++) {
		const struct smi_wire_ops *ops = smi_wires[i];

		if (!(gens & ops->gens_bit))
			continue;

		cmd->wire_ops = ops;

		ret = ops->attach(cmd);
		if (!ret) {
			SMI_DEV_INFO(cmd->dev, "wire generation %s settled",
				     ops->name);
			return 0;
		}

		smi_cmd_unsettle(cmd);

		if (ret != -EOPNOTSUPP)
			return ret;
	}

	SMI_DEV_ERR(cmd->dev, "no supported wire generation (card states 0x%x)",
		    gens);
	return ret;
}

bool smi_cmd_stopping(struct smi_cmd *cmd)
{
	return cmd && smi_transport_stopping(cmd->tp);
}

void smi_cmd_attached(struct smi_cmd *cmd)
{
	if (cmd)
		smi_transport_attached(cmd->tp);
}

int smi_cmd_settle(struct smi_cmd *cmd)
{
	unsigned long t0 = jiffies;
	unsigned int tries;
	int ret;

	if (!cmd)
		return -EINVAL;

	for (tries = 0;; tries++) {
		ret = smi_cmd_settle_once(cmd);
		if (ret != -ETIMEDOUT || tries == SMI_SETTLE_RETRIES)
			break;
		if (smi_transport_stopping(cmd->tp))
			return -ECANCELED;
		msleep(SMI_SETTLE_RETRY_INTERVAL_MS);
	}

	if (!ret && tries)
		SMI_DEV_INFO(cmd->dev, "card answered after %u ms",
			     jiffies_to_msecs(jiffies - t0));
	else if (ret == -ETIMEDOUT)
		SMI_DEV_ERR(cmd->dev,
			    "card silent for %u ms: no wire generation",
			    jiffies_to_msecs(jiffies - t0));

	return ret;
}
