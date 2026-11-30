// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/build_bug.h>
#include <linux/capability.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/panic.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <mango_compat/panic.h>

#include "backend/smi_smc_control.h"
#include "backend/transport/smi_pub.h"

#include "smi_gate.h"
#include "smi_rpc.h"
#include "smi_top.h"

static_assert(sizeof(struct smi_call_req) == 8, "a call's head is 8 bytes");
static_assert(sizeof(struct smi_call_result) == 16,
	      "a call's result is 16 bytes");

int smi_verb_call(struct pf_dev_struct *pf_dev, const struct smi_verb_req *req,
		  struct smi_verb_ans *ans)
{
	if (!pf_dev || !req || !ans)
		return -EINVAL;

	return smi_smc_call(pf_dev->smc_ctx, req, ans);
}

bool smi_verb_record(struct pf_dev_struct *pf_dev, uint16_t opcode,
		     struct smi_desc_verb *out)
{
	return pf_dev && smi_smc_verb(pf_dev->smc_ctx, opcode, out);
}

const struct smi_desc_port *smi_desc_port_records(struct pf_dev_struct *pf_dev,
						  uint32_t *cnt)
{
	return smi_smc_ports(pf_dev ? pf_dev->smc_ctx : NULL, cnt);
}

uint32_t smi_verb_cap(struct pf_dev_struct *pf_dev, uint16_t opcode)
{
	struct smi_desc_verb verb;

	return smi_verb_record(pf_dev, opcode, &verb) ? smi_verb_chunk(&verb)
						      : 0;
}

int smi_verb_run(struct pf_dev_struct *pf_dev, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans)
{
	int ret = smi_verb_call(pf_dev, req, ans);

	return ret ? ret : smi_v2_status_to_errno(ans->status);
}

int smi_pub_section_len(struct pf_dev_struct *pf_dev, uint16_t kind,
			uint16_t inst)
{
	return pf_dev ? smi_smc_pub_len(pf_dev->smc_ctx, kind, inst)
		      : -EOPNOTSUPP;
}

int smi_pub_section_read(struct pf_dev_struct *pf_dev, uint16_t kind,
			 uint16_t inst, uint32_t at, void *buf, size_t len)
{
	return pf_dev ? smi_smc_pub_get(pf_dev->smc_ctx, kind, inst, at, buf,
					len)
		      : -EINVAL;
}

bool smi_pub_stopped(struct pf_dev_struct *pf_dev)
{
	return smi_smc_halted(pf_dev->smc_ctx);
}

int smi_pub_card_read(struct pf_dev_struct *pf_dev, struct smi_pub_card *out)
{
	if (!pf_dev || !out)
		return -EINVAL;
	return smi_smc_pub_card(pf_dev->smc_ctx, out, sizeof(*out));
}

bool smi_pub_blocks_reset(struct pf_dev_struct *pf_dev)
{
	struct smi_pub_card card;
	int ret;

	if (!smi_pf_dev_answers(pf_dev) || !smi_pf_dev_v2(pf_dev))
		return false;
	ret = smi_pub_card_read(pf_dev, &card);
	if ((ret == -EOPNOTSUPP) || (ret == -EPROTO))
		return false;
	if (ret)
		return true;
	return card.storage_busy != 0;
}

int smi_rpc_check(const struct smi_call_req *req, size_t in_len, size_t out_len,
		  enum smi_rpc_scope label, const struct smi_desc_verb *verb)
{
	size_t body;

	if ((in_len < sizeof(*req)) ||
	    (out_len < sizeof(struct smi_call_result)))
		return -EINVAL;
	if (req->rsvd0 || req->rsvd1 || (label > SMI_RPC_DEBUG_WRITE_FULL))
		return -EINVAL;
	if (!verb || !smi_verb_for_user(verb))
		return -EOPNOTSUPP;
	if ((uint32_t)label + 1 < verb->scope)
		return -EPERM;
	if ((SMI_RPC_DEBUG_WRITE_FULL == label) && !capable(CAP_SYS_RAWIO))
		return -EPERM;
	body = in_len - sizeof(*req);
	if ((body < verb->args_len) || (body - verb->args_len > verb->in_max))
		return -EINVAL;
	return 0;
}

static int smi_rpc_fenced(struct pf_dev_struct *pf_dev,
			  const struct smi_verb_req *req,
			  struct smi_verb_ans *ans)
{
	void *fence = smi_reset_fence(pf_dev);
	int ret;

	if (IS_ERR(fence))
		return PTR_ERR(fence);
	ret = smi_verb_call(pf_dev, req, ans);
	smi_reset_unfence(pf_dev, fence);
	return ret;
}

static void smi_rpc_taint(struct pf_dev_struct *pf_dev)
{
	static unsigned long tainted;

	if (!test_and_set_bit(0, &tainted)) {
		dev_warn(pf_dev->dev,
			 "%s(%d): has requested full access to the card\n",
			 current->comm, task_pid_nr(current));
		add_taint(MANGO_TAINT_FWCTL, LOCKDEP_STILL_OK);
	}
}

void *smi_rpc_call(struct smi_file *file, struct pf_dev_struct *pf_dev,
		   enum smi_rpc_scope scope, const void *in, size_t in_len,
		   size_t *out_len)
{
	const struct smi_call_req *req = in;
	struct smi_verb_req vreq = { .user = true, .name = "call" };
	struct smi_verb_ans ans = { 0 };
	struct smi_call_result *res;
	struct smi_desc_verb verb;
	bool listed;
	size_t room;
	int ret;

	listed = (in_len >= sizeof(*req)) &&
		 smi_verb_record(pf_dev, req->opcode, &verb);
	ret = smi_rpc_check(req, in_len, *out_len, scope,
			    listed ? &verb : NULL);
	if (ret)
		return ERR_PTR(ret);
	if (scope >= SMI_RPC_DEBUG_WRITE)
		smi_rpc_taint(pf_dev);

	room = min_t(size_t, *out_len - sizeof(*res), verb.out_max);
	res = kvzalloc(sizeof(*res) + room, GFP_KERNEL);
	if (!res)
		return ERR_PTR(-ENOMEM);
	vreq.opcode = req->opcode;
	vreq.head = req + 1;
	vreq.hdr_len = verb.args_len;
	vreq.data = (const uint8_t *)(req + 1) + verb.args_len;
	vreq.data_len = in_len - sizeof(*req) - verb.args_len;
	vreq.out_data = res + 1;
	vreq.out_data_cap = room;

	if (mutex_lock_interruptible(&file->lock)) {
		kvfree(res);
		return ERR_PTR(-EINTR);
	}
	ret = smi_file_ctx_locked(file, pf_dev, &vreq.ctx);
	if (!ret)
		ret = smi_rpc_fenced(pf_dev, &vreq, &ans);
	mutex_unlock(&file->lock);
	ret = smi_call_result_of(ret, &ans, room, res);
	if (ret) {
		kvfree(res);
		return ERR_PTR(ret);
	}
	*out_len = sizeof(*res) + res->out_len;
	return res;
}

int smi_call_result_of(int ret, const struct smi_verb_ans *ans, size_t room,
		       struct smi_call_result *res)
{
	const bool lost = ans->data_lost;

	if (!ans->attempt.sent)
		return ret ? ret : -EIO;
	*res = (struct smi_call_result){ .answered = ans->attempt.answered };
	if (ans->attempt.answered) {
		res->status = ans->status;
		res->reason = ans->reason;
		res->val = ans->val;
		res->out_len = lost ? 0 : min_t(u32, ans->data_len, room);
		res->flags =
			lost ? SMI_CALL_OUT_LOST
			     : ((ans->data_len > room) ? SMI_CALL_OUT_CUT : 0);
	}
	return 0;
}

void *smi_rpc_info(struct pf_dev_struct *pf_dev, size_t *length)
{
	uint8_t *recs = NULL;
	int ret;

	if (!pf_dev || !length)
		return ERR_PTR(-EINVAL);

	ret = smi_smc_user_verbs(pf_dev->smc_ctx, &recs, length);
	return ret ? ERR_PTR(ret) : recs;
}
