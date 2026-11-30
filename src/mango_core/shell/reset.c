// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/bitmap.h>

#include "dev_priv.h"
#include "dma.h"

static int mango_core_reset_pulse(struct shell_regmap *regmap,
				  enum shell_reg reg, u32 val, int count,
				  int delay_ms)
{
	int i, err;

	for (i = 0; i < count; i++) {
		err = shell_regmap_write_reset(regmap, reg, val);
		if (err)
			return err;
		mdelay(delay_ms);
	}
	return 0;
}

static int mango_core_shell_wait(struct mango_core_dev *core,
				 struct shell_regmap *regmap,
				 enum shell_reg reg,
				 bool (*done)(u32 val, u32 mask, u32 want),
				 u32 mask, u32 want, u16 timeout_ms, u32 *last)
{
	const ktime_t deadline = ktime_add_ms(ktime_get(), timeout_ms);
	u32 val;
	int err;

	for (;;) {
		if (mango_core_failed(core))
			return -ENODEV;
		err = shell_regmap_read_status(regmap, reg, &val);
		if (mango_core_failed(core))
			return -ENODEV;
		if (err) {
			dev_err(core->dev,
				"shell register %d could not be read (%d): the function lending it is not serving it\n",
				reg, err);
			return err;
		}
		if (val == VALUE_UNDEFINED &&
		    shell_regmap_read(regmap, SHELL_REG_INFO_VERSION) ==
			    VALUE_UNDEFINED) {
			dev_err(core->dev,
				"shell register %d and VERSION read all-ones: the function is dark\n",
				reg);
			return -ENODEV;
		}
		*last = val;
		if (done(val, mask, want))
			return 0;
		if (ktime_after(ktime_get(), deadline))
			return -ETIMEDOUT;
		msleep(1);
	}
}

static bool shell_field_is(u32 val, u32 mask, u32 want)
{
	return ((val & mask) >> (ffs(mask) - 1)) == want;
}

static int mango_core_qch_set(struct shell_regmap *regmap, enum shell_reg reg,
			      u32 mask, u32 cmd)
{
	u32 v;
	int err = shell_regmap_read_status(regmap, reg, &v);

	if (err)
		return err;
	if (v == VALUE_UNDEFINED)
		return -EIO;
	v = (v & ~mask) | ((cmd << (ffs(mask) - 1)) & mask);
	return shell_regmap_write(regmap, reg, v);
}

static int mango_core_qch_wait(struct mango_core_dev *core,
			       struct shell_regmap *regmap,
			       enum shell_reg status, u32 mask, u32 want,
			       u16 timeout_ms, enum mango_aux_type type)
{
	u32 v = 0;
	int err = mango_core_shell_wait(core, regmap, status, shell_field_is,
					mask, want, timeout_ms, &v);

	if (err == -ETIMEDOUT)
		dev_err(core->dev,
			"shell reset for aux type %d: Q-Channel domain did not reach state %u (status 0x%08x, mask 0x%x)",
			type, want, v, mask);
	return err;
}

static int mango_core_reset_step(struct mango_core_dev *core,
				 struct shell_regmap *regmap,
				 enum mango_aux_type type,
				 const struct mango_shell_reset_step *st,
				 const struct mango_shell_reset_hooks *hooks)
{
	switch (st->action) {
	case MANGO_SHELL_RESET_PULSE:
		return mango_core_reset_pulse(regmap, st->reg, st->val,
					      st->pulses, st->delay_ms);
	case MANGO_SHELL_RESET_IP_IDLE:
		return hooks && hooks->idle ? hooks->idle(hooks->data) : 0;
	case MANGO_SHELL_RESET_IP_REINIT: {
		int err = mango_shell_slot_dma_republish(core, type);

		if (err)
			return err;
		return hooks && hooks->reinit ? hooks->reinit(hooks->data) : 0;
	}
	case MANGO_SHELL_RESET_QCH_QUIESCE:
		return mango_core_qch_set(regmap, st->reg, st->field,
					  SHELL_QCH_CMD_QUIESCE);
	case MANGO_SHELL_RESET_QCH_RUN: {
		int err = mango_core_qch_set(regmap, st->reg, st->field,
					     SHELL_QCH_CMD_TIMEOUT_ACK);

		if (!err)
			err = mango_core_qch_set(regmap, st->reg, st->field,
						 SHELL_QCH_CMD_RUN);
		if (err)
			return err;
		return mango_core_qch_wait(core, regmap, st->poll_reg,
					   st->field, SHELL_QCH_STATUS_RUN,
					   st->poll_timeout_ms, type);
	}
	default:
		return -EINVAL;
	}
}

static int mango_core_reset_recipe(struct mango_core_dev *core,
				   enum mango_aux_type type,
				   const struct mango_shell_reset_hooks *hooks,
				   bool own_reset)
{
	const struct mango_shell_slot_reset *rst;
	struct mango_core_priv *priv;
	struct shell_regmap *regmap;
	int i;

	if (!core)
		return -EINVAL;

	priv = TO_CORE_PRIV(core);
	if (!priv)
		return -EINVAL;

	if (mango_core_failed(core)) {
		dev_warn_ratelimited(
			core->dev,
			"reset_hw declined for aux type %d: device fatal-latched; recovery owned by the devlink fatal reporter (re-enumeration)\n",
			type);
		return -EBUSY;
	}

	if (!own_reset && READ_ONCE(priv->resetting) &&
	    mango_core_dev_shell_needs_mgmt(core)) {
		dev_dbg(core->dev,
			"shell reset for aux type %d left to the function reset in flight\n",
			type);
		return 0;
	}

	if (type < 0 || type >= MANGO_AUX_MAX)
		return -EINVAL;
	regmap = &priv->shell_regmap;
	if (shell_unrecognized(regmap))
		return -EOPNOTSUPP;
	if (!mango_core_slot(core, type))
		return -ENODEV;
	rst = priv->shell.reset[type];
	if (!rst || !rst->n) {
		dev_dbg(core->dev,
			"shell reset for aux type %d: nothing to issue (no recipe on this lineage)\n",
			type);
		return 0;
	}
	if (!priv->shell.slot[type].owns_reset) {
		dev_dbg(core->dev,
			"shell reset for aux type %d left to the first PF\n",
			type);
		return 0;
	}
	mutex_lock(&priv->shell_reset_lock);
	for (i = 0; i < rst->n; i++) {
		int err = mango_core_reset_step(core, regmap, type,
						&rst->step[i], hooks);

		if (err) {
			mutex_unlock(&priv->shell_reset_lock);
			return err;
		}
	}
	mutex_unlock(&priv->shell_reset_lock);

	return 0;
}

int mango_core_reset_hw(struct mango_core_dev *core, enum mango_aux_type type)
{
	return mango_core_reset_recipe(core, type, NULL, false);
}
EXPORT_SYMBOL(mango_core_reset_hw);

int mango_core_slot_reset(struct mango_core_dev *core, enum mango_aux_type type)
{
	return mango_core_reset_recipe(core, type, NULL, false);
}
EXPORT_SYMBOL(mango_core_slot_reset);

int mango_core_slot_reset_with(struct mango_core_dev *core,
			       enum mango_aux_type type,
			       const struct mango_shell_reset_hooks *hooks)
{
	return mango_core_reset_recipe(core, type, hooks, false);
}
EXPORT_SYMBOL(mango_core_slot_reset_with);

int mango_core_slot_reset_own(struct mango_core_dev *core,
			      enum mango_aux_type type)
{
	return mango_core_reset_recipe(core, type, NULL, true);
}
