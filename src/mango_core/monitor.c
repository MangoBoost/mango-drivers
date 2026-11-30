// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2022-2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "monitor.h"
#include "transport.h"

#include <monitor_api.h>

static const char *to_mgmt_addr(struct mango_core_dev *core)
{
	if (!core->transport || !core->transport->get_mgmt_addr)
		return NULL;

	return core->transport->get_mgmt_addr(core);
}

static char *fetch_card_info(struct mango_core_dev *core,
			     enum mango_monitor_info info)
{
	const char *addr = to_mgmt_addr(core);
	enum mango_mgmt_monitor_card_info type;
	size_t len;
	u8 *buf;

	if (!addr)
		return NULL;

	switch (info) {
	case MANGO_MONITOR_INFO_SERIAL:
		type = MANGO_MGMT_MONITOR_CARD_INFO_SERIAL;
		len = MANGO_MGMT_MONITOR_SERIAL_LEN;
		break;
	case MANGO_MONITOR_INFO_MACADDR:
		type = MANGO_MGMT_MONITOR_CARD_INFO_MACADDR;
		len = MANGO_MGMT_MONITOR_MACADDR_LEN;
		break;
	default:
		return NULL;
	}

	buf = kzalloc(len + 1, GFP_KERNEL);
	if (!buf)
		return NULL;

	if (mango_mgmt_monitor_get_info(addr, type, buf, len)) {
		kfree(buf);
		return NULL;
	}

	return (char *)buf;
}

static char *get_card_info_cached(atomic_long_t *cache,
				  struct mango_core_dev *core,
				  enum mango_monitor_info info)
{
	long cached = atomic_long_read(cache);
	char *value;

	if (cached)
		return (char *)cached;

	value = fetch_card_info(core, info);
	if (!value)
		return NULL;

	if (atomic_long_try_cmpxchg(cache, &cached, (long)value))
		return value;

	kfree(value);
	return (char *)cached;
}

char *mango_core_monitor_get_card_info(struct mango_core_dev *core,
				       enum mango_monitor_info info)
{
	if (!core || !core->monitor)
		return NULL;

	switch (info) {
	case MANGO_MONITOR_INFO_SERIAL:
		return get_card_info_cached(&core->monitor->serial_number, core,
					    info);
	case MANGO_MONITOR_INFO_MACADDR:
		return get_card_info_cached(&core->monitor->mac_address, core,
					    info);
	default:
		return NULL;
	}
}

int mango_core_monitor_get_sensor(struct mango_core_dev *core,
				  enum mango_monitor_sensor sensor,
				  struct mango_mgmt_sensor_reading *out)
{
	enum mango_mgmt_monitor_sensor mgmt_sensor;
	const char *addr;

	if (!core || !core->monitor || !out)
		return -EINVAL;

	switch (sensor) {
	case MANGO_MONITOR_SENSOR_TOTAL_POWER:
		mgmt_sensor = MANGO_MGMT_MONITOR_SENSOR_TOTAL_POWER;
		break;
	case MANGO_MONITOR_SENSOR_TEMP_BOARD:
		mgmt_sensor = MANGO_MGMT_MONITOR_SENSOR_TEMP_BOARD;
		break;
	case MANGO_MONITOR_SENSOR_TEMP_FPGA:
		mgmt_sensor = MANGO_MGMT_MONITOR_SENSOR_TEMP_FPGA;
		break;
	case MANGO_MONITOR_SENSOR_TEMP_ETHERNET:
		mgmt_sensor = MANGO_MGMT_MONITOR_SENSOR_TEMP_ETHERNET;
		break;
	default:
		return -EINVAL;
	}

	addr = to_mgmt_addr(core);
	if (!addr)
		return -ENODEV;

	return mango_mgmt_monitor_get_sensor(addr, mgmt_sensor, out);
}

int mango_core_monitor_register_alarm_notifier(struct mango_core_dev *core,
					       struct notifier_block *nb)
{
	const char *addr;

	if (!core || !nb)
		return -EINVAL;

	addr = to_mgmt_addr(core);
	if (!addr)
		return -ENODEV;

	return mango_mgmt_monitor_register_alarm_notifier(addr, nb);
}
EXPORT_SYMBOL_GPL(mango_core_monitor_register_alarm_notifier);

int mango_core_monitor_unregister_alarm_notifier(struct mango_core_dev *core,
						 struct notifier_block *nb)
{
	const char *addr;

	if (!core || !nb)
		return -EINVAL;

	addr = to_mgmt_addr(core);
	if (!addr)
		return -ENODEV;

	return mango_mgmt_monitor_unregister_alarm_notifier(addr, nb);
}
EXPORT_SYMBOL_GPL(mango_core_monitor_unregister_alarm_notifier);

int mango_core_monitor_init(struct mango_core_dev *core)
{
	struct mango_core_monitor *monitor;

	if (!core || !core->dev)
		return -EINVAL;

	if (!core->transport || !core->transport->get_mgmt_addr)
		return -ENODEV;

	monitor = kzalloc(sizeof(*monitor), GFP_KERNEL);
	if (!monitor)
		return -ENOMEM;

	core->monitor = monitor;

	return 0;
}

void mango_core_monitor_cleanup(struct mango_core_dev *core)
{
	if (!core || !core->monitor)
		return;

	kfree((char *)atomic_long_xchg(&core->monitor->serial_number, 0));
	kfree((char *)atomic_long_xchg(&core->monitor->mac_address, 0));

	kfree(core->monitor);
	core->monitor = NULL;
}
