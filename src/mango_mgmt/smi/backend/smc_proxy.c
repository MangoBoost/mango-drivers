// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/atomic.h>
#include <linux/bitmap.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/jiffies.h>
#include <linux/kthread.h>
#include <linux/slab.h>

#include <mango_compat/delay.h>

#include "smc_proxy.h"
#include "smi_transport.h"

#define SMC_PROXY_MSLEEP_1S (1000)

#define SMC_PROXY_RING_FULL_US (1000)

#define SMC_CID_FMT "inst%u/cid%u"
#define SMC_CID_ARG(inst, c) (unsigned int)(inst)->proxy_id, (unsigned int)(c)

static atomic_t smc_proxy_next_id = ATOMIC_INIT(0);

struct smc_proxy_instance {
	FW_IF_CFG *fw_if_handle;
	struct smi_transport *tp;
	uint8_t proxy_id;
	smc_proxy_event_callback *event_cb;
	struct mutex lifecycle_lock;
	struct mutex lock;
	struct task_struct *response_thread;
	struct smi_pending cmds[SMC_PROXY_MAX_CIDS];
	DECLARE_BITMAP(tags, SMC_PROXY_MAX_CIDS);
	uint16_t next_cid;
	uint32_t tx_cap;
	bool initialised;
	bool draining;
	u32 session;
	bool (*ours)(const uint8_t *entry, u32 session);
	u32 stray_answers;
};

static inline uint16_t smc_proxy_rd16(const uint8_t *p)
{
	__le16 v;

	memcpy(&v, p, sizeof(v));
	return le16_to_cpu(v);
}

static inline uint32_t smc_proxy_rd32(const uint8_t *p)
{
	__le32 v;

	memcpy(&v, p, sizeof(v));
	return le32_to_cpu(v);
}

static void smc_proxy_drain_inherited(struct smc_proxy_instance *inst)
{
	uint8_t entry[SMI_COMPLETION_FRAME_BYTES];
	unsigned int taken = 0;

	while (taken < SMC_PROXY_MAX_CIDS) {
		uint32_t len = sizeof(entry);

		if (inst->fw_if_handle->read(inst->fw_if_handle, 0, entry, &len,
					     0) != FW_IF_ERRORS_NONE)
			break;
		taken++;
	}

	if (taken)
		PR_INFO("inst%u: dropped %u answer(s) an earlier session left",
			inst->proxy_id, taken);
}

static bool smc_proxy_cmd_answerable(const struct smi_pending *cmd)
{
	return cmd->state == SMC_CMD_SUBMITTING || cmd->state == SMC_CMD_LIVE;
}

static bool smc_proxy_reply_is_for(const struct smi_pending *cmd,
				   const uint8_t *entry, uint32_t len)
{
	return !cmd->matches_reply || cmd->matches_reply(cmd, entry, len);
}

static void smc_proxy_cmd_answered(struct smc_proxy_instance *inst,
				   struct smi_pending *cmd)
{
	enum smc_proxy_event event = SMC_PROXY_EVENT_RESPONSE_COMPLETE;

	if (cmd->orphaned) {
		cmd->orphaned = false;
		cmd->expired = false;
		cmd->state = SMC_CMD_FREE;
		clear_bit(cmd->cmd_cid, inst->tags);
		event = SMC_PROXY_EVENT_ORPHAN_ANSWERED;
	} else {
		cmd->state = SMC_CMD_DONE;
	}

	if (inst->event_cb)
		inst->event_cb(inst->proxy_id, event, cmd);
}

static void smc_proxy_cmd_malformed(struct smc_proxy_instance *inst,
				    const uint8_t *entry, uint32_t len)
{
	struct smi_pending *cmd = NULL;
	uint16_t cid;

	if (!inst || !entry || len < sizeof(uint16_t)) {
		PR_ERR("Response of %u bytes carries no cid", len);
		return;
	}

	cid = smc_proxy_rd16(entry);
	if (cid >= SMC_PROXY_MAX_CIDS) {
		PR_ERR("Malformed response (%u bytes) names cid %u", len, cid);
		return;
	}

	mutex_lock(&(inst->lock));
	cmd = &inst->cmds[cid];
	if (smc_proxy_cmd_answerable(cmd) &&
	    smc_proxy_reply_is_for(cmd, entry, len)) {
		if (cmd->orphaned) {
			PR_ERR("[" SMC_CID_FMT
			       "] answer of %u B after its waiter left, not one envelope",
			       SMC_CID_ARG(inst, cid), len);
		} else {
			cmd->cmd_rcode = -EPROTO;
			cmd->fail_detail = len;
		}
		smc_proxy_cmd_answered(inst, cmd);
	}
	mutex_unlock(&(inst->lock));
}

static void smc_proxy_note_stray(struct smc_proxy_instance *inst,
				 const struct smi_pending *cmd,
				 const uint8_t *entry)
{
	if (!inst->draining && !(cmd && cmd->expired) && inst->ours &&
	    inst->ours(entry, inst->session)) {
		inst->stray_answers++;
		PR_DBG("inst%u: %u answer(s) of this session no request awaited",
		       inst->proxy_id, inst->stray_answers);
	}
}

static void smc_proxy_cmd_complete(struct smc_proxy_instance *inst,
				   const uint8_t *entry)
{
	struct smi_pending *cmd = NULL;
	uint16_t cid;

	if (!inst || !entry)
		return;

	cid = smc_proxy_rd16(entry);

	mutex_lock(&(inst->lock));
	if (cid >= SMC_PROXY_MAX_CIDS) {
		smc_proxy_note_stray(inst, NULL, entry);
		mutex_unlock(&(inst->lock));
		PR_ERR("Response cid %u out of range", cid);
		return;
	}
	cmd = &inst->cmds[cid];

	if (!smc_proxy_cmd_answerable(cmd)) {
		smc_proxy_note_stray(inst, cmd, entry);
		if (inst->draining)
			PR_DBG("[" SMC_CID_FMT
			       "] late response after shutdown drain",
			       SMC_CID_ARG(inst, cid));
		else if (cmd->expired)
			PR_DBG("[" SMC_CID_FMT
			       "] answer arrived after we gave up on it",
			       SMC_CID_ARG(inst, cid));
		else if (cmd->state == SMC_CMD_FREE)
			PR_INFO("[" SMC_CID_FMT
				"] answer for a request this session never sent",
				SMC_CID_ARG(inst, cid));
		else
			PR_ERR("[" SMC_CID_FMT "] unexpected response",
			       SMC_CID_ARG(inst, cid));
		mutex_unlock(&(inst->lock));
		return;
	}
	if (!smc_proxy_reply_is_for(cmd, entry, SMI_COMPLETION_FRAME_BYTES)) {
		PR_INFO("[" SMC_CID_FMT "] answer of another session",
			SMC_CID_ARG(inst, cid));
		mutex_unlock(&(inst->lock));
		return;
	}

	if (cmd->orphaned) {
		PR_DBG("[" SMC_CID_FMT "] answered after its waiter left",
		       SMC_CID_ARG(inst, cid));
	} else {
		memcpy(cmd->completion, entry, sizeof(cmd->completion));

		if (cmd->cmd_suppress_dbg == false)
			PR_DBG("[" SMC_CID_FMT
			       "] completion %08x %08x %08x %08x",
			       SMC_CID_ARG(inst, cid), smc_proxy_rd32(entry),
			       smc_proxy_rd32(entry + 4),
			       smc_proxy_rd32(entry + 8),
			       smc_proxy_rd32(entry + 12));
	}
	smc_proxy_cmd_answered(inst, cmd);
	mutex_unlock(&(inst->lock));
}

bool smc_proxy_deadline_pending(struct smc_proxy_instance *inst)
{
	bool pending = false;
	uint16_t cid;

	if (!inst)
		return false;

	mutex_lock(&(inst->lock));
	for (cid = 0; cid < SMC_PROXY_MAX_CIDS; cid++) {
		const struct smi_pending *cmd = &inst->cmds[cid];

		if ((cmd->state == SMC_CMD_LIVE) &&
		    time_before(jiffies, (unsigned long)cmd->cmd_deadline)) {
			pending = true;
			break;
		}
	}
	mutex_unlock(&(inst->lock));

	return pending;
}

static void smc_proxy_pending_drain(struct smc_proxy_instance *inst)
{
	struct smi_pending *cmd = NULL;
	uint16_t cid;

	if (!inst)
		return;

	mutex_lock(&(inst->lock));
	inst->draining = true;

	for (cid = 0; cid < SMC_PROXY_MAX_CIDS; cid++) {
		cmd = &inst->cmds[cid];
		if ((cmd->state != SMC_CMD_LIVE) || cmd->orphaned)
			continue;

		cmd->state = SMC_CMD_DONE;
		cmd->cmd_rcode = -ESHUTDOWN;
		PR_INFO("[" SMC_CID_FMT "] aborted (shutdown drain)",
			SMC_CID_ARG(inst, cid));

		if (inst->event_cb)
			inst->event_cb(inst->proxy_id,
				       SMC_PROXY_EVENT_RESPONSE_TIMEOUT, cmd);
	}
	mutex_unlock(&(inst->lock));
}

static void smc_proxy_pending_remove(struct smc_proxy_instance *inst,
				     struct smi_pending *ccmd)
{
	if (!inst || !ccmd)
		return;
	if (ccmd->cmd_cid >= SMC_PROXY_MAX_CIDS)
		return;

	mutex_lock(&(inst->lock));
	if (ccmd->state == SMC_CMD_LIVE) {
		ccmd->state = SMC_CMD_DONE;
		ccmd->cmd_rcode = -EIO;
		PR_DBG("[" SMC_CID_FMT "] removed",
		       SMC_CID_ARG(inst, ccmd->cmd_cid));
	}
	mutex_unlock(&(inst->lock));
}

static void smc_proxy_pending_check_timeout(struct smc_proxy_instance *inst)
{
	struct smi_pending *cmd = NULL;
	uint16_t cid;

	if (!inst)
		return;

	mutex_lock(&(inst->lock));
	for (cid = 0; cid < SMC_PROXY_MAX_CIDS; cid++) {
		cmd = &inst->cmds[cid];
		if ((cmd->state != SMC_CMD_LIVE) || cmd->orphaned)
			continue;

		if (time_before(cmd->cmd_deadline, jiffies)) {
			PR_DBG("[" SMC_CID_FMT "] timed out(timeout)",
			       SMC_CID_ARG(inst, cid));
			cmd->cmd_rcode = -ETIME;
			cmd->expired = true;
			if (inst->event_cb)
				inst->event_cb(inst->proxy_id,
					       SMC_PROXY_EVENT_RESPONSE_TIMEOUT,
					       cmd);
		}
	}
	mutex_unlock(&(inst->lock));
}

static int complete_response_thread(void *data)
{
	uint8_t ccmd[SMI_COMPLETION_FRAME_BYTES];
	uint32_t ccmd_size;
	struct smc_proxy_instance *smc_proxy_inst = NULL;
	bool response_failed = false;

	if (!data) {
		PR_ERR("Response thread null data arg");
		response_failed = true;
	} else {
		smc_proxy_inst = (struct smc_proxy_instance *)data;
	}

	while (1) {
		if (response_failed == false) {
			ccmd_size = sizeof(ccmd);

			if (smc_proxy_inst->fw_if_handle->read(
				    smc_proxy_inst->fw_if_handle, 0, ccmd,
				    &ccmd_size, 0) == FW_IF_ERRORS_NONE) {
				if (ccmd_size == sizeof(ccmd))
					smc_proxy_cmd_complete(smc_proxy_inst,
							       ccmd);
				else
					smc_proxy_cmd_malformed(smc_proxy_inst,
								ccmd,
								ccmd_size);
			}

			smc_proxy_pending_check_timeout(smc_proxy_inst);
		}

		if (kthread_should_stop()) {
			break;
		}

		mango_compat_usleep_range_idle(1000, 2000);
	}

	return 0;
}

static void smc_proxy_devm_stop(void *data)
{
	smc_proxy_close((struct smc_proxy_instance *)data);
}

struct smc_proxy_instance *smc_proxy_init(struct device *dev,
					  struct smi_transport *tp,
					  FW_IF_CFG *fw_if_handle,
					  uint32_t tx_capacity)
{
	const char *ap_thread_name = "smc proxy";
	struct smc_proxy_instance *inst = NULL;
	uint32_t fal;
	int ret;

	if (!dev || !tp || !fw_if_handle || !tx_capacity)
		return ERR_PTR(-EINVAL);

	fal = fw_if_handle->open(fw_if_handle);
	if (fal != FW_IF_ERRORS_NONE) {
		ret = fw_if_err_to_errno(fal);
		if (ret != -ECANCELED)
			PR_ERR("FW_IF open request failed (FAL 0x%x)", fal);
		return ERR_PTR(ret);
	}

	inst = devm_kzalloc(dev, sizeof(*inst), GFP_KERNEL);
	if (!inst) {
		fw_if_handle->close(fw_if_handle);
		return ERR_PTR(-ENOMEM);
	}

	inst->fw_if_handle = fw_if_handle;
	inst->tp = tp;
	inst->tx_cap = tx_capacity;
	inst->proxy_id = (uint8_t)(atomic_inc_return(&smc_proxy_next_id) - 1);
	mutex_init(&inst->lifecycle_lock);
	mutex_init(&inst->lock);

	inst->response_thread =
		kthread_create(complete_response_thread, inst, ap_thread_name);
	if (IS_ERR(inst->response_thread)) {
		ret = PTR_ERR(inst->response_thread);
		PR_ERR("Unable to create the %s thread: %d", ap_thread_name,
		       ret);
		inst->response_thread = NULL;
		fw_if_handle->close(fw_if_handle);
		return ERR_PTR(ret);
	}

	smc_proxy_drain_inherited(inst);

	wake_up_process(inst->response_thread);
	inst->initialised = true;

	ret = devm_add_action_or_reset(dev, smc_proxy_devm_stop, inst);
	if (ret) {
		PR_ERR("Unable to register proxy cleanup action");
		return ERR_PTR(ret);
	}

	PR_DBG("Successfully created %s kernel thread", ap_thread_name);
	return inst;
}

int smc_proxy_bind_callback(struct smc_proxy_instance *inst,
			    smc_proxy_event_callback *event_cb)
{
	if (!inst || !event_cb)
		return -EINVAL;

	mutex_lock(&inst->lifecycle_lock);
	if (!inst->initialised) {
		mutex_unlock(&inst->lifecycle_lock);
		return -EPERM;
	}

	inst->event_cb = event_cb;
	mutex_unlock(&inst->lifecycle_lock);
	return 0;
}

void smc_proxy_set_session(struct smc_proxy_instance *inst, u32 session,
			   bool (*ours)(const uint8_t *entry, u32 session))
{
	mutex_lock(&inst->lock);
	WRITE_ONCE(inst->session, session);
	inst->ours = ours;
	mutex_unlock(&inst->lock);
}

u32 smc_proxy_session(const struct smc_proxy_instance *inst)
{
	return inst ? READ_ONCE(inst->session) : 0;
}

int smc_proxy_close(struct smc_proxy_instance *inst)
{
	int ret = 0;

	if (!inst)
		return -EPERM;

	mutex_lock(&inst->lifecycle_lock);
	if (!inst->initialised) {
		mutex_unlock(&inst->lifecycle_lock);
		return -EPERM;
	}

	inst->initialised = false;

	smc_proxy_pending_drain(inst);

	if (inst->response_thread) {
		kthread_stop(inst->response_thread);
		inst->response_thread = NULL;
	}

	if (inst->fw_if_handle->close(inst->fw_if_handle)) {
		PR_ERR("FW_IF close request failed");
		ret = -EIO;
	}

	mutex_unlock(&inst->lifecycle_lock);

	return ret;
}

bool smc_proxy_orphan(struct smi_pending *cmd)
{
	struct smc_proxy_instance *inst = cmd ? cmd->inst : NULL;
	bool orphaned = false;

	if (!inst || cmd->cmd_cid >= SMC_PROXY_MAX_CIDS)
		return false;

	mutex_lock(&(inst->lock));
	if (cmd->state == SMC_CMD_LIVE) {
		cmd->orphaned = true;
		orphaned = true;
	}
	mutex_unlock(&(inst->lock));

	return orphaned;
}

int smc_proxy_request_abort(struct smi_pending *cmd)
{
	if (!cmd)
		return -EINVAL;

	if (cmd->inst)
		smc_proxy_pending_remove(cmd->inst, cmd);

	return 0;
}

int smc_proxy_drain_all(struct smc_proxy_instance *inst)
{
	if (!inst)
		return -EINVAL;

	mutex_lock(&inst->lifecycle_lock);
	if (!inst->initialised) {
		mutex_unlock(&inst->lifecycle_lock);
		return -ENODEV;
	}

	smc_proxy_pending_drain(inst);
	mutex_unlock(&inst->lifecycle_lock);
	return 0;
}

struct smi_pending *smc_proxy_cid_try(struct smc_proxy_instance *inst,
				      uint16_t body, bool has_body)
{
	struct smi_pending *cmd = NULL;
	unsigned long cid = SMC_PROXY_MAX_CIDS;

	if (!inst)
		return NULL;

	mutex_lock(&inst->lifecycle_lock);
	if (!inst->initialised) {
		mutex_unlock(&inst->lifecycle_lock);
		return NULL;
	}

	mutex_lock(&(inst->lock));

	if (!has_body)
		cid = find_next_zero_bit(inst->tags, SMC_PROXY_MAX_CIDS, body);
	if (cid >= SMC_PROXY_MAX_CIDS) {
		cid = find_next_zero_bit(inst->tags, body, inst->next_cid);
		if (cid >= body)
			cid = find_first_zero_bit(inst->tags, body);
		if (cid >= body)
			goto out;
		inst->next_cid = (cid + 1) % SMC_PROXY_MAX_CIDS;
	}

	set_bit(cid, inst->tags);
	cmd = &inst->cmds[cid];
	*cmd = (struct smi_pending){ 0 };
	init_completion(&cmd->cmd_complete);
	cmd->cmd_cid = cid;
	cmd->inst = inst;
	cmd->state = SMC_CMD_RESERVED;
out:
	mutex_unlock(&(inst->lock));
	mutex_unlock(&inst->lifecycle_lock);
	return cmd;
}

void smc_proxy_tag_release(struct smi_pending *cmd)
{
	struct smc_proxy_instance *inst;

	if (!cmd || !cmd->inst)
		return;
	inst = cmd->inst;

	if (cmd->cmd_cid >= SMC_PROXY_MAX_CIDS)
		return;

	mutex_lock(&(inst->lock));
	cmd->state = SMC_CMD_FREE;
	clear_bit(cmd->cmd_cid, inst->tags);
	mutex_unlock(&(inst->lock));
}

int smc_proxy_submit(struct smi_pending *cmd, const void *frame, uint16_t len)
{
	struct smc_proxy_instance *inst = NULL;
	bool answered;
	int ret;

	if (!cmd || !frame || len == 0)
		return -EINVAL;

	inst = cmd->inst;
	if (!inst)
		return -EPERM;

	if (len > inst->tx_cap) {
		cmd->fail_detail = len;
		return -EINVAL;
	}

	mutex_lock(&inst->lifecycle_lock);
	if (!inst->initialised) {
		mutex_unlock(&inst->lifecycle_lock);
		return -EPERM;
	}

	while (1) {
		mutex_lock(&inst->lock);
		cmd->state = SMC_CMD_SUBMITTING;
		mutex_unlock(&inst->lock);

		ret = inst->fw_if_handle->write(inst->fw_if_handle, 0,
						(uint8_t *)frame, len, 0);

		mutex_lock(&inst->lock);
		answered = cmd->state != SMC_CMD_SUBMITTING;
		if (!answered)
			cmd->state = (ret == FW_IF_ERRORS_NONE)
					     ? SMC_CMD_LIVE
					     : SMC_CMD_RESERVED;
		mutex_unlock(&inst->lock);
		if (ret == FW_IF_ERRORS_NONE)
			break;

		if (answered) {
			mutex_unlock(&inst->lifecycle_lock);
			return -EPROTO;
		}

		if (ret != FW_IF_ERRORS_NO_ROOM ||
		    !time_before(jiffies, (unsigned long)cmd->cmd_deadline)) {
			cmd->fail_detail = ret;
			mutex_unlock(&inst->lifecycle_lock);
			return (ret == FW_IF_ERRORS_NO_ROOM) ? -EBUSY : -EIO;
		}
		if (smi_transport_ending(inst->tp)) {
			mutex_unlock(&inst->lifecycle_lock);
			return -ECANCELED;
		}

		mutex_unlock(&inst->lifecycle_lock);
		usleep_range(SMC_PROXY_RING_FULL_US,
			     2 * SMC_PROXY_RING_FULL_US);
		mutex_lock(&inst->lifecycle_lock);

		if (!inst->initialised) {
			mutex_unlock(&inst->lifecycle_lock);
			return -EPERM;
		}
	}

	mutex_unlock(&inst->lifecycle_lock);
	return 0;
}
