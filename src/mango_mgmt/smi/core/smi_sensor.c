// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/vmalloc.h>

#include "backend/smi_smc_control.h"
#include "smi_rpc.h"
#include "contract/smi/smi_abi.h"

#include "smi_port.h"
#include "smi_sensor.h"
#include "smi_top.h"

static struct smi_repo *find_repo(struct pf_dev_struct *pf_dev, uint8_t rid);
static struct smi_sensor *find_record(struct pf_dev_struct *pf_dev, uint8_t rid,
				      int sid);

static void repo_reset(struct device *dev, struct smi_repo *repo,
		       const struct smi_repo_desc *desc,
		       enum smi_repo_state state, int err)
{
	smi_repo_free_payload(dev, repo);
	repo->rid = desc->rid;
	repo->state = state;
	repo->last_error = err;
}

static bool core_reads(enum smi_repo_kind kind)
{
	return (SmiRepoKind_Records == kind) || (SmiRepoKind_BdInfo == kind);
}

static int discover_one_repo(struct pf_dev_struct *pf_dev,
			     const struct smi_repo_desc *desc,
			     struct smi_repo *repo, int *empty_sdr_count)
{
	struct device *dev = pf_dev->dev;
	int ret;

	if (!core_reads(desc->kind)) {
		repo_reset(dev, repo, desc, SMI_REPO_STATE_ABSENT, -EOPNOTSUPP);
		return 0;
	}

	ret = smi_smc_repo_read(pf_dev->smc_ctx, desc, repo);

	if (!ret) {
		repo->state = SMI_REPO_STATE_PRESENT;
		repo->last_error = 0;
		return 0;
	}

	if (smi_cmd_aborted(ret)) {
		repo_reset(dev, repo, desc, SMI_REPO_STATE_ABSENT, ret);
		return ret;
	}

	if (ret == -ENOMSG) {
		if (!desc->optional)
			SMI_DEV_WARN(dev, "%s repo (0x%x) is empty", desc->name,
				     desc->rid);
		repo_reset(dev, repo, desc, SMI_REPO_STATE_EMPTY, ret);
		*empty_sdr_count += !desc->optional;
		return 0;
	}

	if (!desc->optional && !repo->fail_logged)
		SMI_DEV_ERR(dev, "%s repo (0x%x) not read (%d)", desc->name,
			    desc->rid, ret);
	repo_reset(dev, repo, desc, SMI_REPO_STATE_ABSENT, ret);

	if (!desc->optional)
		return ret;
	return 0;
}

static void delete_sensors_locked(struct pf_dev_struct *pf_dev)
{
	int i;

	if (!pf_dev->sensor_repos || (pf_dev->num_sensor_repos == 0))
		return;

	for (i = 0; i < pf_dev->num_sensor_repos; i++)
		smi_repo_free_payload(pf_dev->dev, &(pf_dev->sensor_repos[i]));

	devm_kfree(pf_dev->dev, pf_dev->sensor_repos);
	pf_dev->sensor_repos = NULL;
	pf_dev->num_sensor_repos = 0;
}

int discover_sensors(struct pf_dev_struct *pf_dev, int *empty_sdr_count)
{
	int i = 0;
	int ret = 0;

	if (!pf_dev || !empty_sdr_count)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);

	pf_dev->sensor_repos =
		devm_kzalloc(pf_dev->dev,
			     SMI_REPO_CNT * sizeof(struct smi_repo),
			     GFP_KERNEL);

	if (!pf_dev->sensor_repos) {
		mutex_unlock(&pf_dev->sensor_lock);
		return -ENOMEM;
	}

	pf_dev->num_sensor_repos = SMI_REPO_CNT;

	for (i = 0; i < pf_dev->num_sensor_repos; i++) {
		const struct smi_repo_desc *desc = smi_repo_by_index(i);

		ret = discover_one_repo(pf_dev, desc, &pf_dev->sensor_repos[i],
					empty_sdr_count);
		if (ret)
			break;
	}

	if (ret)
		delete_sensors_locked(pf_dev);

	mutex_unlock(&pf_dev->sensor_lock);
	return ret;
}

#define SENSOR_SERVICE_READY_MAX_ATTEMPTS (10)
#define SENSOR_SERVICE_READY_DELAY_MS (1000)

int wait_sensor_service_ready(struct pf_dev_struct *pf_dev)
{
	struct smc_control_ctx *smc_ctx = NULL;
	unsigned long t0 = 0;
	int attempt = 0;
	int ret = -ENODEV;

	if (!pf_dev || !pf_dev->smc_ctx)
		return -EINVAL;

	smc_ctx = pf_dev->smc_ctx;

	t0 = jiffies;
	for (attempt = 1; attempt <= SENSOR_SERVICE_READY_MAX_ATTEMPTS;
	     attempt++) {
		struct smi_repo probe = { 0 };

		mutex_lock(&pf_dev->sensor_lock);
		ret = smi_smc_repo_read(smc_ctx, smi_repo_by_index(0), &probe);
		mutex_unlock(&pf_dev->sensor_lock);
		smi_repo_free_payload(pf_dev->dev, &probe);
		if (ret == -ENOMSG || ret == -EPROTO)
			ret = 0;
		if (!ret)
			break;

		if (smi_cmd_aborted(ret)) {
			SMI_DBG(smc_ctx, "Sensor service probe aborted (%d)",
				ret);
			break;
		}

		if (smi_smc_stopping(smc_ctx))
			return -ECANCELED;
		if (attempt < SENSOR_SERVICE_READY_MAX_ATTEMPTS)
			msleep(SENSOR_SERVICE_READY_DELAY_MS);
	}

	if (ret && !smi_cmd_aborted(ret))
		SMI_WARN(
			smc_ctx,
			"SMC sensor service not ready after %d attempts (%u ms); proceeding with degraded discovery",
			SENSOR_SERVICE_READY_MAX_ATTEMPTS,
			jiffies_to_msecs(jiffies - t0));
	else if (!ret && attempt > 1)
		SMI_INFO(smc_ctx,
			 "SMC sensor service ready after %d attempts (%u ms)",
			 attempt, jiffies_to_msecs(jiffies - t0));

	return ret;
}

void delete_sensors(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev)
		return;

	mutex_lock(&pf_dev->sensor_lock);
	delete_sensors_locked(pf_dev);
	mutex_unlock(&pf_dev->sensor_lock);
}

static struct smi_repo *find_repo(struct pf_dev_struct *pf_dev, uint8_t rid)
{
	int i;

	if (!pf_dev->sensor_repos)
		return NULL;

	for (i = 0; i < pf_dev->num_sensor_repos; i++)
		if (pf_dev->sensor_repos[i].rid == rid)
			return &pf_dev->sensor_repos[i];

	return NULL;
}

static struct smi_sensor *find_record(struct pf_dev_struct *pf_dev, uint8_t rid,
				      int sid)
{
	struct smi_repo *repo = find_repo(pf_dev, rid);
	struct smi_sensor *recs = smi_repo_records(repo);
	int i;

	if (!recs)
		return NULL;

	for (i = 0; i < repo->num_records; i++)
		if (recs[i].id - 1 == sid)
			return &recs[i];

	return NULL;
}

static struct smi_sensor *find_record_kind(struct pf_dev_struct *pf_dev,
					   uint8_t rid, uint8_t kind)
{
	struct smi_repo *repo = find_repo(pf_dev, rid);
	struct smi_sensor *recs = smi_repo_records(repo);
	int i;

	if (!recs)
		return NULL;

	for (i = 0; i < repo->num_records; i++)
		if (recs[i].kind == kind)
			return &recs[i];

	return NULL;
}

static int read_sensors(struct pf_dev_struct *pf_dev, uint8_t rid, bool *fresh)
{
	unsigned long stamp = 0;
	unsigned long delta = 0;
	uint16_t refresh_ms = 0;
	struct smi_repo *repo = NULL;
	int ret;

	if (!pf_dev)
		return -EINVAL;

	ret = smi_pf_dev_refusal(pf_dev);
	if (ret)
		return ret;
	if (!pf_dev->smc_ctx)
		return -ENODEV;

	repo = find_repo(pf_dev, rid);

	if (!repo)
		return -EINVAL;

	stamp = jiffies;
	delta = (long)stamp - (long)repo->last_update;
	refresh_ms = READ_ONCE(pf_dev->sensor_refresh);

	if (!repo->have_values || (refresh_ms == 0) ||
	    ((delta * 1000 / HZ) > refresh_ms)) {
		if (fresh)
			*fresh = true;
		return smi_smc_repo_refresh(pf_dev->smc_ctx,
					    pf_dev->sensor_repos,
					    pf_dev->num_sensor_repos,
					    repo - pf_dev->sensor_repos);
	}

	if (fresh)
		*fresh = false;

	return 0;
}

int read_sensor_fresh(struct pf_dev_struct *pf_dev, uint8_t rid, int sid,
		      struct smi_sensor *out, bool *fresh)
{
	int ret;

	if (!pf_dev || !out)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	ret = read_sensors(pf_dev, rid, fresh);
	if (!ret) {
		const struct smi_sensor *rec = find_record(pf_dev, rid, sid);

		if (rec)
			*out = *rec;
		else
			ret = -ENOENT;
	}
	mutex_unlock(&pf_dev->sensor_lock);

	return ret;
}

int smi_card_fact(struct pf_dev_struct *pf_dev, enum smi_card_item item,
		  s64 *value)
{
	struct smi_pub_card st;
	struct smi_sensor rec;
	int ret;

	if (!pf_dev || !value)
		return -EINVAL;
	ret = smi_pf_dev_refusal(pf_dev);
	if (ret)
		return ret;
	if (!smi_pf_dev_v2(pf_dev)) {
		ret = read_sensor_fresh(pf_dev, SMI_REPO_CARD, item - 1, &rec,
					NULL);
		if (ret)
			return ret;
		*value = rec.value;
		return (SMI_SENSOR_STATUS_VALID == rec.status) ? 0 : -ENODATA;
	}

	switch (item) {
	case SMI_CARD_ITEM_BOOT_REASON:
		if (!pf_dev->facts.boot_id)
			return -ENODATA;
		*value = pf_dev->facts.boot_reason;
		return 0;
	case SMI_CARD_ITEM_BOOT_SOURCE:
	case SMI_CARD_ITEM_HEALTH:
		ret = smi_pub_card_read(pf_dev, &st);
		if (ret)
			return ret;
		if (item == SMI_CARD_ITEM_BOOT_SOURCE) {
			*value = st.boot_source;
			return 0;
		}
		if (st.health == SMI_HEALTH_UNKNOWN)
			return -ENODATA;
		*value = st.health;
		return 0;
	default:
		return -EINVAL;
	}
}

static int refresh_sensors(struct pf_dev_struct *pf_dev, uint8_t rid,
			   bool *fresh)
{
	int ret;

	if (!pf_dev)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	ret = read_sensors(pf_dev, rid, fresh);
	mutex_unlock(&pf_dev->sensor_lock);

	return ret;
}

int read_thermal_sensors(struct pf_dev_struct *pf_dev, bool *fresh)
{
	return refresh_sensors(pf_dev, SMI_REPO_TEMP, fresh);
}

int read_qsfp_sensor(struct pf_dev_struct *pf_dev, int channel, long *val,
		     uint8_t *status, bool *fresh, uint8_t *num_links)
{
	struct smi_repo *repo = NULL;
	struct smi_sensor *rec = NULL;
	int ret = 0;

	if (!pf_dev || !val || (channel < 0))
		return -EINVAL;
	if (smi_pf_dev_v2(pf_dev))
		return smi_port_link_record(pf_dev, channel, val, status, fresh,
					    num_links);

	mutex_lock(&pf_dev->sensor_lock);

	repo = find_repo(pf_dev, SMI_REPO_QSFP);
	if (!repo || !repo->num_records) {
		ret = -ENODATA;
		goto out;
	}

	ret = read_sensors(pf_dev, SMI_REPO_QSFP, fresh);
	if (ret)
		goto out;

	rec = find_record(pf_dev, SMI_REPO_QSFP, channel);
	if (!rec) {
		ret = -EINVAL;
		goto out;
	}

	*val = (long)rec->value;
	if (status)
		*status = rec->status;
	if (num_links)
		*num_links = repo->num_records;

out:
	mutex_unlock(&pf_dev->sensor_lock);
	return ret;
}

int read_sensor_record(struct pf_dev_struct *pf_dev, uint8_t rid, int sid,
		       struct smi_sensor *out)
{
	struct smi_sensor *rec;
	int ret = 0;

	if (!pf_dev || !out)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	rec = find_record(pf_dev, rid, sid);
	if (rec)
		*out = *rec;
	else
		ret = -ENOENT;
	mutex_unlock(&pf_dev->sensor_lock);

	return ret;
}

int read_sensor_kind(struct pf_dev_struct *pf_dev, uint8_t rid, uint8_t kind,
		     struct smi_sensor *out)
{
	struct smi_sensor *rec;
	int ret = 0;

	if (!pf_dev || !out)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	rec = find_record_kind(pf_dev, rid, kind);
	if (rec)
		*out = *rec;
	else
		ret = -ENOENT;
	mutex_unlock(&pf_dev->sensor_lock);

	return ret;
}

int read_sensor_record_at(struct pf_dev_struct *pf_dev, uint8_t rid, int index,
			  struct smi_sensor *out)
{
	struct smi_repo *repo;
	int ret = 0;

	if (!pf_dev || !out || (index < 0))
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	repo = find_repo(pf_dev, rid);
	if (smi_repo_records(repo) && (index < repo->num_records))
		*out = smi_repo_records(repo)[index];
	else
		ret = -ENODATA;
	mutex_unlock(&pf_dev->sensor_lock);

	return ret;
}

int read_sensor_repos(struct pf_dev_struct *pf_dev,
		      struct smi_repo_summary *out, int max)
{
	int i, n = 0;

	if (!pf_dev || !out || (max < 0))
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);
	if (pf_dev->sensor_repos) {
		for (i = 0; (i < pf_dev->num_sensor_repos) && (n < max); i++) {
			const struct smi_repo *repo = &pf_dev->sensor_repos[i];

			out[n].rid = repo->rid;
			out[n].num_records = repo->num_records;
			out[n].state = repo->state;
			out[n].last_error = repo->last_error;
			n++;
		}
	}
	mutex_unlock(&pf_dev->sensor_lock);

	return n;
}

int read_board_info(struct pf_dev_struct *pf_dev, struct smi_board *bd_info)
{
	struct smi_repo *repo = NULL;
	int ret = 0;

	if (!pf_dev || !bd_info)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);

	repo = find_repo(pf_dev, SMI_REPO_BOARD_INFO);

	if (!repo)
		ret = -EINVAL;
	else if (!repo->num_records || !repo->board)
		ret = -ENODATA;
	else
		*bd_info = *repo->board;

	mutex_unlock(&pf_dev->sensor_lock);
	return ret;
}

int smi_pf_dev_board_info(struct pf_dev_struct *pf_dev,
			  enum smi_board_info type, u8 *buf, size_t len)
{
	struct smi_repo *repo = NULL;
	struct smi_board_entry *field = NULL;
	int ret = 0;

	if (!smi_pf_dev_ready(pf_dev))
		return -ENODEV;

	mutex_lock(&pf_dev->sensor_lock);

	repo = find_repo(pf_dev, SMI_REPO_BOARD_INFO);

	if (!repo || !repo->board) {
		ret = -ENODATA;
		goto out;
	}

	switch (type) {
	case SMI_BOARD_INFO_MAC_ADDR:
		field = &repo->board->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR];
		break;
	case SMI_BOARD_INFO_SERIAL_NUMBER:
		field = &repo->board->f[SMI_BOARD_FIELD_BOARD_SERIAL];
		break;
	default:
		ret = -EINVAL;
		goto out;
	}

	if (field->len > len) {
		ret = -EINVAL;
	} else {
		memcpy(buf, field->bytes, field->len);
		ret = field->len;
	}

out:
	mutex_unlock(&pf_dev->sensor_lock);
	return ret;
}

int smi_scale_pow10(s64 val, int from, int to, s64 *out)
{
	int shift = from - to;

	for (; shift < 0; shift++)
		val = div_s64(val, 10);

	for (; shift > 0; shift--) {
		if ((val > (S64_MAX / 10)) || (val < (S64_MIN / 10)))
			return -E2BIG;
		val *= 10;
	}

	*out = val;
	return 0;
}

static int find_sensor_record(struct pf_dev_struct *pf_dev,
			      enum smi_sensor_type type,
			      struct smi_sensor **out_rec)
{
	struct smi_sensor *recs;
	struct smi_repo *repo;
	struct smi_sensor *rec;
	uint8_t rid;
	uint8_t kind = SMI_SENSOR_KIND_NONE;

	if (!smi_pf_dev_ready(pf_dev))
		return -ENODEV;
	if (!pf_dev->sensor_repos || pf_dev->num_sensor_repos == 0)
		return -ENODATA;

	switch (type) {
	case SMI_SENSOR_POWER:
		rid = SMI_REPO_TOTAL_POWER;
		break;
	case SMI_SENSOR_TEMP:
		rid = SMI_REPO_TEMP;
		break;
	case SMI_SENSOR_TEMP_BOARD:
		rid = SMI_REPO_TEMP;
		kind = SMI_SENSOR_KIND_BOARD;
		break;
	case SMI_SENSOR_TEMP_FPGA:
		rid = SMI_REPO_TEMP;
		kind = SMI_SENSOR_KIND_FPGA;
		break;
	case SMI_SENSOR_TEMP_ETHERNET:
		rid = SMI_REPO_TEMP;
		kind = SMI_SENSOR_KIND_ETHERNET;
		break;
	default:
		return -EINVAL;
	}

	read_sensors(pf_dev, rid, NULL);

	repo = find_repo(pf_dev, rid);
	recs = smi_repo_records(repo);
	if (!recs || !repo->num_records)
		return -ENODATA;

	rec = kind ? find_record_kind(pf_dev, rid, kind) : &recs[0];
	if (!rec)
		return -ENODATA;

	*out_rec = rec;
	return 0;
}

static int scale_sensor_value(enum smi_sensor_type type, int8_t unit_exp,
			      s64 raw, s64 *out)
{
	return smi_scale_pow10(raw, unit_exp,
			       (type == SMI_SENSOR_POWER) ? -6 : 0, out);
}

int smi_pf_dev_sensor(struct pf_dev_struct *pf_dev, enum smi_sensor_type type,
		      struct smi_sensor_report *out)
{
	struct smi_sensor *rec = NULL;
	int ret, i;

	static const struct {
		enum smi_sensor_threshold threshold;
		enum smi_thr slot;
	} threshold_map[] = {
		{ SMI_SENSOR_THRESHOLD_LOWER_FATAL, SMI_THR_LOWER_FATAL },
		{ SMI_SENSOR_THRESHOLD_LOWER_CRIT, SMI_THR_LOWER_CRIT },
		{ SMI_SENSOR_THRESHOLD_LOWER_WARN, SMI_THR_LOWER_WARN },
		{ SMI_SENSOR_THRESHOLD_UPPER_WARN, SMI_THR_UPPER_WARN },
		{ SMI_SENSOR_THRESHOLD_UPPER_CRIT, SMI_THR_UPPER_CRIT },
		{ SMI_SENSOR_THRESHOLD_UPPER_FATAL, SMI_THR_UPPER_FATAL },
	};

	if (!pf_dev || !out)
		return -EINVAL;

	mutex_lock(&pf_dev->sensor_lock);

	ret = find_sensor_record(pf_dev, type, &rec);
	if (ret) {
		mutex_unlock(&pf_dev->sensor_lock);
		return ret;
	}

	memset(out, 0, sizeof(*out));

	ret = scale_sensor_value(type, rec->unit_exp, rec->value, &out->value);
	out->min = 0;
	out->max = out->value;
	out->avg = out->value;
	if (!ret && (rec->mask & SMI_SENS_MASK_PEAK))
		ret = scale_sensor_value(type, rec->unit_exp, rec->max,
					 &out->max);
	if (!ret && (rec->mask & SMI_SENS_MASK_AVG))
		ret = scale_sensor_value(type, rec->unit_exp, rec->avg,
					 &out->avg);
	if (ret) {
		mutex_unlock(&pf_dev->sensor_lock);
		return ret;
	}
	out->status = rec->status;
	out->fields_valid = SMI_SENSOR_HAS_VALUE | SMI_SENSOR_HAS_MIN |
			    SMI_SENSOR_HAS_MAX | SMI_SENSOR_HAS_AVG;

	for (i = 0; i < (int)ARRAY_SIZE(threshold_map); i++) {
		const enum smi_sensor_threshold threshold =
			threshold_map[i].threshold;

		if (!(rec->mask & BIT(threshold_map[i].slot)))
			continue;

		ret = scale_sensor_value(type, rec->unit_exp,
					 rec->thr[threshold_map[i].slot],
					 &out->thresholds[threshold]);
		if (ret) {
			mutex_unlock(&pf_dev->sensor_lock);
			return ret;
		}
		out->thresholds_valid |= BIT(threshold);
	}

	mutex_unlock(&pf_dev->sensor_lock);
	return 0;
}

static void decode_qsfp_status(u32 raw, struct smi_qsfp_status *status)
{
	*status = (struct smi_qsfp_status){ .raw = raw };
	if (!smi_qsfp_link_known(raw))
		return;

	status->speed_gbps = raw >> SMI_QSFP_LINK_SPEED_SHIFT;
	status->link_up = smi_qsfp_link_up(raw);
	status->cable_present = !!(raw & SMI_QSFP_LINK_CABLE);
	status->cage = raw & SMI_QSFP_LINK_CAGE_MASK;
}

int smi_pf_dev_qsfp(struct pf_dev_struct *pf_dev, u8 link,
		    struct smi_qsfp_status *status, u8 *num_links)
{
	long val = 0;
	int ret;

	if (!smi_pf_dev_ready(pf_dev))
		return -ENODEV;

	ret = read_qsfp_sensor(pf_dev, link, &val, NULL, NULL, num_links);
	if (ret)
		return ret;

	decode_qsfp_status((u32)val, status);
	return 0;
}

int mango_mgmt_smi_get_board_info(const char *hw_addr, enum smi_board_info type,
				  u8 *buf, size_t len)
{
	struct pf_dev_struct *pf_dev;
	int ret;

	if (!hw_addr || !buf)
		return -EINVAL;
	if (type == SMI_BOARD_INFO_MAC_ADDR && len < 6)
		return -EINVAL;

	pf_dev = smi_pf_dev_of_addr(hw_addr);
	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_board_info(pf_dev, type, buf, len);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_get_sensor_info(const char *hw_addr,
				   enum smi_sensor_type type,
				   struct smi_sensor_report *out)
{
	struct pf_dev_struct *pf_dev;
	int ret;

	if (!hw_addr || !out)
		return -EINVAL;

	pf_dev = smi_pf_dev_of_addr(hw_addr);
	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_sensor(pf_dev, type, out);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_get_fw_version(const char *hw_addr, char *buf, size_t len)
{
	struct pf_dev_struct *pf_dev;
	int ret;

	if (!hw_addr || !buf || !len)
		return -EINVAL;

	pf_dev = smi_pf_dev_of_addr(hw_addr);
	if (!pf_dev)
		return -ENODEV;

	if (!pf_dev->facts.present) {
		put_pf_dev_entry(pf_dev);
		return -ENODEV;
	}

	ret = snprintf(buf, len, SMI_FW_VERSION_FMT,
		       SMI_FW_VERSION_ARGS(&pf_dev->facts.version));
	put_pf_dev_entry(pf_dev);

	return (size_t)ret >= len ? -ENOSPC : 0;
}
