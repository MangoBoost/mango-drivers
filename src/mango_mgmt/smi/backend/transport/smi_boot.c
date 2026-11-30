// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "smi_boot.h"
#include "smi_boot_v2.h"
#include "smi_log.h"
#include "smi_transport.h"
#include "smi_transport_backend.h"

#define SMI_BOOT_POLL_INTERVAL_MS (100)
#define SMI_BOOT_POLL_RETRIES (300)

#define SMI_BOOT_SERVE_INTERVAL_MS (200)
#define SMI_BOOT_SERVE_RETRIES                                                 \
	(SMI_BOOT_SERVE_BUDGET_MS / SMI_BOOT_SERVE_INTERVAL_MS)

static const struct smi_boot_dialect *const smi_boot_dialects[] = {
	&smi_boot_dialect_v2,
};

static int smi_boot_word(struct smi_transport *tp,
			 const struct smi_boot_dialect *d, uint32_t *word)
{
	return d->shared_magic
		       ? smi_transport_ro_read(tp, 0, word, sizeof(*word))
		       : smi_transport_window_read(tp, 0, word, sizeof(*word));
}

static const struct smi_boot_dialect *smi_boot_dialect_of(uint32_t magic)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(smi_boot_dialects); i++)
		if (smi_boot_dialects[i]->magic == magic)
			return smi_boot_dialects[i];
	return NULL;
}

const struct smi_boot_dialect *smi_boot_rpmsg_dialect(const char *name)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(smi_boot_dialects); i++)
		if (!strcmp(smi_boot_dialects[i]->rpmsg_name, name))
			return smi_boot_dialects[i];
	return NULL;
}

bool smi_boot_window_answers(struct smi_transport *tp)
{
	const struct smi_boot_dialect *d = smi_transport_dialect(tp);
	uint32_t word;

	if (!d)
		return false;
	if (d->rpmsg_bare && (FW_IF_TYPE_RPMSG == smi_transport_type(tp)))
		return true;

	return !smi_boot_word(tp, d, &word) && (word == d->magic);
}

int smi_boot_user_verbs(struct smi_transport *tp, uint8_t **out, size_t *len)
{
	const struct smi_boot_dialect *d = smi_transport_dialect(tp);

	if (!tp || !out || !len)
		return -EINVAL;
	if (!d)
		return -EOPNOTSUPP;
	if (d->user_verbs)
		return d->user_verbs(tp, out, len);

	*len = 0;
	*out = kmalloc(0, GFP_KERNEL);
	return 0;
}

int smi_boot_try(struct smi_transport *tp,
		 const struct smi_boot_dialect *dialect,
		 struct smi_layout *out_layout,
		 struct gcq_partition_layout *out_gcq_layout,
		 struct smi_log_view *out_log_view,
		 const struct smi_boot_dialect **out_dialect, uint32_t *magic)
{
	struct device *dev = smi_transport_dev(tp);
	const struct smi_boot_dialect *d = dialect;
	uint32_t word;
	int ret;

	*magic = 0;
	ret = d ? smi_boot_word(tp, d, &word)
		: smi_transport_window_read(tp, 0, &word, sizeof(word));
	if (ret)
		return ret;
	if (!word || (word == U32_MAX))
		return -ENODATA;
	*magic = word;
	if (!d)
		d = smi_boot_dialect_of(*magic);
	if (!d || (d->magic != *magic)) {
		SMI_DEV_VDBG(dev, "No dialect claims magic 0x%x", *magic);
		return -EOPNOTSUPP;
	}

	ret = d->probe(tp, out_layout, out_gcq_layout);
	if (!ret) {
		out_layout->dialect = d;
		smi_transport_fit_pub(tp, &out_layout->pub);
		memset(out_log_view, 0, sizeof(*out_log_view));
		if (d->log_view && d->log_view(tp, out_layout, out_log_view))
			memset(out_log_view, 0, sizeof(*out_log_view));
		*out_dialect = d;
		SMI_DEV_VDBG(
			dev,
			"%s window: data 0x%x+0x%x, boot %u, %u section(s), generations 0x%x",
			d->name, out_layout->data.start, out_layout->data.len,
			out_layout->pub.boot, out_layout->pub.region_cnt,
			out_layout->gens);
	}
	return ret;
}

static int smi_boot_await_service(struct smi_transport *tp,
				  const struct smi_boot_dialect *dialect,
				  const struct smi_layout *layout)
{
	struct device *dev = smi_transport_dev(tp);
	int i;

	if (!dialect || !dialect->serving)
		return 0;

	for (i = 0; i < SMI_BOOT_SERVE_RETRIES && !smi_transport_stopping(tp);
	     i++) {
		if (dialect->serving(tp, layout)) {
			if (i)
				SMI_DEV_INFO(dev, "card serving after %d ms",
					     SMI_BOOT_SERVE_INTERVAL_MS * i);
			return 0;
		}
		msleep(SMI_BOOT_SERVE_INTERVAL_MS);
	}
	if (smi_transport_stopping(tp))
		return -ECANCELED;

	SMI_DEV_WARN(dev, "card not serving after %d ms; attaching anyway",
		     SMI_BOOT_SERVE_INTERVAL_MS * SMI_BOOT_SERVE_RETRIES);
	return 0;
}

static int smi_boot_no_descriptor(struct smi_transport *tp, int last,
				  uint32_t magic)
{
	const int ms = SMI_BOOT_POLL_INTERVAL_MS * SMI_BOOT_POLL_RETRIES;
	struct device *dev = smi_transport_dev(tp);

	if (last != -EOPNOTSUPP) {
		SMI_DEV_ERR(dev, "No descriptor after %d ms: %s (%d)", ms,
			    magic ? "descriptor refused" : "not ready", last);
		return -ETIMEDOUT;
	}

	SMI_DEV_ERR(dev, "No descriptor after %d ms: magic 0x%08x unknown", ms,
		    magic);

	return -EOPNOTSUPP;
}

int smi_boot_probe(struct smi_transport *tp,
		   const struct smi_boot_dialect *dialect,
		   struct smi_layout *out_layout,
		   struct gcq_partition_layout *out_gcq_layout,
		   struct smi_log_view *out_log_view)
{
	const struct smi_boot_dialect *found = NULL;
	uint32_t magic = 0;
	int ret = -ENODATA;
	int i;

	if (!tp || !out_layout || !out_gcq_layout || !out_log_view)
		return -EINVAL;

	for (i = 0; i < SMI_BOOT_POLL_RETRIES; i++) {
		if (smi_transport_stopping(tp))
			return -ECANCELED;
		ret = smi_boot_try(tp, dialect, out_layout, out_gcq_layout,
				   out_log_view, &found, &magic);
		if (!ret) {
			SMI_DEV_VDBG(smi_transport_dev(tp),
				     "Window descriptor ready after %d ms",
				     SMI_BOOT_POLL_INTERVAL_MS * i);
			return smi_boot_await_service(tp, found, out_layout);
		}
		msleep(SMI_BOOT_POLL_INTERVAL_MS);
	}

	return smi_boot_no_descriptor(tp, ret, magic);
}
