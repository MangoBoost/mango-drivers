/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_PUB_H
#define SMI_PUB_H

#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_boot.h"

struct smi_transport;

int smi_pub_read(struct smi_transport *tp, const struct smi_span *sec,
		 uint32_t at, void *dst, size_t len);

int smi_pub_get(struct smi_transport *tp, uint16_t kind, uint16_t inst,
		uint32_t at, void *buf, size_t len);

int smi_pub_len(struct smi_transport *tp, uint16_t kind, uint16_t inst);

int smi_pub_card_head(struct smi_transport *tp,
		      const struct smi_pub_layout *pub,
		      struct smi_pub_card *out, size_t len);

int smi_pub_log_ok(const struct smi_pub_log *head, uint32_t span);

#endif
