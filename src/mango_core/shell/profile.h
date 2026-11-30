// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_SHELL_PROFILE_H_
#define _MANGO_CORE_SHELL_PROFILE_H_

#include "transport.h"
#include "dma.h"
#include "regmap/common.h"
#include "mango_shell.h"

static inline bool
mango_shell_irq_range_resolve(const struct mango_shell_irq_range *r,
			      int num_irq, u16 *start, u16 *num)
{
	if (!r->valid)
		return false;
	*start = r->start;
	*num = r->num;
	if (r->clamp_to_num_irq)
		*num = min_t(u16, *num, num_irq);
	return true;
}

#define MANGO_SHELL_IRQ(s, n)                                                  \
	{                                                                      \
		.valid = true, .start = (s), .num = (n)                        \
	}
#define MANGO_SHELL_IRQ_CLAMPED(s, n)                                          \
	{                                                                      \
		.valid = true, .start = (s), .num = (n),                       \
		.clamp_to_num_irq = true                                       \
	}

#define MANGO_SHELL_BUILD_NAME_LEN 64

enum mango_shell_reset_action {
	MANGO_SHELL_RESET_PULSE = 0,
	MANGO_SHELL_RESET_IP_IDLE,
	MANGO_SHELL_RESET_QCH_QUIESCE,
	MANGO_SHELL_RESET_QCH_RUN,
	MANGO_SHELL_RESET_IP_REINIT,
};

#define SHELL_QCH_CMD_QUIESCE 0
#define SHELL_QCH_CMD_RUN 1
#define SHELL_QCH_CMD_TIMEOUT_ACK 2
#define SHELL_QCH_STATUS_STOPPED 0
#define SHELL_QCH_STATUS_EXIT 1
#define SHELL_QCH_STATUS_RUN 2
#define SHELL_QCH_STATUS_REQUEST 3

struct mango_shell_reset_step {
	enum mango_shell_reset_action action;
	enum shell_reg reg;
	u32 val;
	u8 pulses;
	u16 delay_ms;
	enum shell_reg poll_reg;
	u16 poll_timeout_ms;
	u32 field;
	const char *note;
};

#define MANGO_SHELL_RESET_MAX_STEPS 6

#define MANGO_SHELL_QID_MAX 128

enum mango_shell_reset_owner {
	MANGO_SHELL_RESET_OWNER_ANY = 0,
	MANGO_SHELL_RESET_OWNER_FIRST_PF,
};

struct mango_shell_slot_reset {
	u8 n;
	enum mango_shell_reset_owner owner;
	bool reset_at_probe;
	struct mango_shell_reset_step step[MANGO_SHELL_RESET_MAX_STEPS];
};

struct mango_shell_profile {
	char build[MANGO_SHELL_BUILD_NAME_LEN];
	const char *lineage_source;
	const char *build_source;
	enum mango_device_type product;
	const struct mango_core_dma_conf *dma_conf;
	u8 mac_port_stride;
	struct mango_shell_slot slot[MANGO_AUX_MAX];
	const struct mango_shell_slot_reset *reset[MANGO_AUX_MAX];
	const struct mango_core_pfetch_csr *pfetch_csr;
};

struct shell_lineage_defaults {
	const char *source;
	const struct mango_shell_window *win[MANGO_AUX_MAX];
	const struct mango_core_dma_plan *plan[MANGO_AUX_MAX];
	enum mango_shell_pfetch_publish pfetch_pub;
	u32 clock_hz;
	u8 mac_port_stride;
	const struct mango_shell_slot_reset *reset[MANGO_AUX_MAX];
};

struct shell_lineage_ctx {
	u32 hw_port;
	u16 func_id;
};

void shell_lineage_apply_defaults(const struct shell_lineage *lin,
				  const struct shell_lineage_ctx *ctx,
				  struct mango_shell_profile *prof);

void mango_shell_profile_resolve(struct mango_core_dev *core,
				 struct shell_regmap *regmap,
				 struct mango_shell_profile *prof);

int mango_core_slot_pfetch_tag(struct mango_core_dev *core,
			       enum mango_aux_type type, u32 qid, u32 *tag);

const struct mango_shell_profile *
mango_core_shell_profile(struct mango_core_dev *core);

u32 mango_shell_profile_qid_top(const struct mango_shell_profile *prof,
				u16 func_id);

int mango_shell_publish_tag(struct mango_core_dev *core, u32 qid, u32 tag);

int mango_shell_slot_dma_republish(struct mango_core_dev *core,
				   enum mango_aux_type type);
void mango_shell_slot_dma_detach_all(struct mango_core_dev *core,
				     enum mango_aux_type type);

int mango_shell_slot_format(struct mango_core_dev *core,
			    const struct mango_shell_profile *prof,
			    enum mango_aux_type type, char *buf, size_t len);
void mango_shell_profile_set_dma(const struct mango_core_dma *dma,
				 struct mango_shell_profile *prof);

const char *mango_shell_aux_name(enum mango_aux_type t);

#endif
