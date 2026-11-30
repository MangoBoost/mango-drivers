// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include "../dma.h"

const struct mango_core_pfetch_csr mango_core_qdma_pfetch_csr = {
	.bar = 0,
	.set_off = 0x1408,
	.get_off = 0x140c,
	.tag_bits = 7,
};
