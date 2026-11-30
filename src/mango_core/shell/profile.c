// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include "dev.h"
#include "shell/profile.h"

void mango_shell_profile_resolve(struct mango_core_dev *core,
				 struct shell_regmap *regmap,
				 struct mango_shell_profile *prof)
{
	char lineage_name[SHELL_REGMAP_NAME_LEN];
	int i;

	memset(prof, 0, sizeof(*prof));
	strscpy(prof->build, "none", sizeof(prof->build));
	prof->lineage_source = "none";
	prof->build_source = "none";
	prof->product = MANGO_DEVICE_UNKNOWN;
	for (i = 0; i < MANGO_AUX_MAX; i++)
		prof->slot[i].link_speed_mbps = regmap->link_speed_mbps;

	if (shell_recognized(regmap) && regmap->lineage) {
		const struct shell_lineage_ctx ctx = {
			.hw_port = mango_core_get_hw_port(core),
			.func_id = mango_core_get_func_id(core),
		};

		shell_lineage_apply_defaults(regmap->lineage, &ctx, prof);
	} else {
		for (i = 0; i < MANGO_AUX_MAX; i++) {
			prof->slot[i].win.bar.unused = true;
		}
	}

	core->transport->instantiate_params(core, prof);

	shell_regmap_format_name(regmap, lineage_name, sizeof(lineage_name));
	dev_info(core->dev,
		 "shell profile: lineage=%s build=%s product=%d speed=%u",
		 lineage_name, prof->build, prof->product,
		 regmap->link_speed_mbps);
	dev_info(core->dev, "  lineage source: %s", prof->lineage_source);
	dev_info(core->dev, "  build source: %s", prof->build_source);

	if (core->verbose) {
		char line[192];
		int i;

		for (i = 0; i < MANGO_AUX_MAX; i++) {
			const struct mango_shell_slot_reset *r = prof->reset[i];
			int k;

			if (!mango_shell_slot_format(core, prof, i, line,
						     sizeof(line)))
				continue;
			dev_info(core->dev, "  %s", line);
			for (k = 0; r && k < r->n; k++)
				dev_info(core->dev, "    reset step %d: %s", k,
					 r->step[k].note ? r->step[k].note
							 : "-");
		}
	}
}

int mango_shell_slot_format(struct mango_core_dev *core,
			    const struct mango_shell_profile *prof,
			    enum mango_aux_type type, char *buf, size_t len)
{
	const struct mango_shell_slot *s = &prof->slot[type];
	const u8 reset_steps = prof->reset[type] ? prof->reset[type]->n : 0;
	u16 start = 0, num = 0;
	bool irq;

	if (!s->present && !s->irq.valid && !reset_steps)
		return 0;
	irq = mango_shell_irq_range_resolve(&s->irq, core->num_irq, &start,
					    &num);
	return scnprintf(
		buf, len,
		"slot %-4s present=%d win=bar%u+0x%llx/0x%llx irq=%s%u+%u dma=%d/%d/%d plan=%s func=%u clk=%u reset_steps=%u",
		mango_shell_aux_name(type), s->present, s->win.bar.idx,
		s->win.bar.off, s->win.bar.size, irq ? "" : "none ", start, num,
		s->dma.kind, s->dma.pfetch_src, s->dma.pfetch_pub,
		s->dma.plan ? s->dma.plan->name : "none", s->route.func_id,
		s->clock_hz, reset_steps);
}

void mango_shell_profile_set_dma(const struct mango_core_dma *dma,
				 struct mango_shell_profile *prof)
{
	const struct mango_core_dma_ops *ops = dma->ops;
	int i;

	prof->pfetch_csr = ops->pfetch_csr;
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		struct mango_shell_slot_dma *d = &prof->slot[i].dma;

		d->kind = ops->kind;
		d->pfetch_src = ops->pfetch_src;
		d->tag_bits = ops->pfetch_csr ? ops->pfetch_csr->tag_bits : 0;
	}
}

bool mango_core_port_mac_addr(struct mango_core_dev *core, u8 mac[6])
{
	const struct mango_shell_profile *prof;
	const u8 *card;

	if (!core || !mac || !mango_core_get_mac_addr(core, &card))
		return false;
	prof = mango_core_shell_profile(core);
	memcpy(mac, card, 6);
	mac[5] += mango_core_get_hw_port(core) * prof->mac_port_stride;
	return true;
}
EXPORT_SYMBOL(mango_core_port_mac_addr);

const struct mango_shell_slot *mango_core_slot(struct mango_core_dev *core,
					       enum mango_aux_type type)
{
	const struct mango_shell_profile *prof;

	if (!core || type < 0 || type >= MANGO_AUX_MAX)
		return NULL;
	prof = mango_core_shell_profile(core);
	return prof->slot[type].present ? &prof->slot[type] : NULL;
}
EXPORT_SYMBOL(mango_core_slot);

bool mango_core_slot_irq_range(struct mango_core_dev *core,
			       enum mango_aux_type type, u16 *start, u16 *num)
{
	const struct mango_shell_slot *s = mango_core_slot(core, type);

	return s && mango_shell_irq_range_resolve(&s->irq, core->num_irq, start,
						  num);
}
EXPORT_SYMBOL(mango_core_slot_irq_range);

u32 mango_shell_profile_qid_top(const struct mango_shell_profile *prof,
				u16 func_id)
{
	u32 top = 0;
	int i;

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		const struct mango_core_dma_plan *p = prof->slot[i].dma.plan;

		if (prof->slot[i].present && p)
			top = max(top, p->ops->plan_qid_top(p, func_id));
	}
	return top;
}

u32 mango_core_slot_dma_entries(struct mango_core_dev *core,
				enum mango_aux_type type)
{
	const struct mango_shell_slot *s = mango_core_slot(core, type);

	return s && s->dma.plan ? s->dma.plan->ops->plan_entries(s->dma.plan)
				: 0;
}
EXPORT_SYMBOL(mango_core_slot_dma_entries);

int mango_core_slot_qid(struct mango_core_dev *core, enum mango_aux_type type,
			enum dma_data_direction dir, u32 idx)
{
	const struct mango_shell_slot *s = mango_core_slot(core, type);

	if (!s || !s->dma.plan)
		return -EINVAL;
	return s->dma.plan->ops->plan_qid(s->dma.plan, s->route.func_id,
					  mango_core_get_hw_port(core), dir,
					  idx);
}
EXPORT_SYMBOL(mango_core_slot_qid);

int mango_core_slot_pfetch_tag(struct mango_core_dev *core,
			       enum mango_aux_type type, u32 qid, u32 *tag)
{
	const struct mango_shell_slot *s = mango_core_slot(core, type);
	u32 raw;

	const int no_source =
		s && s->dma.pfetch_pub == MANGO_SHELL_PFETCH_PUB_NONE
			? -ENODEV
			: -EOPNOTSUPP;

	if (!s || !tag)
		return -EINVAL;

	switch (s->dma.pfetch_src) {
	case MANGO_SHELL_PFETCH_SRC_QDMA_BAR0: {
		const struct mango_core_pfetch_csr *c =
			mango_core_shell_profile(core)->pfetch_csr;

		if (!mango_core_use_pcie(core))
			return no_source;
		if (!c || !c->tag_bits)
			return no_source;
		mango_core_bar_write32(core, c->bar, c->set_off, qid);
		raw = mango_core_bar_read32(core, c->bar, c->get_off);
		*tag = raw;
		break;
	}
	default:
		return no_source;
	}

	switch (s->dma.pfetch_pub) {
	case MANGO_SHELL_PFETCH_PUB_NONE:
		return 0;
	case MANGO_SHELL_PFETCH_PUB_SHELL_TABLE:
		return mango_shell_publish_tag(
			core, qid,
			mango_shell_tag_field(*tag, s->dma.tag_bits));
	default:
		return -EOPNOTSUPP;
	}
}

void mango_shell_rebase_groups(struct mango_regcfg_group *groups, u32 n,
			       const struct mango_shell_window *win)
{
	u32 i;

	for (i = 0; i < n; i++) {
		struct mango_regcfg_group *g = &groups[i];

		if (!g->slot_relative)
			continue;
		if (!g->bar.unused) {
			if (win->bar.unused) {
				g->bar.unused = true;
			} else {
				g->bar.idx = win->bar.idx;
				g->bar.off += win->bar.off;
			}
		}
		g->slot_relative = false;
	}
}
EXPORT_SYMBOL(mango_shell_rebase_groups);

const char *mango_shell_aux_name(enum mango_aux_type t)
{
	switch (t) {
	case MANGO_AUX_NET:
		return "net";
	case MANGO_AUX_MAX:
		break;
	}
	return "?";
}
