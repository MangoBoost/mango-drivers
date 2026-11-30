/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Derived from the kernel-address path of drivers/vhost/vringh.c (GPL-2.0).
 *
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_VRING_HOST_H_
#define _MANGO_MGMT_VRING_HOST_H_

#include <linux/types.h>
#include <linux/uio.h>
#include <linux/virtio_ring.h>

struct mango_mgmt_kiov {
	struct kvec *iov;
	size_t consumed;
	unsigned int i, used, max_num;
};

struct mango_mgmt_vrh {
	struct vring vring;
	bool little_endian;
	u16 last_avail_idx;
	u16 used_idx;
	void (*notify)(struct mango_mgmt_vrh *vrh);
};

int mango_mgmt_vrh_init(struct mango_mgmt_vrh *vrh, u64 features,
			const struct vring *vring,
			void (*notify)(struct mango_mgmt_vrh *vrh));

int mango_mgmt_vrh_getdesc(struct mango_mgmt_vrh *vrh,
			   struct mango_mgmt_kiov *riov,
			   struct mango_mgmt_kiov *wiov, u16 *head);

void mango_mgmt_vrh_abandon(struct mango_mgmt_vrh *vrh);

void mango_mgmt_vrh_complete(struct mango_mgmt_vrh *vrh, u16 head, u32 len);

bool mango_mgmt_vrh_need_notify(struct mango_mgmt_vrh *vrh);

static inline void mango_mgmt_vrh_notify(struct mango_mgmt_vrh *vrh)
{
	if (vrh->notify)
		vrh->notify(vrh);
}

int mango_mgmt_kiov_init(struct mango_mgmt_kiov *kiov, unsigned int num,
			 gfp_t gfp);
void mango_mgmt_kiov_cleanup(struct mango_mgmt_kiov *kiov);

#endif
