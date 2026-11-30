/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_RPC_H
#define SMI_RPC_H

#include <linux/types.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_uapi_v2.h"
#include "smi_verb.h"

struct pf_dev_struct;
struct smi_file;
struct smi_pub_layout;
struct smi_transport;

int smi_verb_call(struct pf_dev_struct *pf_dev, const struct smi_verb_req *req,
		  struct smi_verb_ans *ans);

bool smi_verb_record(struct pf_dev_struct *pf_dev, uint16_t opcode,
		     struct smi_desc_verb *out);

const struct smi_desc_port *smi_desc_port_records(struct pf_dev_struct *pf_dev,
						  uint32_t *cnt);

uint32_t smi_verb_cap(struct pf_dev_struct *pf_dev, uint16_t opcode);

int smi_verb_run(struct pf_dev_struct *pf_dev, const struct smi_verb_req *req,
		 struct smi_verb_ans *ans);

int smi_pub_section_len(struct pf_dev_struct *pf_dev, uint16_t kind,
			uint16_t inst);

int smi_pub_section_read(struct pf_dev_struct *pf_dev, uint16_t kind,
			 uint16_t inst, uint32_t at, void *buf, size_t len);

bool smi_pub_stopped(struct pf_dev_struct *pf_dev);

int smi_pub_card_read(struct pf_dev_struct *pf_dev, struct smi_pub_card *out);

bool smi_pub_blocks_reset(struct pf_dev_struct *pf_dev);

int smi_rpc_check(const struct smi_call_req *req, size_t in_len, size_t out_len,
		  enum smi_rpc_scope label, const struct smi_desc_verb *verb);

void *smi_rpc_call(struct smi_file *file, struct pf_dev_struct *pf_dev,
		   enum smi_rpc_scope scope, const void *in, size_t in_len,
		   size_t *out_len);

int smi_call_result_of(int ret, const struct smi_verb_ans *ans, size_t room,
		       struct smi_call_result *res);

void *smi_rpc_info(struct pf_dev_struct *pf_dev, size_t *length);

#endif
