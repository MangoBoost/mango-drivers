// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/string.h>

#include "smi_sensor_model.h"

#define SMI_REPO_ROW_TEMP SmiRepoKind_Records, "temperature", false
#define SMI_REPO_ROW_VOLTAGE SmiRepoKind_Records, "voltage", false
#define SMI_REPO_ROW_CURRENT SmiRepoKind_Records, "current", false
#define SMI_REPO_ROW_POWER SmiRepoKind_Records, "power", false
#define SMI_REPO_ROW_TOTAL_POWER SmiRepoKind_Records, "total-power", false
#define SMI_REPO_ROW_BOARD_INFO SmiRepoKind_BdInfo, "board-info", false
#define SMI_REPO_ROW_FPT SmiRepoKind_Fpt, "fpt", false
#define SMI_REPO_ROW_CARD SmiRepoKind_Records, "card", true
#define SMI_REPO_ROW_QSFP SmiRepoKind_Records, "qsfp", true

#define SMI_X(name, rid) { (rid), SMI_REPO_ROW_##name },
static const struct smi_repo_desc smi_repos[] = { SMI_REPO_LIST(SMI_X) };
#undef SMI_X

const struct smi_repo_desc *smi_repo_by_rid(uint8_t rid)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(smi_repos); i++)
		if (smi_repos[i].rid == rid)
			return &smi_repos[i];

	return NULL;
}

const struct smi_repo_desc *smi_repo_by_index(size_t i)
{
	BUILD_BUG_ON(ARRAY_SIZE(smi_repos) != SMI_REPO_CNT);

	if (i >= ARRAY_SIZE(smi_repos))
		return NULL;

	return &smi_repos[i];
}

const char *smi_repo_name(uint8_t rid)
{
	const struct smi_repo_desc *desc = smi_repo_by_rid(rid);

	return desc ? desc->name : "unknown";
}

struct smi_sensor *smi_repo_records(const struct smi_repo *repo)
{
	const struct smi_repo_desc *desc =
		repo ? smi_repo_by_rid(repo->rid) : NULL;

	return (desc && (desc->kind == SmiRepoKind_Records)) ? repo->sensors
							     : NULL;
}

void smi_repo_free_payload(struct device *dev, struct smi_repo *repo)
{
	if (!dev || !repo)
		return;

	if (repo->block) {
		devm_kfree(dev, repo->block);
		repo->block = NULL;
	}

	repo->sensors = NULL;
	repo->num_records = 0;
}
