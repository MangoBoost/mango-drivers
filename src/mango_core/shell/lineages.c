// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include "shell/profile.h"
#include "dma/qdma.h"

#define SHELL_BW_PER_WAY_FIELD GENMASK(15, 13)

static const u32 bw_per_way_mbps[] = { 100000, 200000 };
static const struct shell_platform_decode platform_v2 = {
	.speed_mask = SHELL_BW_PER_WAY_FIELD,
	.speeds_mbps = bw_per_way_mbps,
	.n_speeds = ARRAY_SIZE(bw_per_way_mbps),
};

#define SHELL_WIN(_off, _size)                                                 \
	{                                                                      \
		.bar = { .idx = MANGO_PCIE_BAR2,                               \
			 .off = (_off),                                        \
			 .size = (_size) },                                    \
	}
static const struct mango_shell_window win_bnic =
	SHELL_WIN(0x04000000ULL, 0x02000000ULL);

#define SHELL_USER_CLOCK_HZ 250000000U

#define SHELL_QCH_NIBBLE_IPTOPW GENMASK(3, 0)
#define SHELL_QCH_NIBBLE_BNICW GENMASK(7, 4)
#define SHELL_RST_BIT_IPTOPW_HCPU BIT(0)
#define SHELL_RST_BIT_BNICW BIT(3)
#define SHELL_QCH_RUN_TIMEOUT_MS 100

static const struct mango_shell_slot_reset reset_v2_bnicw = {
	.n = 5,
	.owner = MANGO_SHELL_RESET_OWNER_FIRST_PF,
	.reset_at_probe = true,
	.step = {
		{ .action = MANGO_SHELL_RESET_IP_IDLE,
		  .note = "stop dispatching, report idle" },
		{ .action = MANGO_SHELL_RESET_QCH_QUIESCE,
		  .reg = SHELL_REG_QCH_REQ_HCPU,
		  .field = SHELL_QCH_NIBBLE_BNICW,
		  .note = "QREQ_HCPU BNICW := quiesce, pending" },
		{ .action = MANGO_SHELL_RESET_PULSE,
		  .reg = SHELL_REG_DED_SHELL_RST,
		  .val = SHELL_RST_BIT_BNICW,
		  .pulses = 1,
		  .delay_ms = 10,
		  .note = "SHELL_RST (dedicated) BNICW: domain reset, clamp held by HW" },
		{ .action = MANGO_SHELL_RESET_QCH_RUN,
		  .reg = SHELL_REG_QCH_REQ_HCPU,
		  .field = SHELL_QCH_NIBBLE_BNICW,
		  .poll_reg = SHELL_REG_QCH_STATUS_HCPU,
		  .poll_timeout_ms = SHELL_QCH_RUN_TIMEOUT_MS,
		  .note = "QREQ_HCPU BNICW := timeout-ack, run; wait RUN" },
		{ .action = MANGO_SHELL_RESET_IP_REINIT,
		  .note = "the IP re-programs itself" },
	},
};

static const struct shell_lineage_defaults shell_v2_defaults = {
	.source = "the shell's SysMan dedicated register map and prefetch-tag "
		  "table",
	.win = { [MANGO_AUX_NET] = &win_bnic },
	.plan = { [MANGO_AUX_NET] = &mango_core_qdma_plan_bnic.plan },
	.pfetch_pub = MANGO_SHELL_PFETCH_PUB_SHELL_TABLE,
	.clock_hz = SHELL_USER_CLOCK_HZ,
	.mac_port_stride = 1,
	.reset = {
		[MANGO_AUX_NET] = &reset_v2_bnicw,
	},
};

const struct shell_lineage shell_v2 = {
	.name = "2.x",
	.major = 2,
	.layout = &shell_v2_layout,
	.platform = &platform_v2,
	.defaults = &shell_v2_defaults,
};

static bool shell_slot_owns_reset(const struct mango_shell_slot_reset *rst,
				  const struct shell_lineage_ctx *ctx)
{
	if (!rst || !rst->n)
		return false;
	if (rst->owner == MANGO_SHELL_RESET_OWNER_FIRST_PF)
		return ctx->func_id == 0;
	return true;
}

void shell_lineage_apply_defaults(const struct shell_lineage *lin,
				  const struct shell_lineage_ctx *ctx,
				  struct mango_shell_profile *prof)
{
	const struct shell_lineage_defaults *d = lin->defaults;
	int i;

	if (!d)
		return;
	prof->lineage_source = d->source ? d->source : "none";
	prof->mac_port_stride = d->mac_port_stride;
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		struct mango_shell_slot *s = &prof->slot[i];

		if (d->win[i])
			s->win = *d->win[i];
		else
			s->win.bar.unused = true;
		if (d->plan[i])
			s->dma.plan = d->plan[i];
		s->dma.pfetch_pub = d->pfetch_pub;
		s->clock_hz = d->clock_hz;
		s->route.func_id = ctx->func_id;
		if (d->reset[i])
			prof->reset[i] = d->reset[i];
		s->owns_reset = shell_slot_owns_reset(d->reset[i], ctx);
	}
}
