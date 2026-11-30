// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_SENSOR_H
#define SMI_SENSOR_H

#include "contract/smi/smi_abi_v2_kernel.h"
#include "smi_api.h"
#include "smi_sensor_model.h"

#define SENSOR_REFRESH_TIMEOUT_MS 1000

struct pf_dev_struct;

int wait_sensor_service_ready(struct pf_dev_struct *pf_dev);
int discover_sensors(struct pf_dev_struct *pf_dev, int *empty_sdr_count);
void delete_sensors(struct pf_dev_struct *pf_dev);

int read_sensor_record(struct pf_dev_struct *pf_dev, uint8_t rid, int sid,
		       struct smi_sensor *out);
int read_sensor_kind(struct pf_dev_struct *pf_dev, uint8_t rid, uint8_t kind,
		     struct smi_sensor *out);
int read_sensor_record_at(struct pf_dev_struct *pf_dev, uint8_t rid, int index,
			  struct smi_sensor *out);
int read_sensor_fresh(struct pf_dev_struct *pf_dev, uint8_t rid, int sid,
		      struct smi_sensor *out, bool *fresh);
int read_sensor_repos(struct pf_dev_struct *pf_dev,
		      struct smi_repo_summary *out, int max);

int smi_scale_pow10(s64 val, int from, int to, s64 *out);

int read_thermal_sensors(struct pf_dev_struct *pf_dev, bool *fresh);

int smi_card_fact(struct pf_dev_struct *pf_dev, enum smi_card_item item,
		  s64 *value);

int read_qsfp_sensor(struct pf_dev_struct *pf_dev, int channel, long *val,
		     uint8_t *status, bool *fresh, uint8_t *num_links);

int read_board_info(struct pf_dev_struct *pf_dev, struct smi_board *bd_info);

int smi_pf_dev_board_info(struct pf_dev_struct *pf_dev,
			  enum smi_board_info type, u8 *buf, size_t len);
int smi_pf_dev_sensor(struct pf_dev_struct *pf_dev, enum smi_sensor_type type,
		      struct smi_sensor_report *out);
int smi_pf_dev_qsfp(struct pf_dev_struct *pf_dev, u8 link,
		    struct smi_qsfp_status *status, u8 *num_links);

#endif
