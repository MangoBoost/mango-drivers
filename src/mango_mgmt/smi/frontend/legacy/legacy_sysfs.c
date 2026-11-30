// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023-present Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/sysfs.h>
#include <linux/vmalloc.h>

#include "backend/smi_smc_control.h"
#include "core/smi_sensor.h"

#include "legacy_card.h"
#include "legacy_sysfs.h"
#include "smi_frontend.h"
#include "smi_pub_files.h"
#include "smi_top.h"

#define FPGA_CONFIG_MODE_QSPIX4 (7)
#define FPGA_CONFIG_MODE_OSPI (8)
#define MAX_POWER_MODE_75W (0)
#define MAX_POWER_MODE_150W (1)
#define MAX_POWER_MODE_225W (2)
#define MAX_POWER_MODE_350W (3)

const char *smi_board_word(enum smi_board_field_id field, u8 code)
{
	switch (field) {
	case SMI_BOARD_FIELD_ACTIVE_STATE:
		switch (code) {
		case 'A':
			return "Active";
		case 'P':
			return "Passive";
		}
		break;
	case SMI_BOARD_FIELD_CFG_MODE:
		switch (code) {
		case FPGA_CONFIG_MODE_QSPIX4:
			return "QSPIx4";
		case FPGA_CONFIG_MODE_OSPI:
			return "OSPI";
		}
		break;
	case SMI_BOARD_FIELD_MAX_POWER_MODE:
		switch (code) {
		case MAX_POWER_MODE_75W:
			return "75W";
		case MAX_POWER_MODE_150W:
			return "150W";
		case MAX_POWER_MODE_225W:
			return "225W";
		case MAX_POWER_MODE_350W:
			return "350W";
		}
		break;
	default:
		return NULL;
	}
	return "N/A";
}

struct dev_state_map {
	enum pf_dev_state state;
	const char *name;
};

static const struct dev_state_map state_names[] = {
	{ PF_DEV_STATE_INIT, "INIT" },
	{ PF_DEV_STATE_READY, "READY" },
	{ PF_DEV_STATE_MISSING_INFO, "MISSING_INFO" },
	{ PF_DEV_STATE_NO_SMC, "NO_SMC" },
	{ PF_DEV_STATE_INIT_ERROR, "INIT_ERROR" },
	{ PF_DEV_STATE_SHUTDOWN, "SHUTDOWN" },
};

const char *smi_dev_state_word(enum pf_dev_state state)
{
	int i = 0;

	for (i = 0; i < ARRAY_SIZE(state_names); i++)
		if (state_names[i].state == state)
			return state_names[i].name;
	return "";
}

static ssize_t logic_uuid_show(struct device *dev, struct device_attribute *da,
			       char *buf)
{
	return sysfs_emit(buf, "%s\n", "00000000000000000000000000000000");
}
static DEVICE_ATTR_RO(logic_uuid);

static ssize_t dev_state_show(struct device *dev, struct device_attribute *da,
			      char *buf)
{
	int ret = 0;
	struct pf_dev_struct *pf_dev = NULL;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (pf_dev) {
		ret = sysfs_emit(buf, "%s\n",
				 smi_dev_state_word(pf_dev->state));
		put_pf_dev_entry(pf_dev);
	} else {
		ret = -ENODEV;
	}

	return ret;
}
static DEVICE_ATTR_RO(dev_state);

static ssize_t dev_name_show(struct device *dev, struct device_attribute *da,
			     char *buf)
{
	int ret = 0;
	struct pf_dev_struct *pf_dev = NULL;
	struct smi_board *board = NULL;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	board = vzalloc(sizeof(*board));

	if (!board) {
		put_pf_dev_entry(pf_dev);
		return -ENOMEM;
	}

	ret = read_board_info(pf_dev, board);

	if (!ret) {
		ret = sysfs_emit(buf, "%s\n",
				 board->f[SMI_BOARD_FIELD_PRODUCT_NAME].bytes);
	} else {
		ret = sysfs_emit(buf, "Unknown Device\n");
	}

	put_pf_dev_entry(pf_dev);
	vfree(board);
	return ret;
}
static DEVICE_ATTR_RO(dev_name);

static ssize_t smc_version_show(struct device *dev, struct device_attribute *da,
				char *buf)
{
	int ret = 0;
	struct pf_dev_struct *pf_dev = NULL;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (pf_dev) {
		const struct smc_version *v = &pf_dev->facts.version;

		if (pf_dev->facts.present)
			ret = sysfs_emit(buf, SMI_FW_VERSION_FMT "\n",
					 SMI_FW_VERSION_ARGS(v));
		put_pf_dev_entry(pf_dev);
	} else {
		ret = -ENODEV;
	}

	return ret;
}
static DEVICE_ATTR_RO(smc_version);

static ssize_t wire_gen_show(struct device *dev, struct device_attribute *da,
			     char *buf)
{
	struct pf_dev_struct *pf_dev = NULL;
	uint16_t bit = 0;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	if (!pf_dev)
		return -ENODEV;

	bit = pf_dev->facts.gens_bit;
	put_pf_dev_entry(pf_dev);

	return bit ? sysfs_emit(buf, "0x%04x\n", bit) : sysfs_emit(buf, "\n");
}
static DEVICE_ATTR_RO(wire_gen);

static ssize_t uapi_show(struct device *dev, struct device_attribute *da,
			 char *buf)
{
	struct pf_dev_struct *pf_dev = NULL;
	const char *name = NULL;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	if (!pf_dev)
		return -ENODEV;

	name = smi_frontend_name(pf_dev);
	put_pf_dev_entry(pf_dev);

	return name ? sysfs_emit(buf, "%s\n", name) : sysfs_emit(buf, "\n");
}
static DEVICE_ATTR_RO(uapi);

static const char *const smi_boot_source_words[] = {
	[SMI_BOOT_SOURCE_PRIMARY] = "primary",
	[SMI_BOOT_SOURCE_GOLDEN] = "golden",
};

static const char *const smi_boot_reason_words[] = {
	[SMI_BOOT_REASON_POWERED_UP] = "powered_up",
	[SMI_BOOT_REASON_EXT_POR] = "ext_por",
	[SMI_BOOT_REASON_SW_POR] = "sw_por",
	[SMI_BOOT_REASON_SLR_POR] = "slr_por",
	[SMI_BOOT_REASON_ERR_POR] = "err_por",
	[SMI_BOOT_REASON_DAP_SRST] = "dap_srst",
	[SMI_BOOT_REASON_ERR_SRST] = "err_srst",
	[SMI_BOOT_REASON_SW_SRST] = "sw_srst",
	[SMI_BOOT_REASON_SLR_SRST] = "slr_srst",
};

static const char *const smi_health_words[] = {
	[SMI_HEALTH_HEALTHY] = "healthy",
	[SMI_HEALTH_DEGRADED] = "degraded",
	[SMI_HEALTH_CRITICAL] = "critical",
	[SMI_HEALTH_FATAL] = "fatal",
};

static const struct {
	const char *const *words;
	size_t n;
} smi_card_facts[] = {
	[SMI_CARD_ITEM_BOOT_SOURCE] = { smi_boot_source_words,
					ARRAY_SIZE(smi_boot_source_words) },
	[SMI_CARD_ITEM_BOOT_REASON] = { smi_boot_reason_words,
					ARRAY_SIZE(smi_boot_reason_words) },
	[SMI_CARD_ITEM_HEALTH] = { smi_health_words,
				   ARRAY_SIZE(smi_health_words) },
};

const char *smi_card_word(enum smi_card_item item, s64 value)
{
	if (item >= ARRAY_SIZE(smi_card_facts) || !smi_card_facts[item].words ||
	    value < 0 || value >= smi_card_facts[item].n)
		return NULL;
	return smi_card_facts[item].words[value];
}

static ssize_t card_item_show(struct device *dev, char *buf,
			      enum smi_card_item item)
{
	struct pf_dev_struct *pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	const char *word = NULL;
	s64 value;

	if (!pf_dev)
		return -ENODEV;

	if (!smi_card_fact(pf_dev, item, &value))
		word = smi_card_word(item, value);
	put_pf_dev_entry(pf_dev);

	return sysfs_emit(buf, "%s\n", word ? word : "unknown");
}

static ssize_t boot_source_show(struct device *dev, struct device_attribute *da,
				char *buf)
{
	return card_item_show(dev, buf, SMI_CARD_ITEM_BOOT_SOURCE);
}
static DEVICE_ATTR_RO(boot_source);

static ssize_t boot_reason_show(struct device *dev, struct device_attribute *da,
				char *buf)
{
	return card_item_show(dev, buf, SMI_CARD_ITEM_BOOT_REASON);
}
static DEVICE_ATTR_RO(boot_reason);

static ssize_t health_show(struct device *dev, struct device_attribute *da,
			   char *buf)
{
	return card_item_show(dev, buf, SMI_CARD_ITEM_HEALTH);
}
static DEVICE_ATTR_RO(health);

static ssize_t locate_store(struct device *dev, struct device_attribute *da,
			    const char *buf, size_t count)
{
	struct pf_dev_struct *pf_dev;
	u16 seconds;
	int ret;

	ret = kstrtou16(buf, 0, &seconds);
	if (ret)
		return ret;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_locate(pf_dev, seconds);
	put_pf_dev_entry(pf_dev);

	return ret ? ret : count;
}
static DEVICE_ATTR_WO(locate);

static ssize_t show_cmd_aborted(struct device *dev, struct device_attribute *da,
				char *buf, enum smi_cmd_abort_reason reason)
{
	struct pf_dev_struct *pf_dev = NULL;
	ssize_t ret;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	ret = sysfs_emit(buf, "%lld\n",
			 atomic64_read(&pf_dev->cmd_aborted[reason]));

	put_pf_dev_entry(pf_dev);
	return ret;
}

#define MANGO_CMD_ABORTED_ATTR(_name, _reason)                                 \
	static ssize_t _name##_show(struct device *dev,                        \
				    struct device_attribute *da, char *buf)    \
	{                                                                      \
		return show_cmd_aborted(dev, da, buf, (_reason));              \
	}                                                                      \
	static DEVICE_ATTR_RO(_name)

MANGO_CMD_ABORTED_ATTR(cmd_aborted_signal, SMI_CMD_ABORT_SIGNAL);

MANGO_CMD_ABORTED_ATTR(cmd_aborted_quiesce, SMI_CMD_ABORT_QUIESCE);

MANGO_CMD_ABORTED_ATTR(cmd_aborted_shutdown, SMI_CMD_ABORT_SHUTDOWN);

MANGO_CMD_ABORTED_ATTR(cmd_aborted_nodev, SMI_CMD_ABORT_NODEV);

enum sysfs_mfg_field {
	SYSFS_MFG_EEPROM_VERSION,
	SYSFS_MFG_PRODUCT_NAME,
	SYSFS_MFG_BOARD_REV,
	SYSFS_MFG_BOARD_SERIAL,
	SYSFS_MFG_MEMORY_SIZE,
	SYSFS_MFG_PART_NUM,
	SYSFS_MFG_M_PART_NUM,
	SYSFS_MFG_MAC_ADDR_C,
	SYSFS_MFG_MAC_ADDR,
	SYSFS_MFG_MAC_ADDR_N,
	SYSFS_MFG_ACTIVE_STATE,
	SYSFS_MFG_CONFIG_MODE,
	SYSFS_MFG_M_DATE,
	SYSFS_MFG_UUID,
	SYSFS_MFG_PCIE_ID,
	SYSFS_MFG_POWER_MODE,
	SYSFS_MFG_OEM_ID,
	SYSFS_MFG_CAPABILITY,
};

struct mfg_attribute {
	struct device_attribute attr;
	enum sysfs_mfg_field var;
};

#define DEVICE_MFG_ATTR(_name, _show, _var)                                    \
	struct mfg_attribute dev_attr_##_name = {                              \
		__ATTR(_name, 0444, _show, NULL), _var                         \
	}

static ssize_t read_mfg_field(struct device *dev, struct device_attribute *da,
			      char *buf)
{
	int ret = 0;
	struct smi_board *bd = NULL;
	struct pf_dev_struct *pf_dev = NULL;
	struct mfg_attribute *attr = NULL;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	bd = vzalloc(sizeof(*bd));

	if (!bd) {
		put_pf_dev_entry(pf_dev);
		return -ENOMEM;
	}

	if (read_board_info(pf_dev, bd)) {
		put_pf_dev_entry(pf_dev);
		vfree(bd);
		return -EINVAL;
	}

	attr = container_of(da, struct mfg_attribute, attr);

	switch (attr->var) {
	case SYSFS_MFG_EEPROM_VERSION:
		ret = sysfs_emit(buf, "%s\n",
				 bd->f[SMI_BOARD_FIELD_EEPROM_VERSION].bytes);
		break;

	case SYSFS_MFG_PRODUCT_NAME:
		ret = sysfs_emit(buf, "%s\n",
				 bd->f[SMI_BOARD_FIELD_PRODUCT_NAME].bytes);
		break;

	case SYSFS_MFG_BOARD_REV:
		ret = sysfs_emit(buf, "%s\n",
				 bd->f[SMI_BOARD_FIELD_BOARD_REV].bytes);
		break;

	case SYSFS_MFG_BOARD_SERIAL:
		ret = sysfs_emit(buf, "%s\n",
				 bd->f[SMI_BOARD_FIELD_BOARD_SERIAL].bytes);
		break;

	case SYSFS_MFG_MEMORY_SIZE:
		if (bd->f[SMI_BOARD_FIELD_MEMORY_SIZE].len) {
			ret = sysfs_emit(
				buf, "%s\n",
				bd->f[SMI_BOARD_FIELD_MEMORY_SIZE].bytes);
		} else {
			ret = sysfs_emit(buf, "%s\n", "N/A");
		}
		break;

	case SYSFS_MFG_PART_NUM:
		ret = sysfs_emit(buf, "%s\n",
				 bd->f[SMI_BOARD_FIELD_PART_NUM].bytes);
		break;

	case SYSFS_MFG_M_PART_NUM:
		if (bd->f[SMI_BOARD_FIELD_MFG_PART_NUM].len) {
			ret = sysfs_emit(
				buf, "%s\n",
				bd->f[SMI_BOARD_FIELD_MFG_PART_NUM].bytes);
		} else {
			ret = sysfs_emit(buf, "%s\n", "N/A");
		}
		break;

	case SYSFS_MFG_MAC_ADDR_C:
		ret = sysfs_emit(buf, "%d\n",
				 bd->f[SMI_BOARD_FIELD_MAC_ADDR_CNT].bytes[0]);
		break;

	case SYSFS_MFG_MAC_ADDR:
		ret = sysfs_emit(
			buf, "%02x:%02x:%02x:%02x:%02x:%02x\n",
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[0],
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[1],
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[2],
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[3],
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[4],
			bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[5]);
		break;

	case SYSFS_MFG_MAC_ADDR_N: {
		uint64_t mac_n =
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[0]
			 << 40) |
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[1]
			 << 32) |
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[2]
			 << 24) |
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[3]
			 << 16) |
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR].bytes[4]
			 << 8) |
			((uint64_t)bd->f[SMI_BOARD_FIELD_FIRST_MAC_ADDR]
				 .bytes[5]);

		if (0 != bd->f[SMI_BOARD_FIELD_MAC_ADDR_CNT].bytes[0])
			mac_n += bd->f[SMI_BOARD_FIELD_MAC_ADDR_CNT].bytes[0] -
				 1;
		else
			mac_n = 0;

		ret = sysfs_emit(buf, "%02x:%02x:%02x:%02x:%02x:%02x\n",
				 (uint8_t)(mac_n >> 40), (uint8_t)(mac_n >> 32),
				 (uint8_t)(mac_n >> 24), (uint8_t)(mac_n >> 16),
				 (uint8_t)(mac_n >> 8), (uint8_t)(mac_n));

		break;
	}

	case SYSFS_MFG_ACTIVE_STATE:
		ret = sysfs_emit(
			buf, "%s\n",
			smi_board_word(
				SMI_BOARD_FIELD_ACTIVE_STATE,
				bd->f[SMI_BOARD_FIELD_ACTIVE_STATE].bytes[0]));
		break;

	case SYSFS_MFG_CONFIG_MODE:
		ret = sysfs_emit(
			buf, "%s\n",
			smi_board_word(
				SMI_BOARD_FIELD_CFG_MODE,
				bd->f[SMI_BOARD_FIELD_CFG_MODE].bytes[0]));
		break;

	case SYSFS_MFG_M_DATE: {
		struct smi_board_entry *date = &bd->f[SMI_BOARD_FIELD_MFG_DATE];
		uint8_t len = min_t(uint8_t, date->len,
				    (uint8_t)(sizeof(date->bytes) - 1));

		date->bytes[len] = '\0';
		ret = sysfs_emit(buf, "%s\n", date->bytes);
		break;
	}

	case SYSFS_MFG_UUID:
		ret = sysfs_emit(
			buf,
			"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x\n",
			bd->f[SMI_BOARD_FIELD_UUID].bytes[0],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[1],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[2],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[3],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[4],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[5],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[6],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[7],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[8],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[9],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[10],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[11],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[12],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[13],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[14],
			bd->f[SMI_BOARD_FIELD_UUID].bytes[15]);
		break;

	case SYSFS_MFG_PCIE_ID:
		if (bd->f[SMI_BOARD_FIELD_PCIE_ID].len) {
			ret = sysfs_emit(
				buf, "%02x%02x, %02x%02x, %02x%02x, %02x%02x\n",
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[0],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[1],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[2],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[3],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[4],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[5],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[6],
				bd->f[SMI_BOARD_FIELD_PCIE_ID].bytes[7]);
		} else {
			ret = sysfs_emit(buf, "%s\n", "N/A");
		}
		break;

	case SYSFS_MFG_POWER_MODE:
		ret = sysfs_emit(
			buf, "%s\n",
			smi_board_word(
				SMI_BOARD_FIELD_MAX_POWER_MODE,
				bd->f[SMI_BOARD_FIELD_MAX_POWER_MODE].bytes[0]));
		break;

	case SYSFS_MFG_OEM_ID:
		if (bd->f[SMI_BOARD_FIELD_OEM_ID].len >= 2) {
			ret = sysfs_emit(
				buf, "0x%02x%02x\n",
				bd->f[SMI_BOARD_FIELD_OEM_ID].bytes[1],
				bd->f[SMI_BOARD_FIELD_OEM_ID].bytes[0]);
		} else {
			ret = sysfs_emit(buf, "%s\n", "N/A");
		}
		break;

	case SYSFS_MFG_CAPABILITY:
		if (bd->f[SMI_BOARD_FIELD_CAPABILITY].len) {
			ret = sysfs_emit(
				buf, "%02x%02x\n",
				bd->f[SMI_BOARD_FIELD_CAPABILITY].bytes[1],
				bd->f[SMI_BOARD_FIELD_CAPABILITY].bytes[0]);
		} else {
			ret = sysfs_emit(buf, "%s\n", "N/A");
		}
		break;

	default:
		ret = -EINVAL;
		break;
	}

	put_pf_dev_entry(pf_dev);
	vfree(bd);
	return ret;
}
static DEVICE_MFG_ATTR(eeprom_version, read_mfg_field,
		       SYSFS_MFG_EEPROM_VERSION);
static DEVICE_MFG_ATTR(product_name, read_mfg_field, SYSFS_MFG_PRODUCT_NAME);
static DEVICE_MFG_ATTR(board_rev, read_mfg_field, SYSFS_MFG_BOARD_REV);
static DEVICE_MFG_ATTR(board_serial, read_mfg_field, SYSFS_MFG_BOARD_SERIAL);
static DEVICE_MFG_ATTR(memory_size, read_mfg_field, SYSFS_MFG_MEMORY_SIZE);
static DEVICE_MFG_ATTR(part_num, read_mfg_field, SYSFS_MFG_PART_NUM);
static DEVICE_MFG_ATTR(mfg_part_num, read_mfg_field, SYSFS_MFG_M_PART_NUM);
static DEVICE_MFG_ATTR(mac_addr_count, read_mfg_field, SYSFS_MFG_MAC_ADDR_C);
static DEVICE_MFG_ATTR(mac_addr, read_mfg_field, SYSFS_MFG_MAC_ADDR);
static DEVICE_MFG_ATTR(mac_addr_n, read_mfg_field, SYSFS_MFG_MAC_ADDR_N);
static DEVICE_MFG_ATTR(active_state, read_mfg_field, SYSFS_MFG_ACTIVE_STATE);
static DEVICE_MFG_ATTR(fpga_config_mode, read_mfg_field, SYSFS_MFG_CONFIG_MODE);
static DEVICE_MFG_ATTR(mfg_date, read_mfg_field, SYSFS_MFG_M_DATE);
static DEVICE_MFG_ATTR(mfg_uuid, read_mfg_field, SYSFS_MFG_UUID);
static DEVICE_MFG_ATTR(pcie_id, read_mfg_field, SYSFS_MFG_PCIE_ID);
static DEVICE_MFG_ATTR(power_mode, read_mfg_field, SYSFS_MFG_POWER_MODE);
static DEVICE_MFG_ATTR(oem_id, read_mfg_field, SYSFS_MFG_OEM_ID);
static DEVICE_MFG_ATTR(mfg_capability, read_mfg_field, SYSFS_MFG_CAPABILITY);

const char *smi_repo_state_word(enum smi_repo_state state)
{
	switch (state) {
	case SMI_REPO_STATE_PRESENT:
		return "present";
	case SMI_REPO_STATE_EMPTY:
		return "empty";
	default:
		return "absent";
	}
}

static ssize_t sdr_repos_show(struct device *dev, struct device_attribute *da,
			      char *buf)
{
	struct pf_dev_struct *pf_dev = NULL;
	struct smi_repo_summary repos[SMI_REPO_CNT] = { 0 };
	ssize_t len = 0;
	int i, count;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);

	if (!pf_dev)
		return -ENODEV;

	count = read_sensor_repos(pf_dev, repos, ARRAY_SIZE(repos));
	for (i = 0; i < count; i++)
		if (repos[i].rid == SMI_REPO_FPT)
			smi_fpt_summary(&smi_legacy_card(pf_dev)->fpt,
					&repos[i]);

	for (i = 0; i < count; i++)
		len += sysfs_emit_at(buf, len, "%-12s %-8s %d\n",
				     smi_repo_name(repos[i].rid),
				     smi_repo_state_word(repos[i].state),
				     repos[i].state == SMI_REPO_STATE_PRESENT
					     ? repos[i].num_records
					     : repos[i].last_error);

	put_pf_dev_entry(pf_dev);
	return len;
}
static DEVICE_ATTR_RO(sdr_repos);

static ssize_t eeprom_size_show(struct device *dev, struct device_attribute *da,
				char *buf)
{
	struct pf_dev_struct *pf_dev = NULL;
	uint32_t extent;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	if (!pf_dev)
		return -ENODEV;

	if (!pf_dev->facts.present) {
		put_pf_dev_entry(pf_dev);
		return -ENODEV;
	}

	extent = pf_dev->facts.eeprom_bytes;
	put_pf_dev_entry(pf_dev);
	return sysfs_emit(buf, "%u\n", extent);
}
static DEVICE_ATTR_RO(eeprom_size);

static ssize_t fw_build_show(struct device *dev, struct device_attribute *da,
			     char *buf)
{
	struct pf_dev_struct *pf_dev = NULL;
	ssize_t ret;

	if (!dev || !da || !buf)
		return -EINVAL;

	pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	if (!pf_dev)
		return -ENODEV;

	if (!pf_dev->facts.present) {
		put_pf_dev_entry(pf_dev);
		return -ENODEV;
	}

	ret = sysfs_emit(buf, "%s\n", pf_dev->facts.build_tag);
	put_pf_dev_entry(pf_dev);
	return ret;
}
static DEVICE_ATTR_RO(fw_build);

static ssize_t boot_id_show(struct device *dev, struct device_attribute *da,
			    char *buf)
{
	struct pf_dev_struct *pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	uint32_t boot;

	if (!pf_dev)
		return -ENODEV;

	boot = pf_dev->facts.boot_id;
	put_pf_dev_entry(pf_dev);

	return sysfs_emit(buf, "%u\n", boot);
}
static DEVICE_ATTR_RO(boot_id);

static struct attribute *smi_common_attrs[] = {
	&dev_attr_dev_state.attr,
	&dev_attr_dev_name.attr,
	&dev_attr_smc_version.attr,
	&dev_attr_boot_source.attr,
	&dev_attr_boot_reason.attr,
	&dev_attr_health.attr,
	&dev_attr_locate.attr,
	&dev_attr_sdr_repos.attr,
	&dev_attr_eeprom_size.attr,
	&dev_attr_boot_id.attr,
	&dev_attr_logic_uuid.attr,
	&dev_attr_wire_gen.attr,
	&dev_attr_uapi.attr,
	&dev_attr_pcie_id.attr.attr,
	&dev_attr_fw_build.attr,

	&dev_attr_cmd_aborted_signal.attr,
	&dev_attr_cmd_aborted_quiesce.attr,
	&dev_attr_cmd_aborted_shutdown.attr,
	&dev_attr_cmd_aborted_nodev.attr,

	&dev_attr_eeprom_version.attr.attr,
	&dev_attr_product_name.attr.attr,
	&dev_attr_board_rev.attr.attr,
	&dev_attr_board_serial.attr.attr,
	&dev_attr_memory_size.attr.attr,
	&dev_attr_part_num.attr.attr,
	&dev_attr_mfg_part_num.attr.attr,
	&dev_attr_mac_addr_count.attr.attr,
	&dev_attr_mac_addr.attr.attr,
	&dev_attr_mac_addr_n.attr.attr,
	&dev_attr_active_state.attr.attr,
	&dev_attr_fpga_config_mode.attr.attr,
	&dev_attr_mfg_date.attr.attr,
	&dev_attr_mfg_uuid.attr.attr,
	&dev_attr_power_mode.attr.attr,
	&dev_attr_oem_id.attr.attr,
	&dev_attr_mfg_capability.attr.attr,

	NULL
};

static umode_t smi_common_attr_visible(struct kobject *kobj,
				       struct attribute *attr, int n)
{
	struct pf_dev_struct *pf_dev = smi_pf_dev_of(kobj_to_dev(kobj));

	if (!pf_dev || !pf_dev->facts.present)
		return (attr == &dev_attr_boot_id.attr ||
			attr == &dev_attr_fw_build.attr)
			       ? 0
			       : attr->mode;

	if (attr == &dev_attr_boot_id.attr)
		return pf_dev->facts.publishes ? attr->mode : 0;

	if (attr == &dev_attr_fw_build.attr)
		return pf_dev->facts.build_tag[0] ? attr->mode : 0;

	if (attr == &dev_attr_locate.attr)
		return pf_dev->facts.locates ? attr->mode : 0;

	return attr->mode;
}

static const struct attribute_group smi_common_group = {
	.attrs = smi_common_attrs,
	.is_visible = smi_common_attr_visible,
};

int register_sysfs(struct pf_dev_struct *pf_dev)
{
	struct device *dev;
	int ret;

	if (!pf_dev || !pf_dev->dev)
		return -EINVAL;

	dev = pf_dev->dev;

	ret = sysfs_create_group(&dev->kobj, &smi_common_group);
	if (ret)
		return ret;

	ret = smi_pub_files_create(pf_dev, smi_smc_desc(pf_dev->smc_ctx),
				   &smi_legacy_card(pf_dev)->pub_files);
	if (ret) {
		sysfs_remove_group(&dev->kobj, &smi_common_group);
		return ret;
	}

	return ret;
}

void remove_sysfs(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev || !pf_dev->dev)
		return;

	smi_pub_files_remove(pf_dev, &smi_legacy_card(pf_dev)->pub_files);
	sysfs_remove_group(&pf_dev->dev->kobj, &smi_common_group);
}
