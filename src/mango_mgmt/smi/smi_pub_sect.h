/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_PUB_SECT_H
#define SMI_PUB_SECT_H

#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"

static inline int smi_pub_accept(void *head, size_t cap, uint16_t fmt,
				 uint16_t min_bytes)
{
	const struct smi_pub_prefix *s = head;

	if ((cap < sizeof(*s)) || (s->fmt != fmt) || (s->hdr_len < min_bytes))
		return -EOPNOTSUPP;
	if (s->hdr_len < cap)
		memset((uint8_t *)head + s->hdr_len, 0, cap - s->hdr_len);

	return 0;
}

static inline int smi_pub_card_ok(struct smi_pub_card *c, size_t len)
{
	return smi_pub_accept(c, len, SMI_PUB_CARD_FMT, SMI_PUB_CARD_MIN_BYTES);
}

static inline int smi_port_status_ok(struct smi_pub_port_status *st, size_t len)
{
	return smi_pub_accept(st, len, SMI_PUB_PORT_STATUS_FMT,
			      SMI_PUB_PORT_STATUS_MIN_BYTES);
}

static inline int smi_pub_array_ok(const struct smi_pub_array *a,
				   uint32_t elem_floor, uint32_t span)
{
	if ((a->stride < elem_floor) || (a->prefix.hdr_len > span) ||
	    ((u64)a->cnt * a->stride > span - a->prefix.hdr_len))
		return -EPROTO;
	return 0;
}

static inline void smi_pub_elem(void *dst, size_t known, const void *src,
				uint32_t stride)
{
	memset(dst, 0, known);
	memcpy(dst, src, min_t(size_t, known, stride));
}

#endif
