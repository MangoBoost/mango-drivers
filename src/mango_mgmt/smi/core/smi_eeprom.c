// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-present Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/err.h>
#include <linux/types.h>

#include "backend/smi_smc_control.h"

#include "smi_card_wire.h"
#include "smi_eeprom.h"
#include "smi_gate.h"
#include "smi_top.h"

static bool eeprom_range_ok(struct smc_control_ctx *smc_ctx, uint32_t extent,
			    uint16_t len, uint8_t offset)
{
	if ((uint32_t)offset + len <= extent)
		return true;

	SMI_VDBG(smc_ctx,
		 "EEPROM request past the part: offset:%d len:%d extent:%u",
		 offset, len, extent);
	return false;
}

static int eeprom_read(struct pf_dev_struct *pf_dev, uint32_t extent,
		       uint8_t *buf, uint16_t buf_len, uint8_t offset)
{
	struct smc_control_ctx *smc_ctx = pf_dev->smc_ctx;

	if (!smc_ctx || !buf || (buf_len == 0))
		return -EINVAL;

	if (!eeprom_range_ok(smc_ctx, extent, buf_len, offset))
		return -EINVAL;

	SMI_VDBG(smc_ctx, "Attempting to read EEPROM at offset:%d len:%d",
		 offset, buf_len);

	return smi_card_wire(pf_dev)->eeprom_read(pf_dev, offset, buf, buf_len);
}

static int eeprom_write(struct pf_dev_struct *pf_dev, uint32_t extent,
			uint8_t *buf, uint16_t buf_len, uint8_t offset)
{
	struct smc_control_ctx *smc_ctx = pf_dev->smc_ctx;
	int ret;
	void *fence;

	if (!smc_ctx || !buf || (buf_len == 0))
		return -EINVAL;

	if (!eeprom_range_ok(smc_ctx, extent, buf_len, offset))
		return -EINVAL;

	SMI_VDBG(smc_ctx, "Attempting to write EEPROM at offset:%d len:%d",
		 offset, buf_len);

	fence = smi_reset_fence(pf_dev);
	if (IS_ERR(fence)) {
		SMI_WARN(
			smc_ctx,
			"EEPROM write refused (%ld): a reset of this unit is in flight",
			PTR_ERR(fence));
		return PTR_ERR(fence);
	}
	ret = smi_card_wire(pf_dev)->eeprom_write(pf_dev, offset, buf, buf_len);
	smi_reset_unfence(pf_dev, fence);

	if (smi_cmd_aborted_after_submit(ret))
		SMI_WARN(
			smc_ctx,
			"EEPROM write aborted (%d); contents may not reflect the request",
			ret);

	return ret;
}

int smi_pf_dev_eeprom_read(struct pf_dev_struct *pf_dev, uint8_t *buf,
			   uint16_t buf_len, uint8_t offset)
{
	int ret;

	if (!pf_dev || !buf)
		return -EINVAL;
	if (!smi_pf_dev_ready(pf_dev) || !pf_dev->smc_ctx)
		return -ENODEV;

	if (mutex_lock_interruptible(&pf_dev->eeprom_lock))
		return -EINTR;
	ret = eeprom_read(pf_dev, pf_dev->facts.eeprom_bytes, buf, buf_len,
			  offset);
	mutex_unlock(&pf_dev->eeprom_lock);
	return ret;
}

int smi_pf_dev_eeprom_write(struct pf_dev_struct *pf_dev, uint8_t *buf,
			    uint16_t buf_len, uint8_t offset)
{
	int ret;

	if (!pf_dev || !buf)
		return -EINVAL;
	if (!smi_pf_dev_ready(pf_dev) || !pf_dev->smc_ctx)
		return -ENODEV;

	ret = smi_gate_lock_protected(pf_dev, &pf_dev->eeprom_lock);
	if (ret)
		return ret;
	ret = eeprom_write(pf_dev, pf_dev->facts.eeprom_bytes, buf, buf_len,
			   offset);
	smi_gate_unlock_protected(pf_dev, &pf_dev->eeprom_lock);
	return ret;
}

int smi_pf_dev_eeprom_update(struct pf_dev_struct *pf_dev, uint8_t offset,
			     uint8_t mask, uint8_t bits)
{
	const uint32_t extent = pf_dev ? pf_dev->facts.eeprom_bytes : 0;
	uint8_t val = 0;
	int ret;

	if (!pf_dev)
		return -EINVAL;
	if (!smi_pf_dev_ready(pf_dev) || !pf_dev->smc_ctx)
		return -ENODEV;

	ret = smi_gate_lock_protected(pf_dev, &pf_dev->eeprom_lock);
	if (ret)
		return ret;
	ret = eeprom_read(pf_dev, extent, &val, 1, offset);
	if (!ret && ((val & mask) != (bits & mask))) {
		val = (val & ~mask) | (bits & mask);
		ret = eeprom_write(pf_dev, extent, &val, 1, offset);
	}
	smi_gate_unlock_protected(pf_dev, &pf_dev->eeprom_lock);
	return ret;
}
