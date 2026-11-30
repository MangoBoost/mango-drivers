/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_SOCKET_TTY_H_
#define _MANGO_MGMT_SOCKET_TTY_H_

struct file_operations;

int mango_mgmt_socket_tty_init(void);
void mango_mgmt_socket_tty_exit(void);

const struct file_operations *mango_mgmt_socket_tty_fops(void);

#endif
