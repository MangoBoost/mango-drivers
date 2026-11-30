// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/eventfd.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#include <mango_compat/eventfd.h>

#include "contract/smi/smi_abi_v2_kernel.h"
#include "smi_cmd_abort.h"
#include "smi_flash.h"
#include "smi_card_wire.h"
#include "smi_gate.h"
#include "smi_log.h"
#include "smi_rpc.h"
#include "smi_top.h"
#include "smi_verb.h"

#define INVALID_BOOT_TAG (0xFFFFFFFF)

#define COPY_NO_PROGRESS_MS (120000)
#define COPY_POLL_MS (500)

static const struct {
	const char *name;
	const char *left;
} smi_flash_kinds[] = {
	[SMI_FLASH_IMAGE] = { "PDI download",
			      "partition contents may be incomplete" },
	[SMI_FLASH_FPT] = { "FPT update",
			    "the partition tables may be incomplete" },
	[SMI_FLASH_COPY] = { "Partition copy",
			     "destination contents are undefined" },
	[SMI_FLASH_BOOT] = { "Boot partition select",
			     "selection may not have taken effect" },
};

const struct smi_card_wire *smi_card_wire(struct pf_dev_struct *pf_dev)
{
	return &smi_card_wire_v2;
}

static int smi_flash_check(struct pf_dev_struct *pf_dev,
			   const struct smi_flash_op *op)
{
	const struct smi_card_wire *p = smi_card_wire(pf_dev);

	switch (op->kind) {
	case SMI_FLASH_IMAGE:
	case SMI_FLASH_FPT:
		if ((op->device >= SMI_SMC_BOOT_DEVICE_MAX) ||
		    ((op->kind == SMI_FLASH_IMAGE) &&
		     (op->partition > p->part_max)))
			return -EINVAL;
		if (!op->len || (op->len > SMI_FLASH_MAX_LEN) || !op->image ||
		    !pf_dev->smc_ctx)
			return -EINVAL;
		return p->chunk_bytes(pf_dev) ? 0 : -EOPNOTSUPP;
	case SMI_FLASH_COPY:
		if ((op->device >= SMI_SMC_BOOT_DEVICE_MAX) ||
		    (op->dst_device >= SMI_SMC_BOOT_DEVICE_MAX) ||
		    (op->partition > p->part_max) ||
		    (op->dst_partition > p->part_max))
			return -EINVAL;
		return 0;
	case SMI_FLASH_BOOT:
		return (op->partition > p->part_max) ? -EINVAL : 0;
	}

	return -EINVAL;
}

static int smi_flash_image(struct pf_dev_struct *pf_dev,
			   const struct smi_flash_op *op, uint32_t *written)
{
	const struct smi_card_wire *p = smi_card_wire(pf_dev);
	const uint32_t chunk = p->chunk_bytes(pf_dev);
	const uint32_t size = op->len;
	struct smi_chunk_arg arg = { .boot = (uint8_t)op->device,
				     .part = (uint8_t)op->partition,
				     .fpt = (op->kind == SMI_FLASH_FPT) };
	struct eventfd_ctx *progress = NULL;
	uint32_t bytes_written = 0;
	bool rewrite_boot_tag = false;
	uint8_t *buf;
	int ret = SUCCESS;

	buf = vmalloc(size);
	if (!buf)
		return -ENOMEM;

	if (op->progress_efd >= 0) {
		progress = eventfd_ctx_fdget(op->progress_efd);
		if (IS_ERR(progress)) {
			ret = PTR_ERR(progress);
			progress = NULL;
			goto out;
		}
	}

	if (copy_from_user(buf, op->image, size)) {
		ret = -EFAULT;
		goto out;
	}

	if (arg.fpt)
		arg.part = 0;

	SMI_DEV_VDBG(
		pf_dev->dev,
		"Attempting to download PDI bitstream with image size %u to partition %u in %u-byte chunks",
		size, op->partition, chunk);

	if (signal_pending(current)) {
		ret = -EINTR;
		goto out;
	}

	while (bytes_written < size) {
		const uint32_t bytes_to_write =
			min(chunk, size - bytes_written);

		arg.off = bytes_written;
		if (arg.fpt || (size <= chunk) || bytes_written) {
			arg.last = !rewrite_boot_tag &&
				   (bytes_written + bytes_to_write >= size);
			ret = p->chunk_write(pf_dev, &arg, &buf[bytes_written],
					     bytes_to_write);
			if (ret)
				break;

			if (progress)
				mango_compat_eventfd_signal(progress);
		} else {
			uint32_t boot_tag = INVALID_BOOT_TAG;

			SMI_DEV_VDBG(pf_dev->dev,
				     "Invalidating the PDI boot tag");

			arg.last = false;
			ret = p->chunk_write(pf_dev, &arg,
					     (const uint8_t *)&boot_tag,
					     sizeof(uint32_t));

			if (ret)
				break;

			rewrite_boot_tag = true;
		}

		SMI_DEV_VDBG(pf_dev->dev, "Done with the chunk at 0x%x",
			     bytes_written);

		bytes_written += bytes_to_write;
	}

	if (!ret && rewrite_boot_tag) {
		SMI_DEV_VDBG(pf_dev->dev, "Rewriting first chunk");

		arg.off = 0;
		arg.last = true;
		ret = p->chunk_write(pf_dev, &arg, buf, chunk);

		if (!ret && progress)
			mango_compat_eventfd_signal(progress);
	}
	*written = bytes_written;

out:
	if (progress)
		eventfd_ctx_put(progress);
	vfree(buf);
	return ret;
}

static int copy_follow_published(struct pf_dev_struct *pf_dev, uint32_t job_id)
{
	unsigned int quiet_ms = 0;
	uint16_t last_percent = 0xffff;

	while (quiet_ms < COPY_NO_PROGRESS_MS) {
		struct smi_pub_card blk;
		int ret = smi_pub_card_read(pf_dev, &blk);

		if (ret)
			return ret;

		if ((blk.job.job_id != job_id) &&
		    (blk.job_prev.job_id == job_id))
			return smi_v2_status_to_errno(blk.job_prev.status);

		if (blk.job.job_id != job_id)
			return -ECANCELED;

		if (SMI_V2_STATUS_ACCEPTED != blk.job.status)
			return smi_v2_status_to_errno(blk.job.status);

		if (blk.job.percent != last_percent) {
			last_percent = blk.job.percent;
			quiet_ms = 0;
			SMI_DEV_VDBG(pf_dev->dev, "copy %u%%", blk.job.percent);
		} else {
			quiet_ms += COPY_POLL_MS;
		}

		msleep(COPY_POLL_MS);
	}

	SMI_DEV_ERR(pf_dev->dev, "partition copy stopped progressing at %u%%",
		    last_percent);
	return -ETIMEDOUT;
}

static int smi_flash_copy(struct pf_dev_struct *pf_dev,
			  const struct smi_flash_op *op)
{
	uint32_t job_id = 0;
	int ret;

	SMI_DEV_VDBG(
		pf_dev->dev,
		"Attempting to copy from device %u partition %u to device %u partition %u",
		op->device, op->partition, op->dst_device, op->dst_partition);

	ret = smi_card_wire(pf_dev)->copy_start(
		pf_dev, (uint8_t)op->device, (uint8_t)op->partition,
		(uint8_t)op->dst_device, (uint8_t)op->dst_partition, &job_id);
	if ((0 == ret) && (0 != job_id))
		ret = copy_follow_published(pf_dev, job_id);

	return ret;
}

static void smi_flash_said(struct pf_dev_struct *pf_dev,
			   const struct smi_flash_op *op, int ret,
			   uint32_t written)
{
	const char *name = smi_flash_kinds[op->kind].name;
	const char *left = smi_flash_kinds[op->kind].left;

	if (op->len && (ret == -EBADMSG))
		SMI_DEV_ERR(pf_dev->dev,
			    "FW update failed: image verify failed");
	else if (ret && op->len &&
		 (written || smi_cmd_aborted_after_submit(ret)))
		SMI_DEV_WARN(pf_dev->dev,
			     "%s stopped (%d) after %u of %u bytes; %s", name,
			     ret, written, op->len, left);
	else if (ret && smi_cmd_aborted_after_submit(ret))
		SMI_DEV_WARN(pf_dev->dev, "%s aborted (%d); %s", name, ret,
			     left);
	else if (!ret && (op->kind == SMI_FLASH_IMAGE))
		SMI_DEV_INFO(pf_dev->dev,
			     "FW update complete: %u bytes to partition %u",
			     op->len, op->partition);
}

int smi_flash_run(struct pf_dev_struct *pf_dev, const struct smi_flash_op *op)
{
	uint32_t written = 0;
	void *fence;
	int ret;

	if (!pf_dev || !op || (op->kind >= ARRAY_SIZE(smi_flash_kinds)))
		return -EINVAL;

	ret = smi_gate_lock_protected(pf_dev, &pf_dev->flash_lock);
	if (ret)
		return ret == -EINTR ? -ERESTARTSYS : ret;

	fence = smi_reset_fence(pf_dev);
	if (IS_ERR(fence)) {
		ret = PTR_ERR(fence);
		SMI_DEV_WARN(
			pf_dev->dev,
			"update refused (%d): a reset of this unit is in flight",
			ret);
		goto unlock;
	}

	ret = smi_flash_check(pf_dev, op);
	if (ret)
		goto out;

	switch (op->kind) {
	case SMI_FLASH_IMAGE:
	case SMI_FLASH_FPT:
		ret = smi_flash_image(pf_dev, op, &written);
		break;
	case SMI_FLASH_COPY:
		ret = smi_flash_copy(pf_dev, op);
		break;
	case SMI_FLASH_BOOT:
		SMI_DEV_VDBG(pf_dev->dev,
			     "Attempting to select device boot partition (%u)",
			     op->partition);
		ret = smi_card_wire(pf_dev)->boot_select(pf_dev, op->partition);
		break;
	}
	smi_flash_said(pf_dev, op, ret, written);

out:
	smi_reset_unfence(pf_dev, fence);
unlock:
	smi_gate_unlock_protected(pf_dev, &pf_dev->flash_lock);
	return ret;
}
