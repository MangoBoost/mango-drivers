// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/err.h>
#include <linux/slab.h>

#include "mango_page_alloc.h"

#if defined(__has_include)
#if __has_include(<net/page_pool/helpers.h>)
#include <net/page_pool/helpers.h>
#define MANGO_PAGE_ALLOC_BACKEND_PP 1
#elif __has_include(<net/page_pool.h>)
#include <net/page_pool.h>
#ifdef PP_FLAG_PAGE_FRAG
#define MANGO_PAGE_ALLOC_BACKEND_PP 1
#endif
#endif
#endif

#ifdef MANGO_PAGE_ALLOC_BACKEND_PP

struct mango_page_alloc {
	struct page_pool *pp;
};

struct mango_page_alloc *mango_page_alloc_create(unsigned int pool_size,
						 int nid)
{
	struct page_pool_params params = {
#ifdef PP_FLAG_PAGE_FRAG
		.flags = PP_FLAG_PAGE_FRAG,
#endif
		.order = 0,
		.pool_size = pool_size,
		.nid = nid,
	};
	struct mango_page_alloc *pa;
	struct page_pool *pp;

	pa = kzalloc(sizeof(*pa), GFP_KERNEL);
	if (!pa)
		return ERR_PTR(-ENOMEM);

	pp = page_pool_create(&params);
	if (IS_ERR(pp)) {
		kfree(pa);
		return ERR_CAST(pp);
	}

	pa->pp = pp;
	return pa;
}

void mango_page_alloc_destroy(struct mango_page_alloc *pa)
{
	if (!pa)
		return;
	if (pa->pp)
		page_pool_destroy(pa->pp);
	kfree(pa);
}

struct page *mango_page_alloc_frag(struct mango_page_alloc *pa,
				   unsigned int *offset, unsigned int size,
				   gfp_t gfp)
{
	return page_pool_alloc_frag(pa->pp, offset, size, gfp);
}

void mango_page_alloc_put_page(struct mango_page_alloc *pa, struct page *page,
			       bool allow_direct)
{
	page_pool_put_full_page(pa->pp, page, allow_direct);
}

void mango_page_alloc_skb_mark_for_recycle(struct sk_buff *skb)
{
	skb_mark_for_recycle(skb);
}

#else

#include <linux/gfp.h>
#include <linux/mm.h>

struct mango_page_alloc {
	struct page_frag frag;
};

struct mango_page_alloc *mango_page_alloc_create(unsigned int pool_size,
						 int nid)
{
	struct mango_page_alloc *pa;

	(void)pool_size;
	(void)nid;

	pa = kzalloc(sizeof(*pa), GFP_KERNEL);
	if (!pa)
		return ERR_PTR(-ENOMEM);
	return pa;
}

void mango_page_alloc_destroy(struct mango_page_alloc *pa)
{
	if (!pa)
		return;
	if (pa->frag.page)
		put_page(pa->frag.page);
	kfree(pa);
}

struct page *mango_page_alloc_frag(struct mango_page_alloc *pa,
				   unsigned int *offset, unsigned int size,
				   gfp_t gfp)
{
	if (unlikely(!skb_page_frag_refill(size, &pa->frag, gfp)))
		return NULL;

	*offset = pa->frag.offset;
	get_page(pa->frag.page);
	pa->frag.offset += size;
	return pa->frag.page;
}

void mango_page_alloc_put_page(struct mango_page_alloc *pa, struct page *page,
			       bool allow_direct)
{
	(void)pa;
	(void)allow_direct;
	put_page(page);
}

void mango_page_alloc_skb_mark_for_recycle(struct sk_buff *skb)
{
	(void)skb;
}

#endif
