// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2022, MangoBoost, Inc. All rights reserved.
 */

#include <linux/sysfs.h>
#include <linux/iommu.h>
#include <asm/cacheflush.h>

#include "dev.h"
#include "aux.h"
#include "cdev.h"
#include "monitor.h"
#include "regmap/common.h"
#include "shell/profile.h"

#include <monitor_api.h>

static ssize_t iommu_group_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	struct iommu_group *group;
	int group_id;

	if (!core)
		return -EIO;

	group = iommu_group_get(core->dev);
	if (!group)
		return -EIO;

	group_id = iommu_group_id(group);
	iommu_group_put(group);

	return snprintf(buf, PAGE_SIZE, "%d\n", group_id);
}

static DEVICE_ATTR_RO(iommu_group);

static ssize_t list_started_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	struct mango_aux_dev *aux;
	ssize_t ret = 0;
	int i;

	if (!core)
		return -EIO;

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		aux = mango_core_aux_get(core, i);
		if (!aux || !aux->dev)
			continue;

		if (ret != 0)
			ret += snprintf(buf + ret, PAGE_SIZE - ret, ",%s",
					aux->adev.name);
		else
			ret += snprintf(buf + ret, PAGE_SIZE - ret, "%s",
					aux->adev.name);
	}

	if (ret != 0)
		ret += snprintf(buf + ret, PAGE_SIZE - ret, "\n");

	return ret;
}

static DEVICE_ATTR_RO(list_started);

static ssize_t dump_bar_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	size_t offset, size;
	int idx;

	if (!core)
		return -EIO;

	if (mango_core_failed(core))
		return -ENODEV;

	if (sscanf(buf, "%d 0x%zx 0x%zx", &idx, &offset, &size) != 3)
		return -EIO;

	mango_core_bar_dump(core, idx, offset, size);

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(dump_bar);

#define MANGO_RO_ATTR(_name, _fmt, _expr)                                      \
	static ssize_t _name##_show(struct device *dev,                        \
				    struct device_attribute *attr, char *buf)  \
	{                                                                      \
		struct mango_core_dev *core = dev_get_drvdata(dev);            \
		if (!core)                                                     \
			return -EIO;                                           \
		return snprintf(buf, PAGE_SIZE, _fmt "\n", _expr);             \
	}                                                                      \
	static DEVICE_ATTR_RO(_name)

enum mango_sensor_field {
	MANGO_SENSOR_FIELD_VALUE,
	MANGO_SENSOR_FIELD_MIN,
	MANGO_SENSOR_FIELD_MAX,
	MANGO_SENSOR_FIELD_AVG,
	MANGO_SENSOR_FIELD_WARN,
	MANGO_SENSOR_FIELD_CRIT,
	MANGO_SENSOR_FIELD_FATAL,
};

static ssize_t show_sensor_field(char *buf, struct mango_core_dev *core,
				 enum mango_monitor_sensor sensor,
				 enum mango_sensor_field field)
{
	const bool is_power = sensor == MANGO_MONITOR_SENSOR_TOTAL_POWER;
	struct mango_mgmt_sensor_reading reading;
	enum mango_mgmt_sensor_threshold threshold;
	u32 need;
	s64 value;
	int ret;

	if (!core)
		return -EIO;

	if (!mango_core_monitor_is_open(core))
		return 0;

	ret = mango_core_monitor_get_sensor(core, sensor, &reading);
	if (ret)
		return ret;

	switch (field) {
	case MANGO_SENSOR_FIELD_VALUE:
		value = reading.value;
		need = MANGO_MGMT_SENSOR_HAS_VALUE;
		goto scalar;
	case MANGO_SENSOR_FIELD_MIN:
		value = reading.min;
		need = MANGO_MGMT_SENSOR_HAS_MIN;
		goto scalar;
	case MANGO_SENSOR_FIELD_MAX:
		value = reading.max;
		need = MANGO_MGMT_SENSOR_HAS_MAX;
		goto scalar;
	case MANGO_SENSOR_FIELD_AVG:
		value = reading.avg;
		need = MANGO_MGMT_SENSOR_HAS_AVG;
		goto scalar;
	case MANGO_SENSOR_FIELD_WARN:
		threshold = MANGO_MGMT_SENSOR_THRESHOLD_UPPER_WARN;
		break;
	case MANGO_SENSOR_FIELD_CRIT:
		threshold = MANGO_MGMT_SENSOR_THRESHOLD_UPPER_CRIT;
		break;
	case MANGO_SENSOR_FIELD_FATAL:
		threshold = MANGO_MGMT_SENSOR_THRESHOLD_UPPER_FATAL;
		break;
	default:
		return -EINVAL;
	}

	if (!(reading.thresholds_valid & BIT(threshold)))
		return -ENODATA;

	value = reading.thresholds[threshold];
	goto emit;

scalar:
	if (!(reading.fields_valid & need))
		return -ENODATA;

emit:
	if (is_power)
		return snprintf(buf, PAGE_SIZE, "%lldW\n", value / 1000000);

	return snprintf(buf, PAGE_SIZE, "%lldC\n", value);
}

#define MANGO_SENSOR_ATTR(_name, _sensor, _field)                              \
	static ssize_t _name##_show(struct device *dev,                        \
				    struct device_attribute *attr, char *buf)  \
	{                                                                      \
		return show_sensor_field(buf, dev_get_drvdata(dev), _sensor,   \
					 _field);                              \
	}                                                                      \
	static DEVICE_ATTR_RO(_name)

MANGO_SENSOR_ATTR(total_power, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_VALUE);
MANGO_SENSOR_ATTR(total_power_min, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_MIN);
MANGO_SENSOR_ATTR(total_power_max, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_MAX);
MANGO_SENSOR_ATTR(total_power_avg, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_AVG);
MANGO_SENSOR_ATTR(total_power_warn, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_WARN);
MANGO_SENSOR_ATTR(total_power_crit, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_CRIT);
MANGO_SENSOR_ATTR(total_power_fatal, MANGO_MONITOR_SENSOR_TOTAL_POWER,
		  MANGO_SENSOR_FIELD_FATAL);
MANGO_SENSOR_ATTR(board_temp, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_VALUE);
MANGO_SENSOR_ATTR(board_temp_min, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_MIN);
MANGO_SENSOR_ATTR(board_temp_max, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_MAX);
MANGO_SENSOR_ATTR(board_temp_avg, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_AVG);
MANGO_SENSOR_ATTR(board_temp_warn, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_WARN);
MANGO_SENSOR_ATTR(board_temp_crit, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_CRIT);
MANGO_SENSOR_ATTR(board_temp_fatal, MANGO_MONITOR_SENSOR_TEMP_BOARD,
		  MANGO_SENSOR_FIELD_FATAL);
MANGO_SENSOR_ATTR(fpga_temp, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_VALUE);
MANGO_SENSOR_ATTR(fpga_temp_min, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_MIN);
MANGO_SENSOR_ATTR(fpga_temp_max, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_MAX);
MANGO_SENSOR_ATTR(fpga_temp_avg, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_AVG);
MANGO_SENSOR_ATTR(fpga_temp_warn, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_WARN);
MANGO_SENSOR_ATTR(fpga_temp_crit, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_CRIT);
MANGO_SENSOR_ATTR(fpga_temp_fatal, MANGO_MONITOR_SENSOR_TEMP_FPGA,
		  MANGO_SENSOR_FIELD_FATAL);
MANGO_SENSOR_ATTR(ethernet_temp, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_VALUE);
MANGO_SENSOR_ATTR(ethernet_temp_min, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_MIN);
MANGO_SENSOR_ATTR(ethernet_temp_max, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_MAX);
MANGO_SENSOR_ATTR(ethernet_temp_avg, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_AVG);
MANGO_SENSOR_ATTR(ethernet_temp_warn, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_WARN);
MANGO_SENSOR_ATTR(ethernet_temp_crit, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_CRIT);
MANGO_SENSOR_ATTR(ethernet_temp_fatal, MANGO_MONITOR_SENSOR_TEMP_ETHERNET,
		  MANGO_SENSOR_FIELD_FATAL);

static struct attribute *mango_attrs_stat[] = {
	&dev_attr_iommu_group.attr,
	&dev_attr_list_started.attr,
	&dev_attr_dump_bar.attr,
	&dev_attr_total_power.attr,
	&dev_attr_total_power_min.attr,
	&dev_attr_total_power_max.attr,
	&dev_attr_total_power_avg.attr,
	&dev_attr_total_power_warn.attr,
	&dev_attr_total_power_crit.attr,
	&dev_attr_total_power_fatal.attr,
	&dev_attr_board_temp.attr,
	&dev_attr_board_temp_min.attr,
	&dev_attr_board_temp_max.attr,
	&dev_attr_board_temp_avg.attr,
	&dev_attr_board_temp_warn.attr,
	&dev_attr_board_temp_crit.attr,
	&dev_attr_board_temp_fatal.attr,
	&dev_attr_fpga_temp.attr,
	&dev_attr_fpga_temp_min.attr,
	&dev_attr_fpga_temp_max.attr,
	&dev_attr_fpga_temp_avg.attr,
	&dev_attr_fpga_temp_warn.attr,
	&dev_attr_fpga_temp_crit.attr,
	&dev_attr_fpga_temp_fatal.attr,
	&dev_attr_ethernet_temp.attr,
	&dev_attr_ethernet_temp_min.attr,
	&dev_attr_ethernet_temp_max.attr,
	&dev_attr_ethernet_temp_avg.attr,
	&dev_attr_ethernet_temp_warn.attr,
	&dev_attr_ethernet_temp_crit.attr,
	&dev_attr_ethernet_temp_fatal.attr,
	NULL
};

static struct attribute_group mango_attrs_stat_group = {
	.name = "stat",
	.attrs = mango_attrs_stat,
};

MANGO_RO_ATTR(hw_addr, "%s", core->transport->get_hw_addr(core));
MANGO_RO_ATTR(hw_port, "%d", core->transport->get_hw_port(core));

static ssize_t hw_sn_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct mango_core_dev *const core = dev_get_drvdata(dev);
	char *const serial = mango_core_monitor_get_card_info(
		core, MANGO_MONITOR_INFO_SERIAL);

	if (!serial)
		return -EIO;

	return snprintf(buf, PAGE_SIZE, "%s\n", serial);
}

static DEVICE_ATTR_RO(hw_sn);

static ssize_t mac_addr_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct mango_core_dev *const core = dev_get_drvdata(dev);
	char *const mac_addr = mango_core_monitor_get_card_info(
		core, MANGO_MONITOR_INFO_MACADDR);

	if (!mac_addr)
		return -EIO;

	return snprintf(buf, PAGE_SIZE, "%pM\n", mac_addr);
}

static DEVICE_ATTR_RO(mac_addr);

static ssize_t reg_addr_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	ssize_t ret = 0;
	int i;

	if (!core)
		return -EIO;

	for (i = 0; i < MAX_PCIE_BAR; i++) {
		ret += snprintf(buf + ret, PAGE_SIZE - ret, "0x%llx\n",
				mango_core_bar_addr(core, i));
	}

	return ret;
}

static DEVICE_ATTR_RO(reg_addr);

static ssize_t reg_size_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	ssize_t ret = 0;
	int i;

	if (!core)
		return -EIO;

	for (i = 0; i < MAX_PCIE_BAR; i++) {
		ret += snprintf(buf + ret, PAGE_SIZE - ret, "0x%lx\n",
				mango_core_bar_size(core, i));
	}

	return ret;
}

static DEVICE_ATTR_RO(reg_size);

MANGO_RO_ATTR(num_irq, "%d", core->num_irq);

#ifndef MANGO_DRV_VERSION
#define MANGO_DRV_VERSION "1.0.0"
#endif

static ssize_t version_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	return snprintf(buf, PAGE_SIZE, "%s\n", MANGO_DRV_VERSION);
}

static DEVICE_ATTR_RO(version);

MANGO_RO_ATTR(shell_version, "0x%08x", mango_core_dev_shell_version(core));

static ssize_t shell_regmap_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	int n;

	if (!core)
		return -EIO;
	n = mango_core_dev_shell_regmap_format_name(core, buf, PAGE_SIZE);
	return n + scnprintf(buf + n, PAGE_SIZE - n, "\n");
}

static DEVICE_ATTR_RO(shell_regmap);

static ssize_t shell_profile_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	char lineage_name[SHELL_REGMAP_NAME_LEN];
	struct mango_core_dev *core = dev_get_drvdata(dev);
	const struct mango_shell_profile *prof;
	ssize_t n = 0;
	int i;

	if (!core)
		return -EIO;
	prof = mango_core_shell_profile(core);
	mango_core_dev_shell_regmap_format_name(core, lineage_name,
						sizeof(lineage_name));
	n += scnprintf(buf + n, PAGE_SIZE - n,
		       "build=%s product=%d lineage=%s dma=%s\n", prof->build,
		       prof->product, lineage_name,
		       prof->dma_conf ? prof->dma_conf->name : "none");
	n += scnprintf(buf + n, PAGE_SIZE - n, "lineage_source=%s\n",
		       prof->lineage_source);
	n += scnprintf(buf + n, PAGE_SIZE - n, "build_source=%s\n",
		       prof->build_source);
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		int len = mango_shell_slot_format(core, prof, i, buf + n,
						  PAGE_SIZE - n);

		if (len <= 0)
			continue;
		n += len;
		n += scnprintf(buf + n, PAGE_SIZE - n, "\n");
	}
	return n;
}

static DEVICE_ATTR_RO(shell_profile);

static struct attribute *mango_attrs_config[] = {
	&dev_attr_hw_addr.attr,	      &dev_attr_hw_port.attr,
	&dev_attr_hw_sn.attr,	      &dev_attr_mac_addr.attr,
	&dev_attr_reg_addr.attr,      &dev_attr_reg_size.attr,
	&dev_attr_num_irq.attr,	      &dev_attr_version.attr,
	&dev_attr_shell_version.attr, &dev_attr_shell_regmap.attr,
	&dev_attr_shell_profile.attr, NULL
};

static struct attribute_group mango_attrs_config_group = {
	.name = "config",
	.attrs = mango_attrs_config,
};

static ssize_t reset_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	int err;

	if (!core)
		return -EIO;

	err = mango_core_dev_reset(core);
	if (err)
		return err;

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(reset);

static int parse_dma_ctrl(const char *buf, enum dma_data_direction *dir,
			  int *qid, unsigned long *flags)
{
	char dir_s[4] = { 0 };

	if (sscanf(buf, "%3s %d", dir_s, qid) != 2)
		return -EIO;

	if (!strncasecmp(dir_s, "h2c", 3))
		*dir = MANGO_DMA_H2C;
	else if (!strncasecmp(dir_s, "c2h", 3))
		*dir = MANGO_DMA_C2H;
	else
		return -EIO;

	if (flags)
		*flags = MANGO_DMA_ST_MODE | MANGO_DMA_PFETCH_ENABLE |
			 MANGO_DMA_PFETCH_BYPASS | MANGO_DMA_DESC_BYPASS;

	return 0;
}

static ssize_t enable_dma_store(struct device *dev,
				struct device_attribute *attr, const char *buf,
				size_t count)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	enum dma_data_direction dir;
	unsigned long flags;
	int qid, err;

	if (!core)
		return -EIO;

	err = parse_dma_ctrl(buf, &dir, &qid, &flags);
	if (err)
		return err;

	err = mango_core_enable_dma(core, dir, qid, flags);
	if (err)
		return err;

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(enable_dma);

static ssize_t disable_dma_store(struct device *dev,
				 struct device_attribute *attr, const char *buf,
				 size_t count)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	enum dma_data_direction dir;
	int qid, err;

	if (!core)
		return -EIO;

	err = parse_dma_ctrl(buf, &dir, &qid, NULL);
	if (err)
		return err;

	mango_core_disable_dma(core, dir, qid);

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(disable_dma);

static ssize_t verbose_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct mango_core_dev *core = dev_get_drvdata(dev);
	int verbose;

	if (!core)
		return -EIO;

	if (sscanf(buf, "%d", &verbose) != 1)
		return -EIO;

	core->verbose = verbose;

	return (ssize_t)count;
}

static DEVICE_ATTR_WO(verbose);

static struct attribute *mango_attrs_control[] = {
	&dev_attr_reset.attr, &dev_attr_enable_dma.attr,
	&dev_attr_disable_dma.attr, &dev_attr_verbose.attr, NULL
};

static struct attribute_group mango_attrs_control_group = {
	.name = "control",
	.attrs = mango_attrs_control
};

static const struct attribute_group *mango_attrs_groups[] = {
	&mango_attrs_stat_group, &mango_attrs_config_group,
	&mango_attrs_control_group, NULL
};

const struct attribute_group **mango_sysfs_attr_groups()
{
	return mango_attrs_groups;
}
