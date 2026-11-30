// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/hwmon-sysfs.h>
#include <linux/hwmon.h>
#include <linux/sysfs.h>
#include <linux/types.h>

#include "contract/smi/smi_abi.h"
#include "core/smi_sensor.h"

#include "legacy.h"
#include "legacy_hwmon.h"
#include "smi_frontend.h"
#include "smi_hwmon.h"
#include "smi_top.h"

#define SMI_HWMON_NAME "mango"

#define SMI_HWMON_ATTR_NAME_MAX (24)

#define READ_ONLY (0444)
#define READ_WRITE (0644)

enum smi_hwmon_repo {
	SMI_HWMON_REPO_INVALID = -1,
	SMI_HWMON_REPO_TEMP = SMI_REPO_TEMP,
	SMI_HWMON_REPO_CURRENT = SMI_REPO_CURRENT,
	SMI_HWMON_REPO_VOLTAGE = SMI_REPO_VOLTAGE,
	SMI_HWMON_REPO_POWER = SMI_REPO_TOTAL_POWER,
};

const char *smi_legacy_status_name(int status)
{
	switch (status) {
	case SMI_SENSOR_STATUS_NOT_PRESENT:
		return "Sensor Not Present";
	case SMI_SENSOR_STATUS_VALID:
		return "Sensor Present and Valid";
	case SMI_SENSOR_STATUS_NO_DATA:
		return "Data Not Available";
	case SMI_SENSOR_LEGACY_NA:
		return "Not Applicable or Default Value";
	default:
		return "";
	}
}

static enum smi_hwmon_repo smi_hwmon_sensor_type(enum hwmon_sensor_types type)
{
	enum smi_hwmon_repo ret = SMI_HWMON_REPO_INVALID;

	switch (type) {
	case hwmon_temp:
		ret = SMI_HWMON_REPO_TEMP;
		break;
	case hwmon_in:
		ret = SMI_HWMON_REPO_VOLTAGE;
		break;
	case hwmon_curr:
		ret = SMI_HWMON_REPO_CURRENT;
		break;
	case hwmon_power:
		ret = SMI_HWMON_REPO_POWER;
		break;
	default:
		break;
	}

	return ret;
}

static umode_t mango_sensor_visible(struct pf_dev_struct *pf_dev, int sid,
				    enum smi_hwmon_repo type,
				    enum smi_sensor_attribute attr);

static umode_t mango_hwmon_is_visible(const void *data,
				      enum hwmon_sensor_types type, u32 attr,
				      int channel);
static int mango_hwmon_read(struct device *dev, enum hwmon_sensor_types type,
			    u32 attr, int channel, long *val);
static int mango_hwmon_write(struct device *dev, enum hwmon_sensor_types type,
			     u32 attr, int channel, long val);

static int mango_hwmon_read_string(struct device *dev,
				   enum hwmon_sensor_types type, u32 attr,
				   int channel, const char **str);

static ssize_t sensor_status_show(struct device *dev,
				  struct device_attribute *da, char *buf);
static ssize_t temp_average_show(struct device *dev,
				 struct device_attribute *da, char *buf);

static const struct hwmon_ops mango_hwmon_ops = {
	.is_visible = mango_hwmon_is_visible,
	.read = mango_hwmon_read,
	.read_string = mango_hwmon_read_string,
	.write = mango_hwmon_write,
};

static const u32 mango_chip_config[] = { HWMON_C_UPDATE_INTERVAL, 0 };

static const struct hwmon_channel_info mango_chip = {
	.type = hwmon_chip,
	.config = mango_chip_config,
};

struct v1_attr_row {
	u32 attr;
	enum smi_sensor_attribute smi;
};

struct v1_gen_attr {
	const char *fmt;
	ssize_t (*show)(struct device *, struct device_attribute *, char *);
};

static const struct v1_attr_row v1_rows_temp[] = {
	{ hwmon_temp_input, SENSOR_ATTR_INSTANT },
	{ hwmon_temp_label, SENSOR_ATTR_INVALID },
	{ hwmon_temp_highest, SENSOR_ATTR_MAX },
	{ hwmon_temp_max, SENSOR_ATTR_WARN },
	{ hwmon_temp_max_alarm, SENSOR_ATTR_WARN_A },
	{ hwmon_temp_lcrit, SENSOR_ATTR_CRIT },
	{ hwmon_temp_lcrit_alarm, SENSOR_ATTR_CRIT_A },
	{ hwmon_temp_crit, SENSOR_ATTR_FATAL },
	{ hwmon_temp_crit_alarm, SENSOR_ATTR_FATAL_A },
};

static const struct v1_attr_row v1_rows_in[] = {
	{ hwmon_in_input, SENSOR_ATTR_INSTANT },
	{ hwmon_in_label, SENSOR_ATTR_INVALID },
	{ hwmon_in_highest, SENSOR_ATTR_MAX },
	{ hwmon_in_average, SENSOR_ATTR_AVERAGE },
	{ hwmon_in_max, SENSOR_ATTR_WARN },
	{ hwmon_in_max_alarm, SENSOR_ATTR_WARN_A },
	{ hwmon_in_lcrit, SENSOR_ATTR_CRIT },
	{ hwmon_in_lcrit_alarm, SENSOR_ATTR_CRIT_A },
	{ hwmon_in_crit, SENSOR_ATTR_FATAL },
	{ hwmon_in_crit_alarm, SENSOR_ATTR_FATAL_A },
};

static const struct v1_attr_row v1_rows_curr[] = {
	{ hwmon_curr_input, SENSOR_ATTR_INSTANT },
	{ hwmon_curr_label, SENSOR_ATTR_INVALID },
	{ hwmon_curr_highest, SENSOR_ATTR_MAX },
	{ hwmon_curr_average, SENSOR_ATTR_AVERAGE },
	{ hwmon_curr_max, SENSOR_ATTR_WARN },
	{ hwmon_curr_max_alarm, SENSOR_ATTR_WARN_A },
	{ hwmon_curr_lcrit, SENSOR_ATTR_CRIT },
	{ hwmon_curr_lcrit_alarm, SENSOR_ATTR_CRIT_A },
	{ hwmon_curr_crit, SENSOR_ATTR_FATAL },
	{ hwmon_curr_crit_alarm, SENSOR_ATTR_FATAL_A },
};

static const struct v1_attr_row v1_rows_power[] = {
	{ hwmon_power_input, SENSOR_ATTR_INSTANT },
	{ hwmon_power_label, SENSOR_ATTR_INVALID },
	{ hwmon_power_input_highest, SENSOR_ATTR_MAX },
	{ hwmon_power_average, SENSOR_ATTR_AVERAGE },
	{ hwmon_power_max, SENSOR_ATTR_WARN },
	{ hwmon_power_max_alarm, SENSOR_ATTR_WARN_A },
	{ hwmon_power_lcrit, SENSOR_ATTR_CRIT },
	{ hwmon_power_lcrit_alarm, SENSOR_ATTR_CRIT_A },
	{ hwmon_power_crit, SENSOR_ATTR_FATAL },
	{ hwmon_power_crit_alarm, SENSOR_ATTR_FATAL_A },
};

struct mango_hwmon_type {
	enum smi_hwmon_repo smi;
	enum hwmon_sensor_types hwmon;
	const struct v1_attr_row *rows;
	size_t nrow;
	u8 base;
	struct v1_gen_attr gen[2];
};

static const struct mango_hwmon_type mango_hwmon_types[] = {
	{ SMI_HWMON_REPO_TEMP,
	  hwmon_temp,
	  v1_rows_temp,
	  ARRAY_SIZE(v1_rows_temp),
	  1,
	  { { "temp%u_status", sensor_status_show },
	    { "temp%u_average", temp_average_show } } },
	{ SMI_HWMON_REPO_VOLTAGE,
	  hwmon_in,
	  v1_rows_in,
	  ARRAY_SIZE(v1_rows_in),
	  0,
	  { { "in%u_status", sensor_status_show } } },
	{ SMI_HWMON_REPO_CURRENT,
	  hwmon_curr,
	  v1_rows_curr,
	  ARRAY_SIZE(v1_rows_curr),
	  1,
	  { { "curr%u_status", sensor_status_show } } },
	{ SMI_HWMON_REPO_POWER,
	  hwmon_power,
	  v1_rows_power,
	  ARRAY_SIZE(v1_rows_power),
	  1,
	  { { "power%u_status", sensor_status_show } } },
};

struct mango_hwmon_priv {
	struct pf_dev_struct *pf_dev;
	const char **label[ARRAY_SIZE(mango_hwmon_types)];
	u8 max_id[ARRAY_SIZE(mango_hwmon_types)];
};

static struct pf_dev_struct *hwmon_pf_dev(struct device *dev)
{
	const struct mango_hwmon_priv *priv = dev ? dev_get_drvdata(dev) : NULL;

	return priv ? priv->pf_dev : NULL;
}

static int hwmon_type_index(enum hwmon_sensor_types type)
{
	size_t t;

	for (t = 0; t < ARRAY_SIZE(mango_hwmon_types); t++)
		if (mango_hwmon_types[t].hwmon == type)
			return (int)t;

	return -1;
}

static u32 v1_config_of(const struct mango_hwmon_type *row)
{
	u32 cfg = 0;
	size_t i;

	for (i = 0; i < row->nrow; i++)
		cfg |= BIT(row->rows[i].attr);

	return cfg;
}

static enum smi_sensor_attribute v1_attr_of(enum hwmon_sensor_types type,
					    u32 attr)
{
	const int t = hwmon_type_index(type);
	size_t i;

	if (t < 0)
		return SENSOR_ATTR_INVALID;

	for (i = 0; i < mango_hwmon_types[t].nrow; i++)
		if (mango_hwmon_types[t].rows[i].attr == attr)
			return mango_hwmon_types[t].rows[i].smi;

	return SENSOR_ATTR_INVALID;
}

static umode_t mango_sensor_visible(struct pf_dev_struct *pf_dev, int sid,
				    enum smi_hwmon_repo type,
				    enum smi_sensor_attribute attr)
{
	struct smi_sensor rec = { 0 };
	enum smi_thr slot;

	if (read_sensor_record(pf_dev, (uint8_t)type, sid, &rec))
		return 0;

	if (smi_hwmon_thr_slot(attr, &slot))
		return READ_ONLY;

	return (rec.mask & BIT(slot)) ? READ_ONLY : 0;
}

static umode_t mango_hwmon_is_visible(const void *data,
				      enum hwmon_sensor_types type, u32 attr,
				      int channel)
{
	const struct mango_hwmon_priv *priv = data;

	if (!priv)
		return 0;

	if (type == hwmon_chip) {
		switch (attr) {
		case hwmon_chip_update_interval:
			return READ_WRITE;

		default:
			return 0;
		}
	}

	return mango_sensor_visible(priv->pf_dev, channel,
				    smi_hwmon_sensor_type(type),
				    v1_attr_of(type, attr));
}

static int mango_hwmon_write(struct device *dev, enum hwmon_sensor_types type,
			     u32 attr, int channel, long val)
{
	int ret = 0;
	struct pf_dev_struct *pf_dev = NULL;

	if (!dev)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	if (type == hwmon_chip) {
		switch (attr) {
		case hwmon_chip_update_interval:
			ret = smi_hwmon_set_interval(pf_dev,
						     (val < 0) ? 0 : val);
			break;

		default:
			ret = -EINVAL;
			break;
		}
	}

	put_pf_dev_entry(pf_dev);
	return ret;
}

static int smi_hwmon_read_val(struct pf_dev_struct *pf_dev,
			      enum hwmon_sensor_types type, uint8_t rid,
			      int sid, enum smi_sensor_attribute smi_attr,
			      long *val, const char **status, bool *fresh)
{
	int ret = 0;
	s64 value = 0;
	long mapped_value = 0;
	struct smi_sensor rec = { 0 };

	if (!pf_dev || !val)
		return -EINVAL;

	if (type == hwmon_chip) {
		*val = READ_ONCE(pf_dev->sensor_refresh);
		return 0;
	}

	if (!smi_pf_dev_ready(pf_dev))
		return -ENODEV;

	ret = smi_hwmon_attr_info(smi_attr).live
		      ? read_sensor_fresh(pf_dev, rid, sid, &rec, fresh)
		      : read_sensor_record(pf_dev, rid, sid, &rec);
	if (ret)
		return ret;

	switch (smi_attr) {
	case SENSOR_ATTR_WARN_A:
	case SENSOR_ATTR_CRIT_A:
	case SENSOR_ATTR_FATAL_A: {
		s64 limit = 0;

		ret = smi_hwmon_attr_value(&rec, smi_attr, &limit);
		if (ret)
			return ret;

		ret = smi_hwmon_attr_value(&rec, SENSOR_ATTR_INSTANT, &value);
		if (ret)
			return ret;

		*val = (value >= limit);
	} break;

	default: {
		ret = smi_hwmon_attr_value(&rec, smi_attr, &value);
		if (ret)
			return ret;

		if (smi_attr == SENSOR_ATTR_STATUS) {
			*val = value;
		} else {
			ret = smi_hwmon_scale(type, rec.unit_exp, value,
					      &mapped_value);
			if (!ret)
				*val = mapped_value;
		}

		if (status) {
			s64 s = 0;

			smi_hwmon_attr_value(&rec, SENSOR_ATTR_STATUS, &s);
			*status = smi_legacy_status_name((int)s);
		}
	} break;
	}

	return ret;
}

int read_sensor_val(struct pf_dev_struct *pf_dev, enum hwmon_sensor_types type,
		    enum smi_sensor_attribute smi_attr, int channel, long *val,
		    const char **status, bool *fresh)
{
	uint8_t rid = 0, id = 0;
	int ret;

	if (!pf_dev)
		return -EINVAL;

	if (type == hwmon_chip)
		return smi_hwmon_read_val(pf_dev, type, rid, channel, smi_attr,
					  val, status, fresh);

	if (!smi_pf_dev_ready(pf_dev))
		return -ENODEV;

	ret = smi_frontend_chan_resolve(pf_dev, type, channel, &rid, &id);
	if (ret)
		return ret;

	return smi_hwmon_read_val(pf_dev, type, rid, id - 1, smi_attr, val,
				  status, fresh);
}

static int mango_hwmon_read(struct device *dev, enum hwmon_sensor_types type,
			    u32 attr, int channel, long *val)
{
	int ret = 0;
	struct pf_dev_struct *pf_dev = NULL;

	if (!dev || !val)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	ret = read_sensor_val(pf_dev, type, v1_attr_of(type, attr), channel,
			      val, NULL, NULL);

	put_pf_dev_entry(pf_dev);
	return ret;
}

static umode_t is_visible_extra(struct kobject *kobj, struct attribute *attr,
				int n)
{
	struct device *dev = NULL;
	struct pf_dev_struct *pf_dev = NULL;
	struct device_attribute *da = NULL;
	struct sensor_device_attribute_2 *sensor_da = NULL;
	enum smi_hwmon_repo sensor_type = SMI_HWMON_REPO_INVALID;

	if (!kobj || !attr)
		return 0;

	dev = container_of(kobj, struct device, kobj);
	pf_dev = hwmon_pf_dev(dev);
	da = container_of(attr, struct device_attribute, attr);
	sensor_da = to_sensor_dev_attr_2(da);
	sensor_type = (enum smi_hwmon_repo)sensor_da->nr;

	return mango_sensor_visible(pf_dev, sensor_da->index, sensor_type,
				    SENSOR_ATTR_INVALID);
}

static ssize_t temp_average_show(struct device *dev,
				 struct device_attribute *da, char *buf)
{
	int ret = 0;
	struct sensor_device_attribute_2 *sensor_da = NULL;
	struct smi_sensor rec = { 0 };
	s64 value = 0;
	long mapped_value = 0;

	if (!dev || !da || !buf)
		return 0;

	sensor_da = to_sensor_dev_attr_2(da);

	if (read_sensor_record(hwmon_pf_dev(dev), (uint8_t)sensor_da->nr,
			       sensor_da->index, &rec))
		return 0;

	ret = smi_hwmon_attr_value(&rec, SENSOR_ATTR_AVERAGE, &value);
	if (ret)
		return 0;

	if (!smi_hwmon_scale(hwmon_temp, rec.unit_exp, value, &mapped_value))
		return sysfs_emit(buf, "%ld\n", mapped_value);

	return 0;
}

static ssize_t sensor_status_show(struct device *dev,
				  struct device_attribute *da, char *buf)
{
	struct sensor_device_attribute_2 *sensor_da = NULL;
	struct smi_sensor rec = { 0 };
	s64 status = 0;

	if (!dev || !da || !buf)
		return 0;

	sensor_da = to_sensor_dev_attr_2(da);

	if (!read_sensor_record(hwmon_pf_dev(dev), (uint8_t)sensor_da->nr,
				sensor_da->index, &rec))
		smi_hwmon_attr_value(&rec, SENSOR_ATTR_STATUS, &status);

	return sysfs_emit(buf, "%s\n", smi_legacy_status_name((int)status));
}

static int mango_hwmon_read_string(struct device *dev,
				   enum hwmon_sensor_types type, u32 attr,
				   int channel, const char **str)
{
	const struct mango_hwmon_priv *priv = dev ? dev_get_drvdata(dev) : NULL;
	int t = hwmon_type_index(type);

	if (!priv || (t < 0) || (channel < 0) || (channel >= priv->max_id[t]))
		return -EOPNOTSUPP;
	if (!priv->label[t][channel])
		return -ENODATA;

	*str = priv->label[t][channel];
	return 0;
}

static void v1_census(struct pf_dev_struct *pf_dev, const uint8_t *rids,
		      u8 *max_id, size_t n)
{
	struct smi_sensor rec;
	size_t t;
	int r;

	for (t = 0; t < n; t++) {
		r = 0;
		while (!read_sensor_record_at(pf_dev, rids[t], r++, &rec))
			max_id[t] = max(max_id[t], rec.id);
	}
}

static struct hwmon_channel_info *
hwmon_type_info(struct device *dev, const struct mango_hwmon_type *row,
		u8 max_id)
{
	struct hwmon_channel_info *info;
	u32 *config;
	u8 i;

	config = devm_kcalloc(dev, (size_t)max_id + 1, sizeof(*config),
			      GFP_KERNEL);
	info = devm_kzalloc(dev, sizeof(*info), GFP_KERNEL);
	if (!config || !info)
		return NULL;

	for (i = 0; i < max_id; i++)
		config[i] = v1_config_of(row);

	info->type = row->hwmon;
	info->config = config;
	return info;
}

static const char **hwmon_type_labels(struct device *dev,
				      struct pf_dev_struct *pf_dev,
				      const struct mango_hwmon_type *row,
				      u8 max_id)
{
	const char **out = devm_kcalloc(dev, max_id, sizeof(*out), GFP_KERNEL);
	char *name;
	u8 i;

	if (!out)
		return NULL;

	for (i = 0; i < max_id; i++) {
		struct smi_sensor rec = { 0 };

		if (read_sensor_record(pf_dev, (uint8_t)row->smi, i, &rec))
			continue;
		name = devm_kzalloc(dev, sizeof(rec.name), GFP_KERNEL);
		if (!name)
			return NULL;
		strscpy(name, rec.name, sizeof(rec.name));
		out[i] = name;
	}

	return out;
}

static int hwmon_type_extras(struct device *dev,
			     const struct mango_hwmon_type *row, u8 max_id,
			     struct attribute **ptrs, unsigned int *at)
{
	struct sensor_device_attribute_2 *attrs;
	unsigned int n = 0, k;
	u8 ch;

	attrs = devm_kcalloc(dev, (size_t)max_id * ARRAY_SIZE(row->gen),
			     sizeof(*attrs), GFP_KERNEL);
	if (!attrs)
		return -ENOMEM;

	for (k = 0; k < ARRAY_SIZE(row->gen); k++) {
		if (!row->gen[k].fmt)
			continue;

		for (ch = 0; ch < max_id; ch++) {
			struct sensor_device_attribute_2 *a = &attrs[n++];
			char *name = devm_kzalloc(dev, SMI_HWMON_ATTR_NAME_MAX,
						  GFP_KERNEL);

			if (!name)
				return -ENOMEM;
			snprintf(name, SMI_HWMON_ATTR_NAME_MAX, row->gen[k].fmt,
				 ch + row->base);

			sysfs_attr_init(&a->dev_attr.attr);
			a->dev_attr.attr.name = name;
			a->dev_attr.attr.mode = READ_ONLY;
			a->dev_attr.show = row->gen[k].show;
			a->nr = (u8)row->smi;
			a->index = (u16)ch;
			ptrs[(*at)++] = &a->dev_attr.attr;
		}
	}

	return 0;
}

static int hwmon_build(struct device *dev, struct pf_dev_struct *pf_dev,
		       const struct hwmon_chip_info **chip,
		       const struct attribute_group ***groups,
		       struct mango_hwmon_priv **priv_out)
{
	const struct hwmon_channel_info **info;
	struct attribute **ptrs = NULL;
	struct attribute_group *group;
	const struct attribute_group **list;
	struct mango_hwmon_priv *priv;
	struct hwmon_chip_info *ci;
	u8 *max_id;
	unsigned int total = 0, at = 0;
	size_t t, n = 1;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->pf_dev = pf_dev;
	max_id = priv->max_id;
	{
		uint8_t rids[ARRAY_SIZE(mango_hwmon_types)];
		size_t i;

		for (i = 0; i < ARRAY_SIZE(rids); i++)
			rids[i] = (uint8_t)mango_hwmon_types[i].smi;
		v1_census(pf_dev, rids, max_id, ARRAY_SIZE(rids));
	}

	for (t = 0; t < ARRAY_SIZE(mango_hwmon_types); t++)
		if (max_id[t])
			n++;

	info = devm_kcalloc(dev, n + 1, sizeof(*info), GFP_KERNEL);
	ci = devm_kzalloc(dev, sizeof(*ci), GFP_KERNEL);
	group = devm_kzalloc(dev, sizeof(*group), GFP_KERNEL);
	list = devm_kcalloc(dev, 2, sizeof(*list), GFP_KERNEL);
	if (!info || !ci || !group || !list)
		return -ENOMEM;

	n = 0;
	info[n++] = &mango_chip;
	for (t = 0; t < ARRAY_SIZE(mango_hwmon_types); t++) {
		if (!max_id[t])
			continue;
		info[n] =
			hwmon_type_info(dev, &mango_hwmon_types[t], max_id[t]);
		priv->label[t] = hwmon_type_labels(
			dev, pf_dev, &mango_hwmon_types[t], max_id[t]);
		if (!info[n] || !priv->label[t])
			return -ENOMEM;
		n++;
	}

	for (t = 0; t < ARRAY_SIZE(mango_hwmon_types); t++)
		total += (unsigned int)max_id[t] *
			 ARRAY_SIZE(mango_hwmon_types[t].gen);

	ptrs = devm_kcalloc(dev, (size_t)total + 1, sizeof(*ptrs), GFP_KERNEL);
	if (!ptrs)
		return -ENOMEM;

	for (t = 0; t < ARRAY_SIZE(mango_hwmon_types); t++)
		if (max_id[t] && hwmon_type_extras(dev, &mango_hwmon_types[t],
						   max_id[t], ptrs, &at))
			return -ENOMEM;

	group->attrs = ptrs;
	group->is_visible = is_visible_extra;
	list[0] = group;

	ci->ops = &mango_hwmon_ops;
	ci->info = info;
	*priv_out = priv;
	*chip = ci;
	*groups = list;
	return 0;
}

int smi_hwmon_v1_chan(struct pf_dev_struct *pf_dev,
		      enum hwmon_sensor_types type, int channel, uint8_t *rid,
		      uint8_t *id)
{
	const enum smi_hwmon_repo repo = smi_hwmon_sensor_type(type);

	if ((repo == SMI_HWMON_REPO_INVALID) || (channel < 0) ||
	    (channel >= U8_MAX))
		return -ENOENT;

	*rid = (uint8_t)repo;
	*id = (uint8_t)(channel + 1);
	return 0;
}

int smi_hwmon_v1_register(struct device *dev, struct pf_dev_struct *pf_dev)
{
	const struct hwmon_chip_info *chip = NULL;
	const struct attribute_group **groups = NULL;
	struct mango_hwmon_priv *priv = NULL;
	struct device *hwmon_dev = NULL;
	int ret;

	if (!dev || !pf_dev)
		return -EINVAL;

	ret = hwmon_build(dev, pf_dev, &chip, &groups, &priv);
	if (ret)
		return ret;

	hwmon_dev = devm_hwmon_device_register_with_info(dev, SMI_HWMON_NAME,
							 priv, chip, groups);
	if (IS_ERR(hwmon_dev))
		return PTR_ERR(hwmon_dev);

	return smi_frontend_bound(pf_dev, &smi_legacy_frontend_ops, hwmon_dev,
				  priv);
}
