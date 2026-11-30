// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <asm/barrier.h>
#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/string.h>

#include "transport/smi_boot.h"
#include "transport/smi_transport.h"

#include "smi_card_log.h"

#define SMI_CARD_LOG_BATCH_MAX (1024u)

void smi_card_log_init(struct smi_card_log *log)
{
	mutex_init(&log->lock);
	log->next = 0;
	log->valid = false;
	log->stopped = false;
}

void smi_card_log_forget(struct smi_card_log *log)
{
	mutex_lock(&log->lock);
	log->valid = false;
	mutex_unlock(&log->lock);
}

static void smi_card_log_emit(struct device *dev,
			      const struct smi_card_log_batch *batch)
{
	u32 i;

	if (batch->lost)
		dev_info(dev, "card log: %u lines were not read\n",
			 batch->lost);
	for (i = 0; i < batch->count; i++) {
		if (!batch->text[i][0])
			continue;
		dev_info(dev, "%*pE\n",
			 (int)strnlen(batch->text[i], sizeof(*batch->text)),
			 batch->text[i]);
	}
}

static s32 smi_card_log_ahead(u32 a, u32 b)
{
	return (s32)(a - b);
}

static int smi_card_log_copy(struct smi_transport *tp, u32 first, u32 n,
			     bool counted, struct smi_card_log_batch *batch)
{
	const u32 slots = smi_transport_log_records(tp);
	const size_t text =
		counted ? sizeof(struct smi_log_line) : sizeof(*batch->text);
	u32 i;

	batch->text = kvcalloc(n, sizeof(*batch->text), GFP_KERNEL);
	if (!batch->text)
		return -ENOMEM;

	for (i = 0; i < n; i++) {
		const u32 at = counted ? ((first + i) & (slots - 1))
				       : ((first + i) % slots);
		char *line = batch->text[batch->count];

		if (smi_transport_log_read_record(tp, at, line,
						  sizeof(*batch->text)))
			break;
		line[text - 1] = '\0';
		batch->count++;
	}
	return 0;
}

static int smi_card_log_take_slots(struct smi_transport *tp,
				   struct smi_card_log *log,
				   struct smi_card_log_batch *batch)
{
	const u32 slots = smi_transport_log_records(tp);
	u32 idx, n;
	int ret;

	ret = smi_transport_log_index(tp, &idx);
	if (ret)
		return ret;

	n = (idx >= log->next) ? (idx - log->next) : (slots - log->next + idx);
	n = min(n, SMI_CARD_LOG_BATCH_MAX);
	if (!n)
		return 0;
	ret = smi_card_log_copy(tp, log->next, n, false, batch);
	if (!ret)
		log->next = (log->next + batch->count) % slots;
	return ret;
}

static int smi_card_log_take_counted(struct smi_transport *tp,
				     struct smi_card_log *log,
				     struct smi_card_log_batch *batch)
{
	const u32 keep = smi_transport_log_records(tp) - 1;
	u32 before, after, start, lost, tail;
	s32 over;
	int ret;

	ret = smi_transport_log_head(tp);
	if (ret)
		return ret;
	ret = smi_transport_log_index(tp, &before);
	if (ret)
		return ret;
	if (log->valid && (smi_card_log_ahead(before, log->next) < 0))
		log->valid = false;

	if (log->valid) {
		const u32 unread = before - log->next;

		lost = (unread > keep) ? unread - keep : 0;
		start = (unread > keep) ? before - keep : log->next;
	} else {
		start = (before > keep) ? before - keep : 0;
		lost = start;
	}

	rmb();
	if (before != start) {
		ret = smi_card_log_copy(tp, start, before - start, true, batch);
		if (ret)
			return ret;
	}
	tail = (before - start) - batch->count;

	rmb();
	if (smi_transport_log_index(tp, &after) || smi_transport_log_head(tp) ||
	    (smi_card_log_ahead(after, before) < 0)) {
		kvfree(batch->text);
		*batch = (struct smi_card_log_batch){ 0 };
		log->valid = false;
		return 0;
	}
	over = clamp_t(s32, smi_card_log_ahead(after - keep, start), 0,
		       (s32)batch->count);
	if (over) {
		memmove(batch->text, batch->text + over,
			(batch->count - over) * sizeof(*batch->text));
		batch->count -= over;
	}
	batch->lost = lost + over + tail;
	log->next = before;
	log->valid = true;
	return 0;
}

int smi_card_log_take(struct smi_transport *tp, struct smi_card_log *log,
		      struct smi_card_log_batch *batch)
{
	*batch = (struct smi_card_log_batch){ 0 };

	if (!smi_transport_log_records(tp))
		return -EOPNOTSUPP;
	return smi_transport_log_counted(tp)
		       ? smi_card_log_take_counted(tp, log, batch)
		       : smi_card_log_take_slots(tp, log, batch);
}

static void smi_card_log_once(struct smi_card_log *log, struct device *dev,
			      struct smi_transport *tp)
{
	struct smi_card_log_batch batch;

	if (!smi_boot_window_answers(tp))
		return;
	if (smi_card_log_take(tp, log, &batch))
		return;
	smi_card_log_emit(dev, &batch);
	kvfree(batch.text);
}

void smi_card_log_read(struct smi_card_log *log, struct device *dev,
		       struct smi_transport *tp)
{
	mutex_lock(&log->lock);
	if (!log->stopped)
		smi_card_log_once(log, dev, tp);
	mutex_unlock(&log->lock);
}

void smi_card_log_stop(struct smi_card_log *log, struct device *dev,
		       struct smi_transport *tp)
{
	mutex_lock(&log->lock);
	if (!log->stopped)
		smi_card_log_once(log, dev, tp);
	log->stopped = true;
	mutex_unlock(&log->lock);
}
