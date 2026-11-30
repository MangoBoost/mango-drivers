// SPDX-License-Identifier: GPL-2.0
/*
 * Parts derived from the Linux kernel's mm/hugetlb.c
 * (C) Nadia Yvette Chambers, April 2004
 * and arch/x86/mm/hugetlbpage.c
 * Copyright (C) 2002, Rohit Seth <rohit.seth@intel.com>
 *
 * Copyright (c) 2022-2023, MangoBoost, Inc. All rights reserved.
 */

#include <mango_compat/mm.h>

#include "hugetlb.h"

#ifndef __aarch64__

static int __pmd_huge(pmd_t pmd)
{
	return !pmd_none(pmd) &&
	       (pmd_val(pmd) & (_PAGE_PRESENT | _PAGE_PSE)) != _PAGE_PRESENT;
}

static int __pud_huge(pud_t pud)
{
	return !!(pud_val(pud) & _PAGE_PSE);
}

static pte_t *mango_hugetlb_huge_pte(struct mm_struct *mm, unsigned long addr,
				     unsigned long sz)
{
	pgd_t *pgd;
	p4d_t *p4d;
	pud_t *pud;
	pmd_t *pmd;

	pgd = pgd_offset(mm, addr);
	if (!pgd_present(*pgd))
		return NULL;

	p4d = p4d_offset(pgd, addr);
	if (!p4d_present(*p4d))
		return NULL;

	pud = pud_offset(p4d, addr);
	if (sz != PUD_SIZE && pud_none(*pud))
		return NULL;

	if (__pud_huge(*pud) || !pud_present(*pud))
		return (pte_t *)pud;

	pmd = pmd_offset(pud, addr);
	if (sz != PMD_SIZE && pmd_none(*pmd))
		return NULL;

	if (__pmd_huge(*pmd) || !pmd_present(*pmd))
		return (pte_t *)pmd;

	return NULL;
}

static bool mango_hugetlb_walk(struct mango_hugetlb_walk *walk,
			       struct vm_area_struct *vma)
{
	struct mm_struct *mm = vma->vm_mm;
	struct hstate *h = hstate_vma(vma);
	unsigned long hmask = huge_page_mask(h);
	unsigned long hsize = huge_page_size(h);
	unsigned long vaddr;
	phys_addr_t paddr;
	u64 frame;
	pte_t *pte;

	vaddr = vma->vm_start;
	while (vaddr != vma->vm_end) {
		pte = mango_hugetlb_huge_pte(mm, vaddr & hmask, hsize);
		if (!pte || !pte_present(*pte))
			return true;

		frame = pte_pfn(*pte) + ((vaddr & ~hmask) >> PAGE_SHIFT);
		paddr = frame << PAGE_SHIFT;

		if (!walk->cb(walk->cb_data, vaddr, paddr, pte_page(*pte)))
			return false;

		vaddr += hsize;
	}

	return true;
}

void mango_hugetlb_traverse(struct mango_hugetlb_walk *walk,
			    struct task_struct *task)
{
	struct mm_struct *mm = task->mm;
	struct vm_area_struct *vma;

	MANGO_COMPAT_VMA_ITER(mas, mm);

	if (!walk->cb) {
		pr_err("missing hugetlb walk callback?\n");
		return;
	}

	mmap_read_lock(mm);

	mango_compat_for_each_vma (mas, mm, vma) {
		if (is_vm_hugetlb_page(vma) && !mango_hugetlb_walk(walk, vma))
			break;
	}

	mmap_read_unlock(mm);
}

struct mango_walk_data {
	struct device *dev;
	struct page *page;
	uint64_t vaddr;
	size_t size;
};

static bool cb_find_hugetlb(void *data, unsigned long vaddr, phys_addr_t paddr,
			    struct page *page)
{
	struct mango_walk_data *walk = data;

	if (walk->page)
		return false;

	if ((walk->vaddr & ~(walk->size - 1)) == vaddr) {
		dev_dbg(walk->dev, "vaddr 0x%lx paddr 0x%llx", vaddr, paddr);
		walk->page = page;
		return false;
	}

	return true;
}

static int mango_hugetlb_map_user(struct mango_core_dev *core,
				  void __user *data, size_t size,
				  uint64_t *addr)
{
	struct device *dev = core->dev;
	struct mango_hugetlb_walk walk;
	struct mango_walk_data walk_data;
	int err = -ENOENT;

	if (size == 0 || addr == NULL)
		return -EINVAL;

	walk_data.vaddr = (uint64_t)data;
	walk_data.size = size;
	walk_data.page = NULL;
	walk_data.dev = dev;

	walk.dev = dev;
	walk.cb = cb_find_hugetlb;
	walk.cb_data = &walk_data;

	mango_hugetlb_traverse(&walk, current);

	if (walk_data.page) {
		*addr = dma_map_page(dev, walk_data.page, 0, size,
				     DMA_BIDIRECTIONAL);
		if (*addr != DMA_MAPPING_ERROR)
			err = 0;
	}

	return err;
}

static int mango_hugetlb_unmap_user(struct mango_core_dev *core, uint64_t addr,
				    size_t size)
{
	struct device *dev = core->dev;

	if (size == 0)
		return -EINVAL;

	dma_unmap_page(dev, addr, size, DMA_BIDIRECTIONAL);

	return 0;
}

long mango_hugetlb_ioctl(struct mango_core_dev *core, unsigned int cmd,
			 unsigned long arg)
{
	struct mango_ioctl_hugetlb hugetlb;
	long err = 0L;

	switch (cmd) {
	case MANGO_IOCTL_HUGETLB_MAP:
		if (copy_from_user(&hugetlb,
				   (struct mango_ioctl_hugetlb __user *)arg,
				   sizeof(hugetlb)))
			return -EFAULT;

		err = mango_hugetlb_map_user(core, hugetlb.data, hugetlb.size,
					     &hugetlb.addr);
		if (err < 0)
			return err;

		if (copy_to_user((struct mango_ioctl_hugetlb __user *)arg,
				 &hugetlb, sizeof(hugetlb)))
			return -EFAULT;

		break;
	case MANGO_IOCTL_HUGETLB_UNMAP:
		if (copy_from_user(&hugetlb,
				   (struct mango_ioctl_hugetlb __user *)arg,
				   sizeof(hugetlb)))
			return -EFAULT;

		err = mango_hugetlb_unmap_user(core, hugetlb.addr,
					       hugetlb.size);

		break;
	default:
		return -ENOTTY;
	}

	return err;
}

#endif
