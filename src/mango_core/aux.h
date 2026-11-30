// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_CORE_AUX_H_
#define _MANGO_CORE_AUX_H_

#include "export.h"

const char *mango_aux_type_name(enum mango_aux_type type);

struct mango_aux_dev *mango_aux_dev_alloc(struct mango_core_dev *core,
					  int aux_id, u16 idx);
void mango_aux_dev_free(struct mango_aux_dev *aux);

struct mango_aux_dev *mango_core_aux_get_ref(struct mango_core_dev *,
					     enum mango_aux_type);
void mango_core_aux_put_ref(struct mango_aux_dev *);

#endif
