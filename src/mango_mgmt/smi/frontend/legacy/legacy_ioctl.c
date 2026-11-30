// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/build_bug.h>
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>

#include "contract/smi/smi_abi_v2.h"
#include "core/smi_eeprom.h"
#include "core/smi_flash.h"
#include "core/smi_gate.h"
#include "core/smi_port.h"
#include "core/smi_rpc.h"
#include "core/smi_sensor.h"

#include "legacy_card.h"
#include "legacy_debug.h"
#include "legacy_hwmon.h"
#include "legacy_ioctl.h"
#include "smi_hwmon.h"
#include "smi_ioctl.h"
#include "smi_log.h"
#include "smi_top.h"
#include "smi_uapi_v2.h"

static_assert(SMI_IOC_DATA_PAYLOAD_MAX_SZ == SMI_FLASH_MAX_LEN,
	      "the UAPI's image bound is the one the burn service stages");
static_assert(SMI_IOC_MAGIC == SMI_UAPI_IOC_MAGIC, "one ioctl magic");
static_assert(SMI_PORT_SET_ADMIN == SMI_PORT_CFG_ADMIN &&
		      SMI_PORT_SET_FEC == SMI_PORT_CFG_FEC &&
		      SMI_PORT_SET_PAUSE == SMI_PORT_CFG_PAUSE &&
		      SMI_PORT_SET_SPEED == SMI_PORT_CFG_SPEED,
	      "PORT_SET's mask is PortConfig's change");

#define SMI_CALL_ENVELOPE_MAX (1024 * 1024)

#define SMI_IOC_AT(type, field, off, width)                                    \
	static_assert(offsetof(struct type, field) == (off) &&                 \
		      sizeof_field(struct type, field) == (width))
static_assert(SMI_IOC_SENSOR_STATUS_LEN == 40);
static_assert(SMI_IOC_EEPROM_MAX_XFER == 1024);
static_assert(SMI_IOC_SHELL_MAX_LINE == 255);
static_assert(SMI_IOC_SHELL_MAX_OUT == 64 * 1024);
static_assert(SMI_IOC_FPT_UPDATE_MAGIC == 0xAAAAAAAA);
static_assert(SMI_IOC_MAX == 22);

static_assert(IOC_SENSOR_TYPE_TEMP == 0);
static_assert(IOC_SENSOR_TYPE_VOLTAGE == 1);
static_assert(IOC_SENSOR_TYPE_CURRENT == 2);
static_assert(IOC_SENSOR_TYPE_POWER == 3);
static_assert(IOC_SENSOR_TYPE_QSFP == 4);
static_assert(IOC_APP_SETUP_REGISTER == 0);
static_assert(IOC_APP_SETUP_DEREGISTER == 1);

static_assert(sizeof(struct smi_ioc_data_payload) == 48);
SMI_IOC_AT(smi_ioc_data_payload, size, 0, 4);
SMI_IOC_AT(smi_ioc_data_payload, addr, 8, 8);
SMI_IOC_AT(smi_ioc_data_payload, boot_device, 16, 1);
SMI_IOC_AT(smi_ioc_data_payload, partition, 20, 4);
SMI_IOC_AT(smi_ioc_data_payload, src_device, 24, 4);
SMI_IOC_AT(smi_ioc_data_payload, src_part, 28, 4);
SMI_IOC_AT(smi_ioc_data_payload, dest_device, 32, 4);
SMI_IOC_AT(smi_ioc_data_payload, dest_part, 36, 4);
SMI_IOC_AT(smi_ioc_data_payload, cap_override, 40, 1);
SMI_IOC_AT(smi_ioc_data_payload, efd, 44, 4);
static_assert(sizeof(struct smi_ioc_sensor_value) == 64);
SMI_IOC_AT(smi_ioc_sensor_value, val, 0, 8);
SMI_IOC_AT(smi_ioc_sensor_value, status, 8, 40);
SMI_IOC_AT(smi_ioc_sensor_value, fresh, 48, 1);
SMI_IOC_AT(smi_ioc_sensor_value, hwmon_channel, 52, 4);
SMI_IOC_AT(smi_ioc_sensor_value, sensor_type, 56, 4);
static_assert(sizeof(struct smi_ioc_fpt_hdr_value) == 5);
SMI_IOC_AT(smi_ioc_fpt_hdr_value, boot_device, 0, 1);
SMI_IOC_AT(smi_ioc_fpt_hdr_value, version, 1, 1);
SMI_IOC_AT(smi_ioc_fpt_hdr_value, hdr_size, 2, 1);
SMI_IOC_AT(smi_ioc_fpt_hdr_value, entry_size, 3, 1);
SMI_IOC_AT(smi_ioc_fpt_hdr_value, num_entries, 4, 1);
static_assert(sizeof(struct smi_ioc_fpt_partition_value) == 20);
SMI_IOC_AT(smi_ioc_fpt_partition_value, boot_device, 0, 1);
SMI_IOC_AT(smi_ioc_fpt_partition_value, partition, 4, 4);
SMI_IOC_AT(smi_ioc_fpt_partition_value, type, 8, 4);
SMI_IOC_AT(smi_ioc_fpt_partition_value, base_addr, 12, 4);
SMI_IOC_AT(smi_ioc_fpt_partition_value, partition_size, 16, 4);
static_assert(sizeof(struct smi_ioc_eeprom_payload) == 16);
SMI_IOC_AT(smi_ioc_eeprom_payload, addr, 0, 8);
SMI_IOC_AT(smi_ioc_eeprom_payload, len, 8, 2);
SMI_IOC_AT(smi_ioc_eeprom_payload, offset, 10, 1);
static_assert(sizeof(struct smi_ioc_shell_payload) == 32);
SMI_IOC_AT(smi_ioc_shell_payload, cmd, 0, 8);
SMI_IOC_AT(smi_ioc_shell_payload, out, 8, 8);
SMI_IOC_AT(smi_ioc_shell_payload, cmd_len, 16, 4);
SMI_IOC_AT(smi_ioc_shell_payload, out_cap, 20, 4);
SMI_IOC_AT(smi_ioc_shell_payload, out_len, 24, 4);
SMI_IOC_AT(smi_ioc_shell_payload, dropped, 28, 4);
static_assert(sizeof(struct smi_ioc_led_payload) == 8);
SMI_IOC_AT(smi_ioc_led_payload, op, 0, 1);
SMI_IOC_AT(smi_ioc_led_payload, id, 1, 1);
SMI_IOC_AT(smi_ioc_led_payload, color, 2, 1);
SMI_IOC_AT(smi_ioc_led_payload, rsvd, 3, 1);
SMI_IOC_AT(smi_ioc_led_payload, timeout_s, 4, 4);

static_assert(sizeof(struct smi_ioc_info) == 24);
static_assert(sizeof(struct smi_ioc_call) == 32);
static_assert(sizeof(struct smi_ioc_port_set) == 36);

static_assert(SMI_IOC_DOWNLOAD_PDI == 0x40086100);
static_assert(SMI_IOC_GET_SENSOR_VALUE == 0xc0086103);
static_assert(SMI_IOC_DEVICE_BOOT == 0x40086104);
static_assert(SMI_IOC_COPY_PARTITION == 0x40086105);
static_assert(SMI_IOC_SET_SENSOR_REFRESH == 0x6106);
static_assert(SMI_IOC_GET_FPT_HDR == 0x80086107);
static_assert(SMI_IOC_GET_FPT_PARTITION == 0xc0086108);
static_assert(SMI_IOC_READ_EEPROM == 0xc0086109);
static_assert(SMI_IOC_WRITE_EEPROM == 0x4008610a);
static_assert(SMI_IOC_APP_SETUP == 0x610b);
static_assert(SMI_IOC_DEBUG_VERBOSITY == 0x610e);
static_assert(SMI_IOC_SHELL_EXEC == 0xc008610f);
static_assert(SMI_IOC_LED == 0x40086110);
#undef SMI_IOC_AT

static int smi_cdev_open(struct inode *inode, struct file *filp)
{
	struct smi_file *file;

	if (!inode || !filp)
		return -EINVAL;

	file = smi_file_open(inode);
	if (IS_ERR(file))
		return PTR_ERR(file);
	filp->private_data = file;
	return 0;
}

static int smi_cdev_release(struct inode *inode, struct file *filp)
{
	if (!inode || !filp)
		return -EINVAL;

	if (filp->private_data)
		smi_file_release(filp->private_data);
	return 0;
}

static int ioctl_set_sensor_refresh(struct pf_dev_struct *pf_dev,
				    struct smi_file *file, unsigned long arg)
{
	return smi_hwmon_set_interval(pf_dev, (long)arg);
}

static int ioctl_download_pdi(struct pf_dev_struct *pf_dev,
			      struct smi_file *file, unsigned long arg)
{
	struct smi_legacy_card *card = smi_legacy_card(pf_dev);
	struct smi_ioc_data_payload data = { 0 };
	struct smi_flash_op op = { 0 };
	void *fence;
	int ret;

	if (copy_from_user(&data, (struct smi_ioc_data_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	op.kind = (data.partition == SMI_IOC_FPT_UPDATE_MAGIC)
			  ? SMI_FLASH_FPT
			  : SMI_FLASH_IMAGE;
	op.device = data.boot_device;
	op.partition = data.partition;
	op.image = (const void __user *)data.addr;
	op.len = data.size;
	op.progress_efd = data.efd;
	if (op.kind == SMI_FLASH_IMAGE)
		return smi_flash_run(pf_dev, &op);

	if (mutex_lock_interruptible(&card->fpt_lock))
		return -ERESTARTSYS;
	fence = smi_reset_fence(pf_dev);
	if (IS_ERR(fence)) {
		ret = PTR_ERR(fence);
		goto unlock;
	}
	ret = smi_flash_run(pf_dev, &op);
	if (!ret) {
		ret = smi_fpt_load(pf_dev, &card->fpt);
		if (ret)
			SMI_DEV_ERR(pf_dev->dev, "Could not update FPT SDR");
		else
			SMI_DEV_INFO(pf_dev->dev, "Updated FPT SDR");
	}
	smi_reset_unfence(pf_dev, fence);
unlock:
	mutex_unlock(&card->fpt_lock);
	return ret;
}

static int ioctl_device_boot(struct pf_dev_struct *pf_dev,
			     struct smi_file *file, unsigned long arg)
{
	struct smi_ioc_data_payload data = { 0 };
	struct smi_flash_op op = { .kind = SMI_FLASH_BOOT };

	if (copy_from_user(&data, (struct smi_ioc_data_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	op.partition = data.partition;
	return smi_flash_run(pf_dev, &op);
}

int smi_legacy_copy_fits(struct device *dev, struct smi_fpt_copy *f,
			 const struct smi_flash_op *op)
{
	struct smi_partition src = { 0 };
	struct smi_partition dst = { 0 };

	if (smi_fpt_partition(f, op->device, op->partition, &src) ||
	    smi_fpt_partition(f, op->dst_device, op->dst_partition, &dst)) {
		SMI_DEV_ERR(dev, "Partition not found");
		return -EINVAL;
	}
	if (dst.partition_size < src.partition_size) {
		SMI_DEV_ERR(dev, "Destination partition is too small for copy");
		return -EINVAL;
	}
	return 0;
}

static int ioctl_copy_partition(struct pf_dev_struct *pf_dev,
				struct smi_file *file, unsigned long arg)
{
	struct smi_legacy_card *card = smi_legacy_card(pf_dev);
	struct smi_ioc_data_payload data = { 0 };
	struct smi_flash_op op = { .kind = SMI_FLASH_COPY };
	int ret;

	if (copy_from_user(&data, (struct smi_ioc_data_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	op.device = data.src_device;
	op.partition = data.src_part;
	op.dst_device = data.dest_device;
	op.dst_partition = data.dest_part;

	if (mutex_lock_interruptible(&card->fpt_lock))
		return -ERESTARTSYS;
	ret = smi_legacy_copy_fits(pf_dev->dev, &card->fpt, &op);
	if (!ret)
		ret = smi_flash_run(pf_dev, &op);
	mutex_unlock(&card->fpt_lock);
	return ret;
}

static int ioctl_get_sensor_value(struct pf_dev_struct *pf_dev,
				  struct smi_file *file, unsigned long arg)
{
	int ret;
	struct smi_ioc_sensor_value data = { 0 };
	enum hwmon_sensor_types hwmon_type = 0;
	const char *status = NULL;

	if (copy_from_user(&data, (struct smi_ioc_sensor_value *)arg,
			   sizeof(data)))
		return -EFAULT;

	if (data.sensor_type == IOC_SENSOR_TYPE_QSFP) {
		uint8_t qsfp_status;

		ret = read_qsfp_sensor(pf_dev, data.hwmon_channel, &data.val,
				       &qsfp_status, &data.fresh, NULL);
		if (!ret)
			snprintf(data.status, sizeof(data.status), "%s\n",
				 smi_legacy_status_name(qsfp_status));
	} else {
		switch (data.sensor_type) {
		case IOC_SENSOR_TYPE_TEMP:
			hwmon_type = hwmon_temp;
			break;
		case IOC_SENSOR_TYPE_POWER:
			hwmon_type = hwmon_power;
			break;
		case IOC_SENSOR_TYPE_CURRENT:
			hwmon_type = hwmon_curr;
			break;
		case IOC_SENSOR_TYPE_VOLTAGE:
			hwmon_type = hwmon_in;
			break;
		default:
			return -EINVAL;
		}

		ret = read_sensor_val(pf_dev, hwmon_type, SENSOR_ATTR_INSTANT,
				      data.hwmon_channel, &data.val, &status,
				      &data.fresh);
		if (status)
			snprintf(data.status, sizeof(data.status), "%s",
				 status);
	}

	if (ret)
		return ret;

	if (copy_to_user((struct smi_ioc_sensor_value *)arg, &data,
			 sizeof(data)))
		return -EFAULT;

	return 0;
}

static int ioctl_get_fpt_hdr(struct pf_dev_struct *pf_dev,
			     struct smi_file *file, unsigned long arg)
{
	int ret;
	struct smi_ioc_fpt_hdr_value data = { 0 };
	struct smi_fpt_header hdr = { 0 };

	if (copy_from_user(&data, (struct smi_ioc_fpt_hdr_value *)arg,
			   sizeof(data)))
		return -EFAULT;

	ret = smi_fpt_header(&smi_legacy_card(pf_dev)->fpt, data.boot_device,
			     &hdr);
	if (!ret) {
		data.version = hdr.version;
		data.hdr_size = hdr.header_size;
		data.entry_size = hdr.entry_size;
		data.num_entries = hdr.num_entries;
		if (copy_to_user((struct smi_ioc_fpt_hdr_value *)arg, &data,
				 sizeof(data)))
			return -EFAULT;
	}
	return ret;
}

static int ioctl_get_fpt_partition(struct pf_dev_struct *pf_dev,
				   struct smi_file *file, unsigned long arg)
{
	int ret;
	struct smi_ioc_fpt_partition_value data = { 0 };
	struct smi_partition partition = { 0 };

	if (copy_from_user(&data, (struct smi_ioc_fpt_partition_value *)arg,
			   sizeof(data)))
		return -EFAULT;

	ret = smi_fpt_partition(&smi_legacy_card(pf_dev)->fpt, data.boot_device,
				data.partition, &partition);
	if (!ret) {
		data.type = partition.type;
		data.base_addr = partition.base_addr;
		data.partition_size = partition.partition_size;
		if (copy_to_user((struct smi_ioc_fpt_partition_value *)arg,
				 &data, sizeof(data)))
			return -EFAULT;
	}
	return ret;
}

static int ioctl_read_eeprom(struct pf_dev_struct *pf_dev,
			     struct smi_file *file, unsigned long arg)
{
	int ret;
	struct smi_ioc_eeprom_payload data = { 0 };
	uint8_t *buf = NULL;

	if (copy_from_user(&data, (struct smi_ioc_eeprom_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	if ((data.len <= 0) || (data.len > SMI_IOC_EEPROM_MAX_XFER) ||
	    (data.addr == 0))
		return -EINVAL;

	buf = vzalloc(data.len * sizeof(uint8_t));
	if (!buf)
		return -ENOMEM;

	ret = smi_pf_dev_eeprom_read(pf_dev, buf, data.len, data.offset);
	if (!ret) {
		if (copy_to_user((uint8_t *)data.addr, buf,
				 data.len * sizeof(uint8_t)))
			ret = -EFAULT;
	}
	vfree(buf);
	return ret;
}

static int ioctl_write_eeprom(struct pf_dev_struct *pf_dev,
			      struct smi_file *file, unsigned long arg)
{
	int ret;
	struct smi_ioc_eeprom_payload data = { 0 };
	uint8_t *buf = NULL;

	if (copy_from_user(&data, (struct smi_ioc_eeprom_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	if ((data.len <= 0) || (data.len > SMI_IOC_EEPROM_MAX_XFER) ||
	    (data.addr == 0))
		return -EINVAL;

	buf = vzalloc(data.len * sizeof(uint8_t));
	if (!buf)
		return -ENOMEM;

	if (copy_from_user(buf, (uint8_t *)data.addr,
			   data.len * sizeof(uint8_t))) {
		ret = -EFAULT;
		goto out;
	}

	ret = smi_pf_dev_eeprom_write(pf_dev, buf, data.len, data.offset);

out:
	vfree(buf);
	return ret;
}

static int ioctl_app_setup(struct pf_dev_struct *pf_dev, struct smi_file *file,
			   unsigned long arg)
{
	switch ((enum smi_ioc_app_setup)arg) {
	case IOC_APP_SETUP_REGISTER:
		return smi_legacy_app_add(pf_dev, get_current());
	case IOC_APP_SETUP_DEREGISTER:
		return smi_legacy_app_del(pf_dev, get_current());
	default:
		return -EINVAL;
	}
}

static int ioctl_debug_verbosity(struct pf_dev_struct *pf_dev,
				 struct smi_file *file, unsigned long arg)
{
	if (arg > U8_MAX)
		return -EINVAL;

	return smi_debug_set_verbosity(pf_dev, (uint8_t)arg);
}

static int ioctl_led(struct pf_dev_struct *pf_dev, struct smi_file *file,
		     unsigned long arg)
{
	struct smi_ioc_led_payload data = { 0 };

	if (copy_from_user(&data, (struct smi_ioc_led_payload *)arg,
			   sizeof(data)))
		return -EFAULT;

	if (data.op >= 2 && data.op <= 4 && !capable(CAP_SYS_ADMIN))
		return -EPERM;

	if (data.op >= 1 && data.op <= 3 &&
	    (data.timeout_s < 1 || data.timeout_s > SMI_IOC_LED_MAX_TIMEOUT_S))
		return -EINVAL;

	return smi_debug_led(pf_dev, data.op, data.id, data.color,
			     data.timeout_s);
}

struct smi_ioctl_handler {
	unsigned int cmd;
	int (*handler)(struct pf_dev_struct *pf_dev, struct smi_file *file,
		       unsigned long arg);
	u32 valid_states;
	bool any_user;
};

#define STATE_MASK(s) (1 << (s))
#define STATE_ALL_BUT_INIT_SHUTDOWN                                            \
	(STATE_MASK(PF_DEV_STATE_READY) |                                      \
	 STATE_MASK(PF_DEV_STATE_MISSING_INFO) |                               \
	 STATE_MASK(PF_DEV_STATE_NO_SMC) |                                     \
	 STATE_MASK(PF_DEV_STATE_INIT_ERROR))

static int ioctl_shell_exec(struct pf_dev_struct *pf_dev, struct smi_file *file,
			    unsigned long arg)
{
	struct smi_ioc_shell_payload data;
	u8 line[SMI_IOC_SHELL_MAX_LINE];

	if (copy_from_user(&data, (struct smi_ioc_shell_payload *)arg,
			   sizeof(data)))
		return -EFAULT;
	if (!data.cmd || !data.out || !data.cmd_len || !data.out_cap ||
	    (data.cmd_len > SMI_IOC_SHELL_MAX_LINE) ||
	    (data.out_cap > SMI_IOC_SHELL_MAX_OUT) ||
	    (data.cmd_len > data.out_cap))
		return -EINVAL;
	if (!pf_dev->facts.present)
		return -ENODEV;
	if (copy_from_user(line, u64_to_user_ptr(data.cmd), data.cmd_len))
		return -EFAULT;
	return -EOPNOTSUPP;
}

static int ioctl_info(struct pf_dev_struct *pf_dev, struct smi_file *file,
		      unsigned long arg)
{
	struct smi_ioc_info info;
	size_t len = 0;
	void *verbs;
	int ret = 0;

	if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
		return -EFAULT;
	if ((info.size != sizeof(info)) || info.flags)
		return -EINVAL;
	info.out_device_type = 0;
	if (info.data_len) {
		verbs = smi_rpc_info(pf_dev, &len);
		if (IS_ERR(verbs))
			return PTR_ERR(verbs);
		if (copy_to_user(u64_to_user_ptr(info.data), verbs,
				 min_t(size_t, len, info.data_len)))
			ret = -EFAULT;
		kfree(verbs);
		info.data_len = len;
	}
	if (!ret && copy_to_user((void __user *)arg, &info, sizeof(info)))
		ret = -EFAULT;
	return ret;
}

static int ioctl_call(struct pf_dev_struct *pf_dev, struct smi_file *file,
		      unsigned long arg)
{
	struct smi_ioc_call call;
	size_t out_len;
	void *in, *out;
	int ret;

	if (copy_from_user(&call, (void __user *)arg, sizeof(call)))
		return -EFAULT;
	if (call.size != sizeof(call))
		return -EINVAL;
	if ((call.in_len > SMI_CALL_ENVELOPE_MAX) ||
	    (call.out_len > SMI_CALL_ENVELOPE_MAX))
		return -EMSGSIZE;
	in = vmemdup_user(u64_to_user_ptr(call.in), call.in_len);
	if (IS_ERR(in))
		return PTR_ERR(in);
	out_len = call.out_len;
	out = smi_rpc_call(file, pf_dev, call.scope, in, call.in_len, &out_len);
	kvfree(in);
	if (IS_ERR(out))
		return PTR_ERR(out);
	ret = copy_to_user(u64_to_user_ptr(call.out), out, out_len) ? -EFAULT
								    : 0;
	if (!ret) {
		call.out_len = out_len;
		ret = copy_to_user((void __user *)arg, &call, sizeof(call))
			      ? -EFAULT
			      : 0;
	}
	kvfree(out);
	return ret;
}

static int ioctl_port_set(struct pf_dev_struct *pf_dev, struct smi_file *file,
			  unsigned long arg)
{
	struct smi_call_result res = { 0 };
	struct smi_ioc_port_set set;
	int ret;

	if (copy_from_user(&set, (void __user *)arg, sizeof(set)))
		return -EFAULT;
	ret = smi_port_request_set(pf_dev, &set, &res);
	if (ret)
		return ret;
	set.result = res;
	return copy_to_user((void __user *)arg, &set, sizeof(set)) ? -EFAULT
								   : 0;
}

static const struct smi_ioctl_handler ioctl_handlers[] = {
	{ SMI_IOC_SET_SENSOR_REFRESH, ioctl_set_sensor_refresh,
	  SMI_PF_SERVING_STATES },
	{ SMI_IOC_DOWNLOAD_PDI, ioctl_download_pdi, SMI_PF_SERVING_STATES },
	{ SMI_IOC_DEVICE_BOOT, ioctl_device_boot, SMI_PF_SERVING_STATES },
	{ SMI_IOC_COPY_PARTITION, ioctl_copy_partition, SMI_PF_SERVING_STATES },
	{ SMI_IOC_GET_SENSOR_VALUE, ioctl_get_sensor_value,
	  SMI_PF_SERVING_STATES, true },
	{ SMI_IOC_GET_FPT_HDR, ioctl_get_fpt_hdr, SMI_PF_SERVING_STATES, true },
	{ SMI_IOC_GET_FPT_PARTITION, ioctl_get_fpt_partition,
	  SMI_PF_SERVING_STATES, true },
	{ SMI_IOC_READ_EEPROM, ioctl_read_eeprom, SMI_PF_SERVING_STATES, true },
	{ SMI_IOC_WRITE_EEPROM, ioctl_write_eeprom, SMI_PF_SERVING_STATES },
	{ SMI_IOC_APP_SETUP, ioctl_app_setup, STATE_ALL_BUT_INIT_SHUTDOWN,
	  true },
	{ SMI_IOC_DEBUG_VERBOSITY, ioctl_debug_verbosity,
	  SMI_PF_SERVING_STATES },
	{ SMI_IOC_SHELL_EXEC, ioctl_shell_exec, SMI_PF_SERVING_STATES },
	{ SMI_IOC_LED, ioctl_led, SMI_PF_SERVING_STATES, true },
	{ SMI_IOC_INFO, ioctl_info, SMI_PF_SERVING_STATES },
	{ SMI_IOC_CALL, ioctl_call, SMI_PF_SERVING_STATES },
	{ SMI_IOC_PORT_SET, ioctl_port_set, SMI_PF_SERVING_STATES },
};

const struct smi_ioctl_handler *smi_ioctl_gate(unsigned int cmd, int state,
					       bool (*admin)(void))
{
	int i;

	for (i = 0; i < ARRAY_SIZE(ioctl_handlers); i++) {
		const struct smi_ioctl_handler *h = &ioctl_handlers[i];

		if (h->cmd != cmd)
			continue;
		if (!h->any_user && !admin())
			return ERR_PTR(-EPERM);
		if (!(h->valid_states & STATE_MASK(state)))
			return ERR_PTR(-ENXIO);
		return h;
	}

	return ERR_PTR(-ENOTTY);
}

static bool caller_is_admin(void)
{
	return capable(CAP_SYS_ADMIN);
}

static long smi_cdev_ioctl(struct file *filp, unsigned int cmd,
			   unsigned long arg)
{
	const struct smi_ioctl_handler *handler;
	struct pf_dev_struct *pf_dev;
	long ret;

	if (!filp)
		return -EINVAL;

	if (_IOC_TYPE(cmd) != SMI_IOC_MAGIC)
		return -ENOTTY;
	if (_IOC_NR(cmd) > SMI_IOC_MAX)
		return -ENOTTY;

	pf_dev = smi_file_enter(filp->private_data, false);
	if (!pf_dev)
		return -ENODEV;

	handler = smi_ioctl_gate(cmd, pf_dev->state, caller_is_admin);
	ret = IS_ERR(handler)
		      ? PTR_ERR(handler)
		      : handler->handler(pf_dev, filp->private_data, arg);
	smi_gate_exit(pf_dev, false);
	return ret;
}

#ifdef CONFIG_COMPAT
static long smi_cdev_compat_ioctl(struct file *filp, unsigned int cmd,
				  unsigned long arg)
{
	switch (cmd) {
	case SMI_IOC_INFO:
	case SMI_IOC_CALL:
	case SMI_IOC_PORT_SET:
		return smi_cdev_ioctl(filp, cmd,
				      (unsigned long)compat_ptr(arg));
	default:
		return -ENOIOCTLCMD;
	}
}
#endif

const struct file_operations smi_legacy_fops = {
	.owner = THIS_MODULE,
	.open = smi_cdev_open,
	.release = smi_cdev_release,
	.unlocked_ioctl = smi_cdev_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = smi_cdev_compat_ioctl,
#endif
};
