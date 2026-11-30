// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/highmem.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include "pa-kiov.h"

size_t mango_mgmt_kiov_total_len(const struct mango_mgmt_kiov *kiov)
{
	size_t total = 0;
	unsigned int i;

	for (i = kiov->i; i < kiov->used; i++)
		total += kiov->iov[i].iov_len;
	return total;
}

static inline void kiov_maybe_advance(struct mango_mgmt_kiov *kiov)
{
	if (!kiov->iov[kiov->i].iov_len) {
		kiov->iov[kiov->i].iov_len = kiov->consumed;
		kiov->iov[kiov->i].iov_base -= kiov->consumed;
		kiov->consumed = 0;
		kiov->i++;
	}
}

ssize_t mango_mgmt_pa_kiov_to_buf(void *buf, struct mango_mgmt_kiov *kiov,
				  size_t len)
{
	size_t remaining = len;
	u8 *dst = buf;

	while (kiov->i < kiov->used && remaining > 0) {
		while (kiov->iov[kiov->i].iov_len > 0 && remaining > 0) {
			unsigned long pfn =
				(unsigned long)(((phys_addr_t)kiov->iov[kiov->i]
							 .iov_base) >>
						PAGE_SHIFT);
			phys_addr_t page_offset;
			size_t chunk;
			struct page *page;
			void *virt;

			if (!pfn_valid(pfn))
				return len - remaining;

			page_offset =
				((phys_addr_t)kiov->iov[kiov->i].iov_base) &
				~PAGE_MASK;
			chunk = min_t(size_t, kiov->iov[kiov->i].iov_len,
				      min_t(size_t, remaining,
					    PAGE_SIZE - page_offset));
			page = pfn_to_page(pfn);
			virt = kmap_local_page(page);
			memcpy(dst, (u8 *)virt + page_offset, chunk);
			kunmap_local(virt);

			dst += chunk;
			remaining -= chunk;
			kiov->consumed += chunk;
			kiov->iov[kiov->i].iov_len -= chunk;
			kiov->iov[kiov->i].iov_base += chunk;
		}
		kiov_maybe_advance(kiov);
	}
	return len - remaining;
}

ssize_t mango_mgmt_pa_kiov_from_buf(struct mango_mgmt_kiov *kiov,
				    const void *buf, size_t len)
{
	size_t remaining = len;
	const u8 *src = buf;

	while (kiov->i < kiov->used && remaining > 0) {
		while (kiov->iov[kiov->i].iov_len > 0 && remaining > 0) {
			unsigned long pfn =
				(unsigned long)(((phys_addr_t)kiov->iov[kiov->i]
							 .iov_base) >>
						PAGE_SHIFT);
			phys_addr_t page_offset;
			size_t chunk;
			struct page *page;
			void *virt;

			if (!pfn_valid(pfn))
				return len - remaining;

			page_offset =
				((phys_addr_t)kiov->iov[kiov->i].iov_base) &
				~PAGE_MASK;
			chunk = min_t(size_t, kiov->iov[kiov->i].iov_len,
				      min_t(size_t, remaining,
					    PAGE_SIZE - page_offset));
			page = pfn_to_page(pfn);
			virt = kmap_local_page(page);
			memcpy((u8 *)virt + page_offset, src, chunk);
			kunmap_local(virt);

			src += chunk;
			remaining -= chunk;
			kiov->consumed += chunk;
			kiov->iov[kiov->i].iov_len -= chunk;
			kiov->iov[kiov->i].iov_base += chunk;
		}
		kiov_maybe_advance(kiov);
	}
	return len - remaining;
}
