// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "transport/smi_pub.h"

#include "smi_v2_pub.h"
#include "smi_cmd.h"
#include "smi_log.h"
#include "smi_pub_sect.h"
#include "smi_smc_internal.h"

static int smi_v2_whole(struct smc_control_ctx *smc, uint16_t kind,
			uint16_t inst, uint16_t fmt, uint16_t min_bytes,
			void *head, size_t size, uint8_t **buf, uint32_t *len)
{
	struct smi_transport *tp = smi_cmd_tp(smc->cmd);
	const int n = smi_pub_len(tp, kind, inst);
	int ret;

	*buf = NULL;
	if ((n < 0) || (n < min_bytes))
		return -EOPNOTSUPP;

	*buf = kvzalloc(n, GFP_KERNEL);
	if (!*buf)
		return -ENOMEM;
	ret = smi_pub_get(tp, kind, inst, 0, *buf, n);
	if (!ret) {
		memset(head, 0, size);
		memcpy(head, *buf, min_t(size_t, size, n));
		ret = smi_pub_accept(head, size, fmt, min_bytes);
	}
	if (ret) {
		kvfree(*buf);
		*buf = NULL;
		return ret;
	}
	*len = n;
	return 0;
}

static void smi_v2_info_put(struct smi_v2_info *info)
{
	kvfree(info->buf);
	info->buf = NULL;
}

static int smi_v2_info_get(struct smc_control_ctx *smc, struct smi_v2_info *out)
{
	int ret;

	ret = smi_v2_whole(smc, SMI_SECTION_SENSOR_INFO, 0,
			   SMI_PUB_SENSOR_INFO_FMT,
			   SMI_PUB_SENSOR_INFO_MIN_BYTES, &out->head,
			   sizeof(out->head), &out->buf, &out->len);
	if (ret)
		return ret;
	ret = smi_pub_array_ok(&out->head.arr, SMI_SENSOR_INFO_MIN_BYTES,
			       out->len);
	if (ret)
		smi_v2_info_put(out);
	return ret;
}

static int smi_v2_info_hold(struct smc_control_ctx *smc, bool fresh)
{
	struct smi_v2_info *info = &smc->pub_scratch.info;

	if (info->buf && !fresh)
		return 0;
	smi_v2_info_put(info);
	return smi_v2_info_get(smc, info);
}

void smi_v2_info_at(const struct smi_v2_info *info, uint32_t i,
		    struct smi_sensor_info *out)
{
	const struct smi_pub_array *a = &info->head.arr;

	smi_pub_elem(out, sizeof(*out),
		     info->buf + a->prefix.hdr_len + (size_t)i * a->stride,
		     a->stride);
}

static bool smi_v2_info_names_one(const struct smi_v2_info *info, uint32_t i,
				  const struct smi_sensor_info *e)
{
	struct smi_sensor_info o;
	uint32_t j;

	if (!e->id)
		return false;
	for (j = 0; j < info->head.arr.cnt; j++) {
		if (j == i)
			continue;
		smi_v2_info_at(info, j, &o);
		if ((o.rid == e->rid) && (o.id == e->id))
			return false;
	}
	return true;
}

bool smi_v2_info_find(const struct smi_v2_info *info, uint8_t rid, uint8_t id,
		      uint32_t *at, struct smi_sensor_info *out)
{
	uint32_t i;

	for (i = 0; i < info->head.arr.cnt; i++) {
		smi_v2_info_at(info, i, out);
		if ((out->rid != rid) || (out->id != id))
			continue;
		if (!smi_v2_info_names_one(info, i, out))
			return false;
		*at = i;
		return true;
	}
	return false;
}

void smi_v2_sensor_describe(const struct smi_sensor_info *e,
			    struct smi_sensor *s)
{
	size_t i;

	s->rid = e->rid;
	s->id = e->id;
	s->unit_exp = e->unit_exp;
	s->mask = e->field_mask;
	s->kind = e->kind;
	for (i = 0; i < SMI_THR_CNT; i++)
		s->thr[i] = e->thr[i];
	memset(s->name, 0, sizeof(s->name));
	memcpy(s->name, e->name, min(sizeof(s->name) - 1, sizeof(e->name)));
}

static int smi_v2_records(struct smc_control_ctx *smc,
			  const struct smi_repo_desc *desc,
			  struct smi_repo *repo)
{
	const struct smi_v2_info *info = &smc->pub_scratch.info;
	struct smi_sensor_info e;
	uint32_t i, n = 0, cnt = 0;
	int ret;

	ret = smi_v2_info_hold(smc, false);
	if (ret)
		return ret;
	for (i = 0; i < info->head.arr.cnt; i++) {
		smi_v2_info_at(info, i, &e);
		cnt += (e.rid == desc->rid);
	}
	if (!cnt || (cnt > U8_MAX))
		return cnt ? -EPROTO : -ENOMSG;

	repo->block =
		devm_kcalloc(smc->dev, cnt, sizeof(*repo->sensors), GFP_KERNEL);
	if (!repo->block)
		return -ENOMEM;
	repo->sensors = repo->block;
	for (i = 0; i < info->head.arr.cnt; i++) {
		smi_v2_info_at(info, i, &e);
		if (e.rid != desc->rid)
			continue;
		if (!smi_v2_info_names_one(info, i, &e))
			return -EPROTO;
		smi_v2_sensor_describe(&e, &repo->sensors[n]);
		repo->sensors[n].status = SMI_SENSOR_STATUS_VALID;
		n++;
	}
	repo->num_records = (uint8_t)n;
	return 0;
}

static int smi_v2_board(struct smc_control_ctx *smc, struct smi_repo *repo)
{
	struct smi_pub_array head;
	struct smi_board_field f;
	uint8_t *buf;
	uint32_t len, i;
	int ret;

	ret = smi_v2_whole(smc, SMI_SECTION_BOARD, 0, SMI_PUB_BOARD_FMT,
			   SMI_PUB_BOARD_MIN_BYTES, &head, sizeof(head), &buf,
			   &len);
	if (ret)
		return ret;
	ret = smi_pub_array_ok(&head, SMI_BOARD_FIELD_MIN_BYTES, len);
	if (!ret && !head.cnt)
		ret = -ENOMSG;
	if (ret)
		goto out;

	repo->block = devm_kzalloc(smc->dev, sizeof(*repo->board), GFP_KERNEL);
	if (!repo->block) {
		ret = -ENOMEM;
		goto out;
	}
	repo->board = repo->block;
	repo->num_records = 1;
	for (i = 0; i < head.cnt; i++) {
		struct smi_board_entry *to;

		smi_pub_elem(&f, sizeof(f),
			     buf + head.prefix.hdr_len +
				     (size_t)i * head.stride,
			     head.stride);
		if (f.field >= SMI_BOARD_FIELD_END)
			continue;
		to = &repo->board->f[f.field];
		to->len =
			min3((size_t)f.len, sizeof(f.body), sizeof(to->bytes));
		memcpy(to->bytes, f.body, to->len);
	}
out:
	kvfree(buf);
	return ret;
}

static int smi_v2_fpt(struct smc_control_ctx *smc, struct smi_repo *repo)
{
	struct smi_transport *tp = smi_cmd_tp(smc->cmd);
	struct smi_pub_storage head[SMI_SMC_BOOT_DEVICE_MAX] = { 0 };
	uint8_t *buf[SMI_SMC_BOOT_DEVICE_MAX] = { 0 };
	struct smi_partition *at;
	struct smi_fpt *fpt;
	size_t total = 0;
	int ret = -ENOMSG;
	unsigned int d;
	uint32_t len;

	for (d = 0; d < SMI_SMC_BOOT_DEVICE_MAX; d++) {
		if (smi_pub_len(tp, SMI_SECTION_STORAGE, d) < 0)
			continue;
		ret = smi_v2_whole(smc, SMI_SECTION_STORAGE, d,
				   SMI_PUB_STORAGE_FMT,
				   SMI_PUB_STORAGE_MIN_BYTES, &head[d],
				   sizeof(head[d]), &buf[d], &len);
		if (!ret)
			ret = smi_v2_storage_ok(&head[d], len);
		if (ret)
			goto out;
		total += head[d].arr.cnt;
	}
	if (ret)
		goto out;

	fpt = devm_kzalloc(smc->dev, sizeof(*fpt) + total * sizeof(*at),
			   GFP_KERNEL);
	if (!fpt) {
		ret = -ENOMEM;
		goto out;
	}
	at = (struct smi_partition *)(fpt + 1);
	for (d = 0; d < SMI_SMC_BOOT_DEVICE_MAX; d++) {
		if (!buf[d])
			continue;
		smi_v2_storage_copy(buf[d], &head[d], &fpt->hdr[d], at);
		fpt->part[d] = head[d].arr.cnt ? at : NULL;
		at += head[d].arr.cnt;
	}
	repo->block = fpt;
	repo->num_records = 1;
out:
	for (d = 0; d < SMI_SMC_BOOT_DEVICE_MAX; d++)
		kvfree(buf[d]);
	return ret;
}

int smi_v2_pub_repo_read(struct smc_control_ctx *smc_ctx,
			 const struct smi_repo_desc *desc,
			 struct smi_repo *repo)
{
	int ret;

	if (!smc_ctx || !desc || !repo)
		return -EINVAL;

	repo->rid = desc->rid;
	switch (desc->kind) {
	case SmiRepoKind_Records:
		ret = smi_v2_records(smc_ctx, desc, repo);
		break;
	case SmiRepoKind_BdInfo:
		ret = smi_v2_board(smc_ctx, repo);
		break;
	case SmiRepoKind_Fpt:
		ret = smi_v2_fpt(smc_ctx, repo);
		break;
	default:
		ret = -EINVAL;
		break;
	}
	repo->fail_logged = false;
	if (ret && (ret != -ENOMSG))
		smi_repo_free_payload(smc_ctx->dev, repo);
	return ret;
}

int smi_v2_storage_ok(const struct smi_pub_storage *head, uint32_t len)
{
	int ret = smi_pub_array_ok(&head->arr, SMI_STORAGE_PART_MIN_BYTES, len);

	if (!ret && (head->arr.cnt > U8_MAX))
		ret = -EOVERFLOW;
	return ret;
}

void smi_v2_storage_copy(const uint8_t *buf, const struct smi_pub_storage *head,
			 struct smi_fpt_header *hdr,
			 struct smi_partition *parts)
{
	struct smi_storage_part p;
	uint32_t i;

	hdr->version = head->fpt_version;
	hdr->header_size = head->fpt_hdr_size;
	hdr->entry_size = head->fpt_entry_size;
	hdr->num_entries = (uint8_t)head->arr.cnt;
	for (i = 0; i < head->arr.cnt; i++) {
		smi_pub_elem(&p, sizeof(p),
			     buf + head->arr.prefix.hdr_len +
				     (size_t)i * head->arr.stride,
			     head->arr.stride);
		parts[i] = (struct smi_partition){ .type = p.type,
						   .base_addr = p.base,
						   .partition_size = p.size };
	}
}

#define SMI_PUB_SAMPLE_PERIODS (3u)

static uint32_t pub_record_census(const struct smi_repo *repos, uint32_t cnt)
{
	uint32_t i, n = 0;

	for (i = 0; i < cnt; i++)
		if (smi_repo_records(&repos[i]))
			n += repos[i].num_records;
	return n;
}

static void *scratch_grow(void *buf, size_t *cap, size_t need)
{
	void *p;

	if (*cap >= need)
		return buf;

	p = kvmalloc(need, GFP_KERNEL);
	if (!p)
		return NULL;

	kvfree(buf);
	*cap = need;
	return p;
}

static int pub_scratch_fit(struct smc_control_ctx *smc,
			   const struct smi_repo *repos, uint32_t cnt,
			   uint32_t len)
{
	struct smi_pub_scratch *s = &smc->pub_scratch;
	const uint32_t records = pub_record_census(repos, cnt);
	uint8_t *sect;

	if (s->slot_cnt != records) {
		uint32_t *slot = scratch_grow(s->slot, &s->slot_bytes,
					      (size_t)records * sizeof(*slot));

		if (records && !slot)
			return -ENOMEM;
		s->slot = slot;
		s->slot_cnt = records;
		s->paired = false;
	}

	sect = scratch_grow(s->sect, &s->sect_bytes, len);
	if (!sect)
		return -ENOMEM;
	s->sect = sect;
	return 0;
}

int smi_pub_sensors_check(struct smi_pub_sensors *hdr, uint32_t len)
{
	int ret = smi_pub_accept(hdr, sizeof(*hdr), SMI_PUB_SENSORS_FMT,
				 SMI_PUB_SENSORS_MIN_BYTES);

	if (ret)
		return ret;
	if (!hdr->arr.cnt)
		return -ENODATA;

	return smi_pub_array_ok(&hdr->arr, SMI_SENSOR_READING_MIN_BYTES, len);
}

static bool pub_pairing_current(const struct smi_pub_scratch *s,
				const struct smi_pub_sensors *hdr)
{
	return s->paired && (s->key.catalog_rev == hdr->catalog_rev) &&
	       (s->key.cnt == hdr->arr.cnt) &&
	       (s->key.stride == hdr->arr.stride);
}

static bool pub_info_pairs(const struct smi_v2_info *info,
			   const struct smi_pub_sensors *hdr)
{
	return info->buf && (info->head.catalog_rev == hdr->catalog_rev) &&
	       (info->head.arr.cnt == hdr->arr.cnt);
}

static uint32_t pub_slot_of(const struct smi_v2_info *info,
			    struct smi_sensor *rec)
{
	struct smi_sensor_info e;
	uint32_t at;

	if (!smi_v2_info_find(info, rec->rid, rec->id, &at, &e))
		return SMI_PUB_NO_SLOT;
	smi_v2_sensor_describe(&e, rec);
	return at;
}

static int pub_pair(struct smc_control_ctx *smc, struct smi_repo *repos,
		    uint32_t cnt, const struct smi_pub_sensors *hdr)
{
	struct smi_pub_scratch *s = &smc->pub_scratch;
	uint32_t i, r, at = 0;
	int ret;

	ret = smi_v2_info_hold(smc, !pub_info_pairs(&s->info, hdr));
	if (!ret && !pub_info_pairs(&s->info, hdr))
		ret = -EAGAIN;
	if (ret)
		return ret;

	for (i = 0; i < cnt; i++) {
		struct smi_sensor *recs = smi_repo_records(&repos[i]);

		for (r = 0; recs && (r < repos[i].num_records); r++, at++)
			s->slot[at] = pub_slot_of(&s->info, &recs[r]);
	}

	s->paired = true;
	s->key.catalog_rev = hdr->catalog_rev;
	s->key.cnt = hdr->arr.cnt;
	s->key.stride = hdr->arr.stride;
	return 0;
}

static bool pub_sample_stale(struct smc_control_ctx *smc,
			     const struct smi_pub_sensors *hdr)
{
	struct smi_pub_card st;
	s32 age;

	if (!hdr->period_ms ||
	    smi_smc_pub_card(smc, &st, SMI_PUB_CARD_POLL_BYTES))
		return false;

	age = (s32)(st.uptime_ms - hdr->sample_uptime_ms);
	return age > (s64)SMI_PUB_SAMPLE_PERIODS * hdr->period_ms;
}

int smi_v2_pub_repo_refresh(struct smc_control_ctx *smc, struct smi_repo *repos,
			    uint32_t cnt, uint32_t asked)
{
	struct smi_transport *tp = smi_cmd_tp(smc->cmd);
	struct smi_pub_scratch *s = &smc->pub_scratch;
	struct smi_pub_sensors hdr = { 0 };
	const int len = smi_pub_len(tp, SMI_SECTION_SENSORS, 0);
	uint32_t i, r, at = 0;
	int ret;

	if (len < 0)
		return len;

	ret = pub_scratch_fit(smc, repos, cnt, len);
	if (!ret)
		ret = smi_pub_get(tp, SMI_SECTION_SENSORS, 0, 0, s->sect, len);
	if (ret)
		return ret;

	memcpy(&hdr, s->sect, min_t(size_t, sizeof(hdr), len));
	ret = smi_pub_sensors_check(&hdr, len);
	if (ret == -EOPNOTSUPP) {
		if (!s->fmt_warned) {
			s->fmt_warned = true;
			SMI_DEV_WARN(
				smc->dev,
				"published sensor format %u (head %u B) unknown: values unavailable",
				hdr.arr.prefix.fmt, hdr.arr.prefix.hdr_len);
		}
		return -ENODATA;
	}
	if (ret)
		return ret;
	if (pub_sample_stale(smc, &hdr))
		return -ENODATA;

	if (!pub_pairing_current(s, &hdr)) {
		ret = pub_pair(smc, repos, cnt, &hdr);
		if (ret) {
			s->paired = false;
			return ret;
		}
	}

	for (i = 0; i < cnt; i++) {
		struct smi_sensor *recs = smi_repo_records(&repos[i]);

		if (!recs)
			continue;
		for (r = 0; r < repos[i].num_records; r++, at++) {
			struct smi_sensor_reading cell;

			if (SMI_PUB_NO_SLOT == s->slot[at]) {
				recs[r].status = SMI_SENSOR_STATUS_NO_DATA;
				continue;
			}
			smi_pub_elem(&cell, sizeof(cell),
				     s->sect + hdr.arr.prefix.hdr_len +
					     (size_t)s->slot[at] *
						     hdr.arr.stride,
				     hdr.arr.stride);
			recs[r].value = cell.value;
			recs[r].avg = cell.avg;
			recs[r].max = cell.peak;
			recs[r].status = cell.status;
		}
		repos[i].have_values = true;
		repos[i].last_update = jiffies;
	}

	return 0;
}
