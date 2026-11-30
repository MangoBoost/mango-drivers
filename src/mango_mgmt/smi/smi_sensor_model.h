/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_SENSOR_MODEL_H
#define SMI_SENSOR_MODEL_H

#include <linux/types.h>

#include "contract/smi/smi_abi.h"

#define SMI_SENSOR_NAME_MAX (32)
#define SMI_FIELD_BYTES (64)

#define SMI_SENSOR_LEGACY_NA 0x7F

static inline bool smi_status_denies_value(uint8_t status)
{
	return (status == SMI_SENSOR_STATUS_NOT_PRESENT) ||
	       (status == SMI_SENSOR_STATUS_NO_DATA);
}

struct smi_sensor {
	uint8_t rid;
	uint8_t id;
	uint8_t status;
	uint8_t mask;
	uint8_t kind;
	int8_t unit_exp;
	char name[SMI_SENSOR_NAME_MAX];
	s64 value;
	s64 avg;
	s64 max;
	s64 thr[SMI_THR_CNT];
};

struct smi_board_entry {
	uint8_t len;
	uint8_t bytes[SMI_FIELD_BYTES];
};

struct smi_board {
	struct smi_board_entry f[SMI_BOARD_FIELD_END];
};

enum smi_repo_kind {
	SmiRepoKind_Records = 0,
	SmiRepoKind_BdInfo,
	SmiRepoKind_Fpt,
	SmiRepoKind_Max,
};

enum smi_repo_state {
	SMI_REPO_STATE_ABSENT = 0,
	SMI_REPO_STATE_EMPTY,
	SMI_REPO_STATE_PRESENT,
};

struct smi_repo_desc {
	uint8_t rid;
	uint8_t kind;
	const char *name;
	bool optional;
};

struct smi_repo {
	uint8_t rid;
	uint8_t num_records;
	unsigned long last_update;
	bool have_values;
	enum smi_repo_state state;
	int last_error;
	bool fail_logged;
	void *block;
	union {
		struct smi_sensor *sensors;
		struct smi_board *board;
	};
};

#define SMI_X_REPO_COUNT(name, rid) +1
#define SMI_REPO_CNT (0 SMI_REPO_LIST(SMI_X_REPO_COUNT))

struct smi_repo_summary {
	uint8_t rid;
	uint8_t num_records;
	enum smi_repo_state state;
	int last_error;
};

struct device;

void smi_repo_free_payload(struct device *dev, struct smi_repo *repo);
struct smi_sensor *smi_repo_records(const struct smi_repo *repo);

const struct smi_repo_desc *smi_repo_by_rid(uint8_t rid);
const struct smi_repo_desc *smi_repo_by_index(size_t i);
const char *smi_repo_name(uint8_t rid);

#endif
