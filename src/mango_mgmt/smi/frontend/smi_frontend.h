// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_FRONTEND_H
#define SMI_FRONTEND_H

#include <linux/hwmon.h>
#include <linux/types.h>

struct device;
struct file_operations;
struct pf_dev_struct;

enum smi_uapi_id {
	SMI_UAPI_AUTO = 0,
	SMI_UAPI_LEGACY = 1,
};

enum smi_face_found {
	SMI_FACE_FOUND_ALL = 0,
	SMI_FACE_FOUND_MISSING,
	SMI_FACE_FOUND_BROKEN,
};

struct smi_face_ops {
	const struct file_operations *fops;
	umode_t node_mode;
	int (*present)(struct pf_dev_struct *pf_dev);
	void (*leave)(struct pf_dev_struct *pf_dev);
	void (*unpresent)(struct pf_dev_struct *pf_dev);
};

struct smi_frontend_ops {
	enum smi_uapi_id id;
	const char *name;
	bool (*pairs)(const struct pf_dev_struct *pf_dev);
	int (*hwmon_register)(struct device *dev, struct pf_dev_struct *pf_dev);
	int (*chan_resolve)(struct pf_dev_struct *pf_dev,
			    enum hwmon_sensor_types type, int channel,
			    uint8_t *rid, uint8_t *id);
	const struct smi_face_ops *face;
	int (*mod_init)(void);
	void (*mod_exit)(void);
};

struct device *smi_frontend_hwmon(const struct pf_dev_struct *pf_dev);
void *smi_frontend_priv(const struct pf_dev_struct *pf_dev);

const struct smi_frontend_ops *smi_frontend_of(enum smi_uapi_id id);

const struct smi_frontend_ops *
smi_frontend_paired(const struct pf_dev_struct *pf_dev);

enum smi_uapi_id smi_uapi_wanted(const struct pf_dev_struct *pf_dev);

int smi_frontend_bind(struct pf_dev_struct *pf_dev, enum smi_uapi_id id);

int smi_frontend_bound(struct pf_dev_struct *pf_dev,
		       const struct smi_frontend_ops *ops, struct device *hwmon,
		       void *priv);

int smi_frontend_chan_resolve(struct pf_dev_struct *pf_dev,
			      enum hwmon_sensor_types type, int channel,
			      uint8_t *rid, uint8_t *id);

int smi_frontend_module_init(void);
void smi_frontend_module_exit(void);

int smi_frontend_present(struct pf_dev_struct *pf_dev, enum smi_uapi_id want);

void smi_frontend_leave(struct pf_dev_struct *pf_dev);

void smi_frontend_unpresent(struct pf_dev_struct *pf_dev);

const char *smi_frontend_name(const struct pf_dev_struct *pf_dev);

#endif
