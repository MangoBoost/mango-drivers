// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_BOOT_H
#define SMI_BOOT_H

#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"
#include "smi_facts.h"
#include "smi_tlv.h"

#define SMI_BOOT_SERVE_BUDGET_MS (15000)

struct smi_boot_dialect;
struct smi_transport;

struct smi_span {
	uint32_t start;
	uint32_t len;
};

struct smi_pub_region {
	uint16_t kind;
	uint16_t inst;
	struct smi_span span;
};

struct smi_pub_layout {
	uint32_t boot;
	uint8_t boot_reason;
	struct smi_pub_region *region;
	uint32_t region_cnt;
};

static inline const struct smi_span *
smi_pub_find(const struct smi_pub_layout *pub, uint16_t kind, uint16_t inst)
{
	uint32_t i;

	for (i = 0; pub && (i < pub->region_cnt); i++)
		if ((pub->region[i].kind == kind) &&
		    (pub->region[i].inst == inst))
			return &pub->region[i].span;

	return NULL;
}

struct smi_verb_entry {
	struct smi_desc_verb rec;
	const struct smi_desc_ref *ref;
};

struct smi_layout {
	struct smi_span data;
	struct smi_pub_layout pub;
	struct smi_fw_version build;
	bool build_valid;
	char build_tag[SMI_BUILD_TAG_BYTES];
	uint32_t gens;
	const struct smi_boot_dialect *dialect;
	struct smi_desc_chain desc;
	uint32_t lane_off;
	struct smi_verb_entry *verbs;
	uint32_t verb_cnt;
	struct smi_desc_limits limits;
	struct smi_desc_port *ports;
	uint32_t port_cnt;
	bool ports_whole;
};

struct gcq_partition_layout {
	uint32_t ring_off;
	uint32_t ring_len;
	uint16_t sq_slot_bytes;
	uint16_t cq_slot_bytes;
};

#define SMI_LOG_SNAPSHOT_BYTES (256)

struct smi_log_view {
	uint32_t rec_bytes;
	uint32_t rec_cnt;
	uint32_t rec_base;
	uint32_t idx_off;
	uint32_t head_off;
	uint32_t span;
	bool counted;
	bool in_ro;
};

struct smi_boot_dialect {
	uint32_t magic;
	bool shared_magic;
	const char *name;
	const char *rpmsg_name;
	int (*rpmsg_attach)(struct smi_transport *tp);
	bool rpmsg_bare;
	int (*probe)(struct smi_transport *tp, struct smi_layout *out,
		     struct gcq_partition_layout *out_gcq_layout);
	bool (*serving)(struct smi_transport *tp, const struct smi_layout *l);
	int (*log_view)(struct smi_transport *tp,
			const struct smi_layout *layout,
			struct smi_log_view *out);
	int (*user_verbs)(struct smi_transport *tp, uint8_t **out, size_t *len);
};

const struct smi_boot_dialect *smi_boot_rpmsg_dialect(const char *name);

bool smi_boot_window_answers(struct smi_transport *tp);

int smi_boot_user_verbs(struct smi_transport *tp, uint8_t **out, size_t *len);

int smi_boot_try(struct smi_transport *tp,
		 const struct smi_boot_dialect *dialect,
		 struct smi_layout *out_layout,
		 struct gcq_partition_layout *out_gcq_layout,
		 struct smi_log_view *out_log_view,
		 const struct smi_boot_dialect **out_dialect, uint32_t *magic);

int smi_boot_probe(struct smi_transport *tp,
		   const struct smi_boot_dialect *dialect,
		   struct smi_layout *out_layout,
		   struct gcq_partition_layout *out_gcq_layout,
		   struct smi_log_view *out_log_view);

#endif
