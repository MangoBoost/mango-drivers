/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_TLV_H
#define SMI_TLV_H

#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>

#include "contract/smi/smi_abi.h"

struct smi_tlv_rec {
	uint16_t type;
	uint16_t len;
	const uint8_t *body;
};

static inline bool smi_tlv_next(const uint8_t *buf, int *rem, size_t *at,
				struct smi_tlv_rec *out)
{
	struct smi_tlv_hdr hdr;

	if (*rem < (int)sizeof(hdr))
		return false;

	memcpy(&hdr, buf + *at, sizeof(hdr));
	if ((int)hdr.len > (*rem - (int)sizeof(hdr)))
		return false;

	out->type = hdr.type;
	out->len = hdr.len;
	out->body = buf + *at + sizeof(hdr);
	*at += sizeof(hdr) + hdr.len;
	*rem -= (int)sizeof(hdr) + (int)hdr.len;

	return true;
}

struct smi_desc_rule {
	uint16_t min_bytes;
	uint16_t key_bytes;
};

struct smi_desc_ref {
	uint16_t type;
	uint16_t len;
	const uint8_t *body;
	bool taken;
};

struct smi_desc_chain {
	const uint8_t *bytes;
	int len;
	struct smi_desc_ref *refs;
	uint32_t ref_cnt;
};

static inline int smi_desc_count(const uint8_t *recs, int len)
{
	struct smi_tlv_rec r;
	int rem = len, n = 0;
	size_t at = 0;

	while (smi_tlv_next(recs, &rem, &at, &r))
		n++;
	return rem ? -EPROTO : n;
}

static inline void smi_desc_refs(struct smi_desc_chain *c)
{
	struct smi_tlv_rec r;
	int rem = c->len;
	size_t at = 0;

	c->ref_cnt = 0;
	while (smi_tlv_next(c->bytes, &rem, &at, &r))
		c->refs[c->ref_cnt++] = (struct smi_desc_ref){ .type = r.type,
							       .len = r.len,
							       .body = r.body };
}

static inline bool smi_desc_takes(const struct smi_desc_chain *c,
				  const struct smi_desc_ref *r,
				  const struct smi_desc_rule *rule)
{
	uint32_t i;

	if (r->len < rule->min_bytes)
		return false;
	for (i = 0; i < c->ref_cnt; i++) {
		const struct smi_desc_ref *o = &c->refs[i];

		if ((o != r) && (o->type == r->type) &&
		    (o->len >= rule->key_bytes) &&
		    !memcmp(o->body, r->body, rule->key_bytes))
			return false;
	}
	return true;
}

static inline const struct smi_desc_ref *
smi_desc_each(const struct smi_desc_chain *c, uint16_t type, uint32_t *at)
{
	while (*at < c->ref_cnt) {
		const struct smi_desc_ref *r = &c->refs[(*at)++];

		if ((r->type == type) && r->taken)
			return r;
	}
	return NULL;
}

static inline uint32_t smi_desc_stated(const struct smi_desc_chain *c,
				       uint16_t type)
{
	uint32_t i, n = 0;

	for (i = 0; i < c->ref_cnt; i++)
		n += (c->refs[i].type == type);
	return n;
}

static inline void smi_desc_copy(void *dst, size_t cap, const uint8_t *body,
				 uint16_t len)
{
	memset(dst, 0, cap);
	memcpy(dst, body, min_t(size_t, cap, len));
}

#endif
