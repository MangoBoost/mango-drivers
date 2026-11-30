/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_PAGE_ALLOC_H_
#define _MANGO_PAGE_ALLOC_H_

#include <linux/types.h>
#include <linux/skbuff.h>

struct mango_page_alloc;

struct mango_page_alloc *mango_page_alloc_create(unsigned int pool_size,
						 int nid);

void mango_page_alloc_destroy(struct mango_page_alloc *pa);

struct page *mango_page_alloc_frag(struct mango_page_alloc *pa,
				   unsigned int *offset, unsigned int size,
				   gfp_t gfp);

void mango_page_alloc_put_page(struct mango_page_alloc *pa, struct page *page,
			       bool allow_direct);

void mango_page_alloc_skb_mark_for_recycle(struct sk_buff *skb);

#endif
