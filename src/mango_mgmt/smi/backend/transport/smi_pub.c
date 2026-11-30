// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <asm/barrier.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/processor.h>
#include <linux/stddef.h>
#include <linux/string.h>

#include "smi_pub.h"
#include "smi_pub_sect.h"
#include "smi_transport.h"

#define SMI_PUB_READ_TRIES (4)

static int smi_pub_prefix_ok(const struct smi_pub_prefix *prefix, uint32_t len)
{
	if (!prefix->fmt)
		return -ENODATA;
	if ((prefix->hdr_len < sizeof(*prefix)) || (prefix->hdr_len > len))
		return -EPROTO;
	return 0;
}

int smi_pub_read(struct smi_transport *tp, const struct smi_span *sec,
		 uint32_t at, void *dst, size_t len)
{
	const bool whole = !at && (len >= sizeof(struct smi_pub_prefix));
	struct smi_pub_prefix prefix;
	unsigned int tries;
	uint32_t seq_at, s0, s1;
	int ret;

	if (!tp || !sec || !dst)
		return -EINVAL;
	if (!sec->len)
		return -EOPNOTSUPP;
	if ((at > sec->len) || (len > sec->len - at))
		return -EINVAL;

	seq_at = sec->start + offsetof(struct smi_pub_prefix, seq);
	for (tries = 0; tries < SMI_PUB_READ_TRIES; tries++) {
		ret = smi_transport_ro_read32(tp, seq_at, &s0);
		if (ret)
			return ret;
		if (!(s0 & 1u)) {
			rmb();
			if (!whole)
				ret = smi_transport_ro_read(tp, sec->start,
							    &prefix,
							    sizeof(prefix));
			if (!ret && len)
				ret = smi_transport_ro_read(tp, sec->start + at,
							    dst, len);
			if (ret)
				return ret;
			rmb();
			ret = smi_transport_ro_read32(tp, seq_at, &s1);
			if (ret)
				return ret;
			if (whole)
				memcpy(&prefix, dst, sizeof(prefix));
			if ((s1 == s0) && (prefix.seq == s0))
				return smi_pub_prefix_ok(&prefix, sec->len);
		}
		cpu_relax();
	}

	return -EAGAIN;
}

int smi_pub_get(struct smi_transport *tp, uint16_t kind, uint16_t inst,
		uint32_t at, void *buf, size_t len)
{
	const struct smi_pub_layout *pub = smi_transport_pub(tp);
	const struct smi_span *sec = smi_pub_find(pub, kind, inst);

	if (smi_transport_halted(tp))
		return -ESHUTDOWN;
	if (!sec)
		return -EOPNOTSUPP;

	return smi_pub_read(tp, sec, at, buf, len);
}

int smi_pub_card_head(struct smi_transport *tp,
		      const struct smi_pub_layout *pub,
		      struct smi_pub_card *out, size_t len)
{
	const struct smi_span *sec = smi_pub_find(pub, SMI_SECTION_CARD, 0);
	int ret;

	memset(out, 0, sizeof(*out));
	if (!sec)
		return -EOPNOTSUPP;
	ret = smi_pub_read(tp, sec, 0, out,
			   min3(len, sizeof(*out), (size_t)sec->len));
	return ret ? ret : smi_pub_card_ok(out, sizeof(*out));
}

int smi_pub_len(struct smi_transport *tp, uint16_t kind, uint16_t inst)
{
	const struct smi_span *sec =
		smi_pub_find(smi_transport_pub(tp), kind, inst);

	return (sec && sec->len) ? (int)sec->len : -EOPNOTSUPP;
}

int smi_pub_log_ok(const struct smi_pub_log *head, uint32_t span)
{
	const struct smi_pub_array *a = &head->arr;

	if (!a->prefix.seq || (a->prefix.seq & 1u))
		return -EAGAIN;
	if ((a->prefix.fmt != SMI_PUB_LOG_FMT) ||
	    (a->prefix.hdr_len < SMI_PUB_LOG_MIN_BYTES) || !a->cnt ||
	    (a->cnt & (a->cnt - 1)))
		return -EOPNOTSUPP;
	return smi_pub_array_ok(a, SMI_LOG_LINE_MIN_BYTES, span);
}
