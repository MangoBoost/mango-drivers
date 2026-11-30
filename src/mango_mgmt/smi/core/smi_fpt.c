// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "backend/smi_smc_control.h"

#include "smi_fpt.h"
#include "smi_top.h"

int smi_fpt_load(struct pf_dev_struct *pf_dev, struct smi_fpt_copy *f)
{
	struct smi_repo repo = { 0 };
	int ret;

	ret = smi_smc_repo_read(pf_dev->smc_ctx, smi_repo_by_rid(SMI_REPO_FPT),
				&repo);
	if (ret)
		smi_repo_free_payload(pf_dev->dev, &repo);

	mutex_lock(&f->lock);
	if (!ret) {
		if (f->fpt)
			devm_kfree(pf_dev->dev, f->fpt);
		f->fpt = repo.block;
		f->num_records = repo.num_records;
		f->state = SMI_REPO_STATE_PRESENT;
		f->last_error = 0;
	} else if (!f->fpt) {
		f->state = (ret == -ENOMSG) ? SMI_REPO_STATE_EMPTY
					    : SMI_REPO_STATE_ABSENT;
		f->last_error = ret;
	}
	mutex_unlock(&f->lock);

	return ret;
}

void smi_fpt_drop(struct pf_dev_struct *pf_dev, struct smi_fpt_copy *f)
{
	mutex_lock(&f->lock);
	if (f->fpt)
		devm_kfree(pf_dev->dev, f->fpt);
	f->fpt = NULL;
	mutex_unlock(&f->lock);
}

void smi_fpt_summary(struct smi_fpt_copy *f, struct smi_repo_summary *row)
{
	mutex_lock(&f->lock);
	row->num_records = f->num_records;
	row->state = f->state;
	row->last_error = f->last_error;
	mutex_unlock(&f->lock);
}

int smi_fpt_header(struct smi_fpt_copy *f, uint8_t boot_device,
		   struct smi_fpt_header *hdr)
{
	int ret = 0;

	if (!f || !hdr || (boot_device >= SMI_SMC_BOOT_DEVICE_MAX))
		return -EINVAL;

	mutex_lock(&f->lock);
	if (!f->fpt)
		ret = -ENODATA;
	else
		*hdr = f->fpt->hdr[boot_device];
	mutex_unlock(&f->lock);

	return ret;
}

int smi_fpt_partition(struct smi_fpt_copy *f, uint8_t boot_device,
		      uint32_t partition_id, struct smi_partition *partition)
{
	int ret = 0;

	if (!f || !partition || (boot_device >= SMI_SMC_BOOT_DEVICE_MAX))
		return -EINVAL;

	mutex_lock(&f->lock);
	if (!f->fpt)
		ret = -ENODATA;
	else if (partition_id >= (uint32_t)f->fpt->hdr[boot_device].num_entries)
		ret = -EINVAL;
	else if (!f->fpt->part[boot_device])
		ret = -ENODATA;
	else
		*partition = f->fpt->part[boot_device][partition_id];
	mutex_unlock(&f->lock);

	return ret;
}
