/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef MANGO_MGMT_ETHPORT_DCMAC_H
#define MANGO_MGMT_ETHPORT_DCMAC_H

#include <linux/bits.h>

#include "ethport_internal.h"

#define MGMT_DCMAC_REVISION_KNOWN 1
#define MGMT_DCMAC_PORT_BLOCK(mac_port) (0x1000 * ((mac_port) + 1))
#define MGMT_DCMAC_CLIENTS 6

#define MGMT_DCMAC_TICK_RX 0x0F4
#define MGMT_DCMAC_TICK_TX 0x0FC
#define MGMT_DCMAC_CYCLES_RX 0x508
#define MGMT_DCMAC_CYCLES_TX 0x2C8
#define MGMT_DCMAC_CYCLES_WIDTH 46
#define MGMT_DCMAC_MODE_RX 0x044
#define MGMT_DCMAC_MODE_TX 0x040
#define MGMT_DCMAC_RX_BY_REG BIT(11)
#define MGMT_DCMAC_TX_BY_REG BIT(4)

#define MGMT_DCMAC_NO_ANSWER 0x0BAD0BAD
#define MGMT_DCMAC_WAIT_US 10000

u64 mango_mgmt_dcmac_pick_delay(
	const struct mango_mgmt_dcmac_unit units[MGMT_ETHPORT_NDIR],
	u64 now_ns);
bool mango_mgmt_dcmac_answered(u32 low_word, u32 high_word, u8 width);
enum mango_mgmt_dcmac_verdict
mango_mgmt_dcmac_judge(struct mango_mgmt_dcmac_unit *unit,
		       const struct mango_mgmt_dcmac_obs *obs);
void mango_mgmt_dcmac_account(struct mango_mgmt_ethport *port,
			      enum mango_mgmt_ethport_dir dir,
			      enum mango_mgmt_dcmac_verdict verdict,
			      u64 span_max_ns, bool fec_live);

#endif
