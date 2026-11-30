/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_MM_H_
#define _MANGO_COMPAT_MM_H_

#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>

#ifdef MANGO_COMPAT_MM_HAS_MAPLE_TREE
#include <linux/maple_tree.h>
#define MANGO_COMPAT_VMA_ITER(name, mm) MA_STATE(name, &(mm)->mm_mt, 0, 0)
#define mango_compat_for_each_vma(name, mm, vma)                               \
	mas_for_each(&name, vma, ULONG_MAX)
#else
#define MANGO_COMPAT_VMA_ITER(name, mm)                                        \
	struct mm_struct *__mango_vma_mm_##name = (mm)
#define mango_compat_for_each_vma(name, mm, vma)                               \
	for (vma = __mango_vma_mm_##name->mmap; vma; vma = vma->vm_next)
#endif

static inline long mango_compat_get_user_pages_remote(
	struct task_struct *tsk, struct mm_struct *mm, unsigned long start,
	unsigned long nr_pages, unsigned int gup_flags, struct page **pages,
	int *locked)
{
	(void)tsk;
#ifdef MANGO_COMPAT_GUP_REMOTE_TAKES_VMAS
	return get_user_pages_remote(mm, start, nr_pages, gup_flags, pages,
				     NULL, locked);
#else
	return get_user_pages_remote(mm, start, nr_pages, gup_flags, pages,
				     locked);
#endif
}

static inline unsigned long
mango_compat_mm_get_unmapped_area(struct file *filp, unsigned long addr,
				  unsigned long len, unsigned long pgoff,
				  unsigned long flags)
{
#ifndef MANGO_COMPAT_HAS_MM_GET_UNMAPPED_AREA
	if (!current->mm->get_unmapped_area)
		return -ENOSYS;

	return current->mm->get_unmapped_area(filp, addr, len, pgoff, flags);
#elif defined(MANGO_COMPAT_MM_GET_UNMAPPED_AREA_TAKES_MM)
	return mm_get_unmapped_area(current->mm, filp, addr, len, pgoff, flags);
#else
	return mm_get_unmapped_area(filp, addr, len, pgoff, flags);
#endif
}

#endif
