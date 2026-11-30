// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/kernel.h>
#include <linux/pci.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/utsname.h>

#include "transport/smi_transport.h"

#include "smi_v2_cmd.h"
#include "smi_build_id.h"
#include "smi_cmd.h"
#include "smi_log.h"
#include "smi_smc_internal.h"
#include "smi_v2_pub.h"
#include "smi_verb.h"

enum {
	SMI_V2_CMD_ID_HOST_INFO = SMC_CMD_ID_WIRE,
};

static bool smi_v2_refused(uint8_t status)
{
	return status && (SMI_V2_STATUS_CLASS(status) <= SMI_V2_CLASS_RETRY);
}

bool smi_v2_nothing_taken(uint8_t status)
{
	return SMI_V2_STATUS_CONGESTED == status;
}

static inline const struct smi_v2_rsp *
smi_v2_answer(const struct smi_pending *cmd)
{
	return (const struct smi_v2_rsp *)cmd->completion;
}

bool smi_v2_matches_reply(const struct smi_pending *cmd, const uint8_t *entry,
			  uint32_t len)
{
	struct smi_v2_rsp rsp;

	if (len != sizeof(rsp))
		return false;
	memcpy(&rsp, entry, sizeof(rsp));
	return rsp.session == cmd->session;
}

static uint32_t smi_v2_session(const struct smi_cmd_ctx *ctx)
{
	if (SMI_V2_OPCODE_OPEN_SESSION == ctx->verb->opcode)
		return ctx->flags;
	return smi_cmd_session(ctx->proxy_cmd->cmd_arg);
}

static void smi_v2_note(struct smi_cmd_ctx *ctx, const struct smi_v2_rsp *rsp)
{
	ctx->refused = smi_v2_refused(rsp->status);
	ctx->nothing_taken = smi_v2_nothing_taken(rsp->status);
	if (SMI_V2_STATUS_RESYNC == rsp->status)
		ctx->session_over = true;
}

static int smi_v2_stage(struct smi_cmd_ctx *ctx, const struct smi_verb_req *req)
{
	int ret = 0;

	if (req->hdr_len != ctx->verb->args_len)
		return -EINVAL;
	if (req->data_len > ctx->verb->in_max)
		return -EMSGSIZE;
	ctx->hdr_len = req->hdr_len;
	ctx->in_len = req->hdr_len + req->data_len;
	if (req->hdr_len)
		ret = smi_transport_write(ctx->tp, ctx->payload_address,
					  req->head, req->hdr_len);
	if (!ret && req->data_len)
		ret = smi_transport_write(ctx->tp,
					  ctx->payload_address + req->hdr_len,
					  req->data, req->data_len);
	if (ret) {
		SMI_DEV_ERR(ctx->dev, "Failed to write payload data");
		return -EIO;
	}
	return 0;
}

static int smi_v2_submit(struct smi_cmd_ctx *ctx, uint8_t host_ctx)
{
	struct smi_pending *cmd = ctx->proxy_cmd;
	struct smi_v2_req frame = { 0 };

	cmd->session = smi_v2_session(ctx);
	cmd->matches_reply = smi_v2_matches_reply;

	frame.opcode = ctx->verb->opcode;
	frame.hdr_len = ctx->hdr_len;
	frame.cid = cmd->cmd_cid;
	frame.ctx = host_ctx;
	frame.slice_off = ctx->slice_off;
	frame.slice_len = ctx->payload_size;
	frame.in_len = ctx->in_len;
	frame.session = cmd->session;
	return smc_proxy_submit(cmd, &frame, sizeof(frame));
}

int smi_v2_split(struct smi_cmd_ctx *ctx, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans)
{
	const struct smi_v2_rsp *rsp = smi_v2_answer(ctx->proxy_cmd);
	const uint32_t room = min(rsp->out_len, req->out_data_cap);
	int ret = 0;

	ans->status = rsp->status;
	ans->reason = rsp->reason;
	ans->val = rsp->val;
	ans->data_len = rsp->out_len;
	ctx->reason = rsp->reason;
	if (rsp->out_len > ctx->verb->out_max)
		ret = -EPROTO;
	else if (room)
		ret = smi_transport_read(ctx->tp, ctx->payload_address,
					 req->out_data, room);
	ans->data_lost = ret != 0;
	if (!ret)
		smi_v2_note(ctx, rsp);
	return ret;
}

static const struct smi_verb_req smi_v2_no_body;

static int empty_prep(struct smi_cmd_ctx *ctx)
{
	return smi_v2_stage(ctx, &smi_v2_no_body);
}

static int smi_v2_rcode(struct smi_cmd_ctx *ctx)
{
	struct smi_verb_ans ans;
	int ret = smi_v2_split(ctx, &smi_v2_no_body, &ans);

	return ret ? ret : smi_v2_status_to_errno(ans.status);
}

static int frame_build(struct smi_cmd_ctx *ctx)
{
	return smi_v2_submit(ctx, 0);
}

static int status_respond(struct smi_cmd_ctx *ctx)
{
	return smi_v2_rcode(ctx);
}

void smi_v2_host_info_fill(struct device *dev, uint8_t reason,
			   struct smi_v2_host_info_in *in)
{
	*in = (struct smi_v2_host_info_in){
		.unix_time_s = (uint64_t)ktime_get_real_seconds(),
		.uptime_s = (uint32_t)ktime_get_boottime_seconds(),
		.drv_build = MANGO_BUILD_ID,
		.reason = reason,
	};
	if (dev_is_pci(dev)) {
		struct pci_dev *pdev = to_pci_dev(dev);

		in->bdf = ((uint32_t)pci_domain_nr(pdev->bus) << 16) |
			  pci_dev_id(pdev);
	}
	strscpy_pad(in->kernel_release, init_utsname()->release,
		    sizeof(in->kernel_release));
}

static void host_info_req(const struct smi_cmd_ctx *ctx,
			  struct smi_v2_host_info_in *in,
			  struct smi_verb_req *req)
{
	smi_v2_host_info_fill(ctx->dev, (uint8_t)ctx->flags, in);
	*req = (struct smi_verb_req){ .head = in, .hdr_len = sizeof(*in) };
}

static int host_info_prep(struct smi_cmd_ctx *ctx)
{
	struct smi_v2_host_info_in in;
	struct smi_verb_req req;

	host_info_req(ctx, &in, &req);
	return smi_v2_stage(ctx, &req);
}

static int raw_prep(struct smi_cmd_ctx *ctx)
{
	return smi_v2_stage(ctx, ctx->arg);
}

static int raw_build(struct smi_cmd_ctx *ctx)
{
	const struct smi_verb_req *req = ctx->arg;

	return smi_v2_submit(ctx, req->ctx);
}

static int raw_respond(struct smi_cmd_ctx *ctx)
{
	struct smi_verb_ans *ans = ctx->data_buf;
	int ret = smi_v2_split(ctx, ctx->arg, ans);

	ctx->answer_errno =
		(SMI_V2_CLASS_PROGRESS == SMI_V2_STATUS_CLASS(ans->status))
			? 0
			: smi_v2_status_to_errno(ans->status);
	return ret;
}

static int open_session_verdict(uint8_t status)
{
	int ret;

	if (status == SMI_V2_STATUS_SUCCESS)
		return 0;
	if (status == SMI_V2_STATUS_BAD_OPCODE)
		return -EOPNOTSUPP;
	if (status == SMI_V2_STATUS_TIMEOUT)
		return -ETIME;

	ret = smi_v2_status_to_errno(status);
	return ret ? ret : -EPROTO;
}

static int open_session_respond(struct smi_cmd_ctx *ctx)
{
	uint8_t *status = ctx->data_buf;
	struct smi_verb_ans ans;
	int ret;

	if (!status || (ctx->data_size < sizeof(*status)))
		return -EINVAL;
	ret = smi_v2_split(ctx, &smi_v2_no_body, &ans);
	if (!ret)
		*status = ans.status;
	return ret;
}

#define SMI_V2_QUIESCE_STEP_MS (100u)
#define SMI_V2_QUIESCE_MARGIN_MS (100u)

int smi_v2_open_session_step(uint8_t status,
			     struct smi_v2_open_session_walk *walk)
{
	if (SMI_V2_STATUS_SUCCESS == status)
		return 0;
	if (SMI_V2_STATUS_QUIESCING != status) {
		walk->refused = status;
		return open_session_verdict(status);
	}
	walk->waited_ms += SMI_V2_QUIESCE_STEP_MS;
	if (walk->waited_ms > walk->bound_ms)
		return -EBUSY;
	return (int)SMI_V2_QUIESCE_STEP_MS;
}

static const struct smi_cmd_desc smi_v2_table[] = {
	{
		.id = SMC_CMD_ID_OPEN_SESSION,
		.opcode = SMI_V2_OPCODE_OPEN_SESSION,
		.name = "open_session",
		.needs_data_buf = true,
		.needs_data_size = true,
		.prep = empty_prep,
		.build = frame_build,
		.respond = open_session_respond,
		.respond_error_is_data = true,
		.silence_is_data = true,
	},
	{
		.id = SMC_CMD_ID_HEARTBEAT,
		.opcode = SMI_V2_OPCODE_PING,
		.name = "ping",
		.prep = empty_prep,
		.build = frame_build,
		.respond = status_respond,
	},
	{
		.id = SMI_V2_CMD_ID_HOST_INFO,
		.opcode = SMI_V2_OPCODE_HOST_INFO,
		.name = "host_info",
		.prep = host_info_prep,
		.build = frame_build,
		.respond = status_respond,
		.respond_error_is_data = true,
		.silence_is_data = true,
	},
	{
		.id = SMC_CMD_ID_RAW,
		.name = "raw",
		.needs_data_buf = true,
		.prep = raw_prep,
		.build = raw_build,
		.respond = raw_respond,
	},
};

static const struct smi_cmd_desc *smi_v2_cmd_find(int id)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(smi_v2_table); i++) {
		if (smi_v2_table[i].id == id)
			return &smi_v2_table[i];
	}

	return NULL;
}

static bool smi_v2_verb(struct smi_transport *tp,
			const struct smi_cmd_desc *desc, uint16_t opcode,
			struct smi_desc_verb *out)
{
	const struct smi_desc_verb *v = smi_transport_verb(tp, opcode);

	(void)desc;

	if (!v)
		return false;

	*out = *v;
	return true;
}

static bool smi_v2_frame_ours(const uint8_t *entry, uint32_t session)
{
	struct smi_v2_rsp rsp;

	memcpy(&rsp, entry, sizeof(rsp));
	return rsp.session == session;
}

static uint32_t smi_v2_new_session(void)
{
	uint32_t s;

	do {
		s = get_random_u32();
	} while (!s);
	return s;
}

static void smi_v2_host_info(struct smi_cmd *cmd)
{
	int ret;

	if (!smi_transport_verb(smi_cmd_tp(cmd), SMI_V2_OPCODE_HOST_INFO))
		return;
	ret = smi_cmd_send(cmd, SMI_V2_CMD_ID_HOST_INFO,
			   smi_cmd_attach_reason(cmd), NULL, 0);
	if (ret)
		SMI_DEV_DBG(smi_cmd_dev(cmd), "host_info: %d", ret);
}

static const uint16_t smi_v2_needed[] = {
	SMI_V2_OPCODE_OPEN_SESSION,
	SMI_V2_OPCODE_FLASH_WRITE,
	SMI_V2_OPCODE_FLASH_COPY,
	SMI_V2_OPCODE_BOOT_SELECT,
};

static int smi_v2_attach(struct smi_cmd *cmd)
{
	struct smi_transport *tp = smi_cmd_tp(cmd);
	struct smi_v2_open_session_walk walk = {
		.bound_ms = smi_transport_verb_longest_ms(tp) +
			    SMI_V2_QUIESCE_MARGIN_MS,
	};
	const uint32_t session = smi_v2_new_session();
	unsigned int i;
	int ret, sent;

	if (!(smi_transport_gens(tp) & SMI_V2_GEN_BIT))
		return -EOPNOTSUPP;
	for (i = 0; i < ARRAY_SIZE(smi_v2_needed); i++) {
		if (smi_transport_verb(tp, smi_v2_needed[i]))
			continue;
		SMI_DEV_ERR(
			smi_cmd_dev(cmd),
			"the descriptor states no verb 0x%04x this driver needs",
			smi_v2_needed[i]);
		return -EPROTO;
	}

	do {
		uint8_t status = 0;

		sent = smi_cmd_send(cmd, SMC_CMD_ID_OPEN_SESSION, session,
				    &status, sizeof(status));
		ret = sent ? sent : smi_v2_open_session_step(status, &walk);
		if (ret > 0 && smi_cmd_stopping(cmd))
			ret = -ECANCELED;
		if (ret > 0)
			msleep(ret);
	} while (ret > 0);

	if (!sent && ret < 0 && ret != -ECANCELED && ret != -EOPNOTSUPP) {
		if (walk.refused)
			SMI_DEV_ERR(smi_cmd_dev(cmd),
				    "open session refused: status 0x%x",
				    walk.refused);
		else
			SMI_DEV_ERR(
				smi_cmd_dev(cmd),
				"open session: an earlier session's request does not end (%u ms)",
				walk.waited_ms);
	}
	if (ret)
		return ret;
	if (walk.waited_ms)
		SMI_DEV_INFO(smi_cmd_dev(cmd),
			     "open session: lane cleared after %u ms",
			     walk.waited_ms);
	smi_cmd_set_session(cmd, session, smi_v2_frame_ours);
	smi_v2_host_info(cmd);
	return 0;
}

static int smi_v2_identity(struct smc_control_ctx *smc_ctx,
			   struct smi_fw_version *out)
{
	return smi_transport_build(smi_cmd_tp(smc_ctx->cmd), out);
}

static uint32_t smi_v2_eeprom_bytes(struct smi_cmd *cmd)
{
	return smi_transport_limits(smi_cmd_tp(cmd)).eeprom_bytes;
}

const struct smi_wire_ops smi_v2_wire_ops = {
	.name = "v2",
	.gens_bit = SMI_V2_GEN_BIT,
	.media_write_op = SMI_V2_OPCODE_FLASH_WRITE,
	.find = smi_v2_cmd_find,
	.verb = smi_v2_verb,
	.attach = smi_v2_attach,
	.repo_read = smi_v2_pub_repo_read,
	.repo_refresh = smi_v2_pub_repo_refresh,
	.identity = smi_v2_identity,
	.eeprom_bytes = smi_v2_eeprom_bytes,
};
