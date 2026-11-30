/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */
#ifndef MANGO_DEV_H
#define MANGO_DEV_H

#include <linux/pci.h>

int mango_dev_register(struct pci_dev *pdev, u32 hw_id, const char *role);

void mango_dev_unregister(struct pci_dev *pdev);

struct mango_dev_health_detail {
	const char *source;
	const char *src_aux;
	u64 code;
	bool has_code;
	const struct mango_dev_dump_section *attach;
};

#define MANGO_DEV_DUMP_MAX_KEYS 8
#define MANGO_DEV_DUMP_CHUNK_MAX 2048

struct mango_dev_dump_chunk {
	u64 keys[MANGO_DEV_DUMP_MAX_KEYS];
	const void *data;
	u32 len;
};

struct mango_dev_dump_section {
	const char *name;
	u32 nhdr;
	const char *hdr_keys[MANGO_DEV_DUMP_MAX_KEYS];
	u64 hdr_vals[MANGO_DEV_DUMP_MAX_KEYS];
	u32 nchunk_keys;
	const char *chunk_keys[MANGO_DEV_DUMP_MAX_KEYS];
	const char *data_key;
	u32 nchunks;
	const struct mango_dev_dump_chunk *chunks;
};

bool mango_dev_report_health(u16 domain, u8 bus, const char *reason,
			     const struct mango_dev_health_detail *detail);
int mango_dev_request_thermal_remove(u16 domain, u8 bus, const char *reason);

struct mango_dev;
struct mango_dev *mango_dev_reset_fence(struct device *dev);
void mango_dev_reset_unfence(struct mango_dev *hw);

struct mango_dev_card_ops {
	bool (*card_busy)(struct device *dev);
};

int mango_dev_register_mmio(struct device *dev, const char *role);
void mango_dev_unregister_mmio(struct device *dev);

struct mango_dev_reset_ops {
	u64 (*park_seq_now)(void);
	void (*reclaim_fenced)(u16 domain, u8 bus, u64 park_seq_limit);
};
void mango_dev_set_reset_ops(const struct mango_dev_reset_ops *ops);

int mango_dev_init(const struct mango_dev_card_ops *cards);
void mango_dev_exit(void);
void mango_dev_stop_works(void);

#endif
