// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2022-2023, MangoBoost, Inc. All rights reserved.
 */

#include "mmap.h"

static inline u64 mango_mmap_type_to_addr(struct mango_core_dev *core,
					  mango_mmap_type type)
{
	switch (type) {
	case MANGO_MMAP_REGMAP_0:
		return mango_core_bar_addr(core, MANGO_PCIE_BAR2);
	case MANGO_MMAP_REGMAP_1:
		return mango_core_bar_addr(core, MANGO_PCIE_BAR4);
	default:
		return 0;
	}
}

static inline u64 mango_mmap_type_to_size(struct mango_core_dev *core,
					  mango_mmap_type type)
{
	switch (type) {
	case MANGO_MMAP_REGMAP_0:
		return mango_core_bar_size(core, MANGO_PCIE_BAR2);
	case MANGO_MMAP_REGMAP_1:
		return mango_core_bar_size(core, MANGO_PCIE_BAR4);
	default:
		return 0;
	}
}

loff_t mango_core_lseek_handler(struct mango_core_dev *core, loff_t offset,
				int whence)
{
	mango_mmap_type type = MANGO_MMAP_OFFSET_TO_TYPE(offset);

	switch (whence) {
	case SEEK_CUR: {
		u64 addr = mango_mmap_type_to_addr(core, type);
		if (!addr) {
			dev_err(core->dev,
				"Unable to find the regmap for type (%u)",
				type);
			return -EINVAL;
		}
		return addr;
	}
	case SEEK_END: {
		u64 size = mango_mmap_type_to_size(core, type);
		if (!size) {
			dev_err(core->dev,
				"Unable to find the regmap for type (%u)",
				type);
			return -EINVAL;
		}
		return size;
	}
	default:
		dev_err(core->dev, "Unsupported lseek whence (%u)", whence);
		return -EINVAL;
	}
}

int mango_core_mmap_handler(struct mango_core_dev *core,
			    struct vm_area_struct *vma)
{
	mango_mmap_type type =
		MANGO_MMAP_OFFSET_TO_TYPE(vma->vm_pgoff << PAGE_SHIFT);

	switch (type) {
	case MANGO_MMAP_REGMAP_0:
	case MANGO_MMAP_REGMAP_1: {
		uint64_t addr = mango_mmap_type_to_addr(core, type);
		u64 size = mango_mmap_type_to_size(core, type);
		unsigned long off = vma->vm_pgoff &
				    ~((unsigned long)MANGO_MMAP_TYPE_MASK
				      << (MANGO_MMAP_TYPE_OFFSET - PAGE_SHIFT));

		if (!addr) {
			dev_err(core->dev,
				"Unable to find the regmap for type (%u)",
				type);
			return -EINVAL;
		}

		if (off ||
		    (size && vma->vm_end - vma->vm_start > PAGE_ALIGN(size))) {
			dev_err(core->dev,
				"Regmap type (%u): mapping of 0x%lx bytes at page offset 0x%lx exceeds the 0x%llx byte window",
				type, vma->vm_end - vma->vm_start, off, size);
			return -EINVAL;
		}

		if (!(vma->vm_flags & VM_MAYSHARE)) {
			dev_err(core->dev, "Regmap requires a shared mapping");
			return -EINVAL;
		}

		if (core->verbose)
			dev_info(core->dev,
				 "Regmap: paddr(0x%llx), size(0x%zx)", addr,
				 vma->vm_end - vma->vm_start);

		return io_remap_pfn_range(vma, vma->vm_start,
					  addr >> PAGE_SHIFT,
					  vma->vm_end - vma->vm_start,
					  pgprot_device(vma->vm_page_prot));
	}
	default:
		return -EINVAL;
	}
}
