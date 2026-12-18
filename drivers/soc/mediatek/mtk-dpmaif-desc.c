// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Pure, hardware-free descriptor, ring-index, and validation helpers for
 * MediaTek MT6855 / Gen97 DPMAIF v3 (#97).
 *
 * Contains zero MMIO, IRQ, SMC, DMA mapping, or netdev registration calls.
 */

#include <linux/errno.h>
#include <linux/export.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/unaligned.h>

#include "mtk-dpmaif-desc.h"

/* CCCI channel IDs for CCMNI0..20 and CCMNI-LAN (eccci/inc/ccci_core.h) */
struct mtk_ccmni_ch_map {
	u16 rx;
	u16 tx;
	u16 dl_ack;
};

static const struct mtk_ccmni_ch_map ccmni_ch_table[MTK_DPMAIF_CCMNI_MAX] = {
	[0]  = {  20U,  22U,  64U },
	[1]  = {  24U,  26U,  65U },
	[2]  = {  28U,  30U,  30U },
	[3]  = {  69U,  71U,  71U },
	[4]  = {  74U,  76U,  76U },
	[5]  = {  79U,  81U,  81U },
	[6]  = {  84U,  86U,  86U },
	[7]  = {  89U,  91U,  93U },
	[8]  = {   0U,   0U,   0U }, /* replica slot, unused in port_net.c */
	[9]  = { 103U, 105U, 105U },
	[10] = { 108U, 110U, 110U },
	[11] = { 113U, 115U, 115U },
	[12] = { 118U, 120U, 120U },
	[13] = { 123U, 125U, 125U },
	[14] = { 128U, 130U, 130U },
	[15] = { 133U, 135U, 135U },
	[16] = { 138U, 140U, 140U },
	[17] = { 143U, 145U, 145U },
	[18] = { 148U, 150U, 150U },
	[19] = { 153U, 155U, 155U },
	[20] = { 158U, 160U, 160U },
	[21] = {  96U,  98U, 100U }, /* ccmni-lan */
};

static void put_le32_at(void *base, size_t off, u32 val)
{
	put_unaligned_le32(val, (u8 *)base + off);
}

static u32 get_le32_at(const void *base, size_t off)
{
	return get_unaligned_le32((const u8 *)base + off);
}

static u32 dpmaif_get(u32 word, u32 mask, u32 shift)
{
	return (word & mask) >> shift;
}

static u32 dpmaif_prep(u32 val, u32 mask, u32 shift)
{
	return (val << shift) & mask;
}

static bool ring_indices_valid(const struct mtk_dpmaif_ring *ring)
{
	if (!ring || ring->size < 2U)
		return false;
	if (ring->wr_idx >= ring->size || ring->rd_idx >= ring->size ||
	    ring->rel_idx >= ring->size)
		return false;
	return true;
}

int mtk_dpmaif_pack_bat(const struct mtk_dpmaif_bat_desc *in,
			void *out, size_t out_len)
{
	u32 word0, word1;

	if (!in || !out || out_len < MTK_DPMAIF_DL_BAT_SIZE)
		return -EINVAL;
	if (in->dma_addr > MTK_DPMAIF_MAX_DMA_ADDR)
		return -ERANGE;
	if (in->reserved > 0x00ffffffU)
		return -EINVAL;

	word0 = (u32)(in->dma_addr & 0xffffffffULL);
	word1 = (u32)((in->dma_addr >> 32) & MTK_DPMAIF_BAT_ADDR_EXT_MASK) |
		dpmaif_prep(in->reserved, MTK_DPMAIF_BAT_RSV_MASK,
			   MTK_DPMAIF_BAT_RSV_SHIFT);

	put_le32_at(out, 0x00, word0);
	put_le32_at(out, 0x04, word1);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_pack_bat);

int mtk_dpmaif_parse_bat(const void *in, size_t in_len,
			 struct mtk_dpmaif_bat_desc *out)
{
	u32 word0, word1;

	if (!in || !out || in_len < MTK_DPMAIF_DL_BAT_SIZE)
		return -EINVAL;

	word0 = get_le32_at(in, 0x00);
	word1 = get_le32_at(in, 0x04);

	out->dma_addr = ((u64)(word1 & MTK_DPMAIF_BAT_ADDR_EXT_MASK) << 32) |
			(u64)word0;
	out->reserved = dpmaif_get(word1, MTK_DPMAIF_BAT_RSV_MASK,
				  MTK_DPMAIF_BAT_RSV_SHIFT);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_parse_bat);

static int pack_pit_pd(const struct mtk_dpmaif_pit_pd *pd, void *out)
{
	u32 w0, w1, w2, w3;
	u16 bid_lo, h_bid;

	if (pd->c_bit > 1U || pd->buffer_type > 1U || pd->ig > 1U ||
	    pd->bi_f > 3U || pd->header_offset > 0x1fU ||
	    pd->ulq_done > 0x3fU || pd->dlq_done > 3U ||
	    pd->reserved2 > 0x1fU)
		return -EINVAL;
	if (pd->data_addr > MTK_DPMAIF_MAX_DMA_ADDR ||
	    pd->data_addr_hi_rsv > 0x00ffffffU)
		return -ERANGE;

	bid_lo = pd->buffer_id & 0x1fffU;
	h_bid = (pd->buffer_id >> 13) & 0x7U;

	w0 = MTK_DPMAIF_PIT_PT_PD |
	     dpmaif_prep(pd->c_bit, MTK_DPMAIF_PIT_CBIT_MASK,
			MTK_DPMAIF_PIT_CBIT_SHIFT) |
	     dpmaif_prep(pd->buffer_type, MTK_DPMAIF_PIT_BUFTYPE_MASK,
			MTK_DPMAIF_PIT_BUFTYPE_SHIFT) |
	     dpmaif_prep(bid_lo, MTK_DPMAIF_PIT_BID_MASK,
			MTK_DPMAIF_PIT_BID_SHIFT) |
	     dpmaif_prep(pd->data_len, MTK_DPMAIF_PIT_DATALEN_MASK,
			MTK_DPMAIF_PIT_DATALEN_SHIFT);
	w1 = (u32)(pd->data_addr & 0xffffffffULL);
	w2 = (u32)((pd->data_addr >> 32) & 0xffULL) |
	     (pd->data_addr_hi_rsv << 8);
	w3 = ((u32)pd->pit_seq & MTK_DPMAIF_PIT_SEQ_MASK) |
	     dpmaif_prep(h_bid, MTK_DPMAIF_PIT_HBID_MASK,
			MTK_DPMAIF_PIT_HBID_SHIFT) |
	     dpmaif_prep(pd->reserved2, MTK_DPMAIF_PIT_PD_RSV2_MASK,
			MTK_DPMAIF_PIT_PD_RSV2_SHIFT) |
	     dpmaif_prep(pd->ig, MTK_DPMAIF_PIT_IG_MASK,
			MTK_DPMAIF_PIT_IG_SHIFT) |
	     dpmaif_prep(pd->bi_f, MTK_DPMAIF_PIT_BIF_MASK,
			MTK_DPMAIF_PIT_BIF_SHIFT) |
	     dpmaif_prep(pd->header_offset, MTK_DPMAIF_PIT_HOFF_MASK,
			MTK_DPMAIF_PIT_HOFF_SHIFT) |
	     dpmaif_prep(pd->ulq_done, MTK_DPMAIF_PIT_ULQ_DONE_MASK,
			MTK_DPMAIF_PIT_ULQ_DONE_SHIFT) |
	     dpmaif_prep(pd->dlq_done, MTK_DPMAIF_PIT_DLQ_DONE_MASK,
			MTK_DPMAIF_PIT_DLQ_DONE_SHIFT);

	put_le32_at(out, 0x00, w0);
	put_le32_at(out, 0x04, w1);
	put_le32_at(out, 0x08, w2);
	put_le32_at(out, 0x0c, w3);
	return 0;
}

static int pack_pit_msg(const struct mtk_dpmaif_pit_msg *m, void *out)
{
	u32 w0, w1, w2, w3;

	if (m->c_bit > 1U || m->check_sum > 3U || m->error_bit > 1U ||
	    m->src_qid > 7U || m->hpc_idx > 0xfU || m->reserved > 0xfU ||
	    m->network_type > 7U || m->reserved2 > 0xfU || m->dp > 1U ||
	    m->flow > 0x1fU || m->reserved3 > 7U || m->cmd > 7U ||
	    m->hp_idx > 0x1fU || m->reserved4 > 7U || m->vbid > 0x1fffU ||
	    m->pro > 3U || m->reserved5 > 0x3fU || m->h_bid > 7U ||
	    m->reserved6 > 0x1fU || m->ig > 1U || m->reserved7 > 7U ||
	    m->mr > 3U || m->reserved8 > 1U || m->ip > 1U ||
	    m->ulq_done > 0x3fU || m->dlq_done > 3U)
		return -EINVAL;

	w0 = MTK_DPMAIF_PIT_PT_MSG |
	     dpmaif_prep(m->c_bit, MTK_DPMAIF_PIT_CBIT_MASK,
			MTK_DPMAIF_PIT_CBIT_SHIFT) |
	     dpmaif_prep(m->check_sum, MTK_DPMAIF_MPIT_CSUM_MASK,
			MTK_DPMAIF_MPIT_CSUM_SHIFT) |
	     dpmaif_prep(m->error_bit, MTK_DPMAIF_MPIT_ERR_MASK,
			MTK_DPMAIF_MPIT_ERR_SHIFT) |
	     dpmaif_prep(m->src_qid, MTK_DPMAIF_MPIT_SRCQ_MASK,
			MTK_DPMAIF_MPIT_SRCQ_SHIFT) |
	     dpmaif_prep(m->hpc_idx, MTK_DPMAIF_MPIT_HPC_MASK,
			MTK_DPMAIF_MPIT_HPC_SHIFT) |
	     dpmaif_prep(m->reserved, MTK_DPMAIF_MPIT_RSV1_MASK,
			MTK_DPMAIF_MPIT_RSV1_SHIFT) |
	     dpmaif_prep(m->channel_id, MTK_DPMAIF_MPIT_CH_MASK,
			MTK_DPMAIF_MPIT_CH_SHIFT) |
	     dpmaif_prep(m->network_type, MTK_DPMAIF_MPIT_NET_MASK,
			MTK_DPMAIF_MPIT_NET_SHIFT) |
	     dpmaif_prep(m->reserved2, MTK_DPMAIF_MPIT_RSV2_MASK,
			MTK_DPMAIF_MPIT_RSV2_SHIFT) |
	     dpmaif_prep(m->dp, MTK_DPMAIF_MPIT_DP_MASK,
			MTK_DPMAIF_MPIT_DP_SHIFT);

	w1 = ((u32)m->count_l & MTK_DPMAIF_MPIT_COUNTL_MASK) |
	     dpmaif_prep(m->flow, MTK_DPMAIF_MPIT_FLOW_MASK,
			MTK_DPMAIF_MPIT_FLOW_SHIFT) |
	     dpmaif_prep(m->reserved3, MTK_DPMAIF_MPIT_RSV3_MASK,
			MTK_DPMAIF_MPIT_RSV3_SHIFT) |
	     dpmaif_prep(m->cmd, MTK_DPMAIF_MPIT_CMD_MASK,
			MTK_DPMAIF_MPIT_CMD_SHIFT) |
	     dpmaif_prep(m->hp_idx, MTK_DPMAIF_MPIT_HPIDX_MASK,
			MTK_DPMAIF_MPIT_HPIDX_SHIFT);

	w2 = ((u32)m->reserved4 & MTK_DPMAIF_MPIT_RSV4_MASK) |
	     dpmaif_prep(m->vbid, MTK_DPMAIF_MPIT_VBID_MASK,
			MTK_DPMAIF_MPIT_VBID_SHIFT) |
	     dpmaif_prep(m->pro, MTK_DPMAIF_MPIT_PRO_MASK,
			MTK_DPMAIF_MPIT_PRO_SHIFT) |
	     dpmaif_prep(m->reserved5, MTK_DPMAIF_MPIT_RSV5_MASK,
			MTK_DPMAIF_MPIT_RSV5_SHIFT) |
	     dpmaif_prep(m->hash, MTK_DPMAIF_MPIT_HASH_MASK,
			MTK_DPMAIF_MPIT_HASH_SHIFT);

	w3 = ((u32)m->pit_seq & MTK_DPMAIF_PIT_SEQ_MASK) |
	     dpmaif_prep(m->h_bid, MTK_DPMAIF_PIT_HBID_MASK,
			MTK_DPMAIF_PIT_HBID_SHIFT) |
	     dpmaif_prep(m->reserved6, MTK_DPMAIF_MPIT_RSV6_MASK,
			MTK_DPMAIF_MPIT_RSV6_SHIFT) |
	     dpmaif_prep(m->ig, MTK_DPMAIF_PIT_IG_MASK,
			MTK_DPMAIF_PIT_IG_SHIFT) |
	     dpmaif_prep(m->reserved7, MTK_DPMAIF_MPIT_RSV7_MASK,
			MTK_DPMAIF_MPIT_RSV7_SHIFT) |
	     dpmaif_prep(m->mr, MTK_DPMAIF_MPIT_MR_MASK,
			MTK_DPMAIF_MPIT_MR_SHIFT) |
	     dpmaif_prep(m->reserved8, MTK_DPMAIF_MPIT_RSV8_MASK,
			MTK_DPMAIF_MPIT_RSV8_SHIFT) |
	     dpmaif_prep(m->ip, MTK_DPMAIF_MPIT_IP_MASK,
			MTK_DPMAIF_MPIT_IP_SHIFT) |
	     dpmaif_prep(m->ulq_done, MTK_DPMAIF_PIT_ULQ_DONE_MASK,
			MTK_DPMAIF_PIT_ULQ_DONE_SHIFT) |
	     dpmaif_prep(m->dlq_done, MTK_DPMAIF_PIT_DLQ_DONE_MASK,
			MTK_DPMAIF_PIT_DLQ_DONE_SHIFT);

	put_le32_at(out, 0x00, w0);
	put_le32_at(out, 0x04, w1);
	put_le32_at(out, 0x08, w2);
	put_le32_at(out, 0x0c, w3);
	return 0;
}

int mtk_dpmaif_pack_pit(const struct mtk_dpmaif_pit_desc *in,
			void *out, size_t out_len)
{
	if (!in || !out || out_len < MTK_DPMAIF_DL_PIT_SIZE)
		return -EINVAL;

	if (in->packet_type == MTK_DPMAIF_PIT_PT_PD)
		return pack_pit_pd(&in->pd, out);
	if (in->packet_type == MTK_DPMAIF_PIT_PT_MSG)
		return pack_pit_msg(&in->msg, out);

	return -EINVAL;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_pack_pit);

int mtk_dpmaif_parse_pit(const void *in, size_t in_len,
			 struct mtk_dpmaif_pit_desc *out)
{
	u32 w0, w1, w2, w3;

	if (!in || !out || in_len < MTK_DPMAIF_DL_PIT_SIZE)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	w0 = get_le32_at(in, 0x00);
	w1 = get_le32_at(in, 0x04);
	w2 = get_le32_at(in, 0x08);
	w3 = get_le32_at(in, 0x0c);

	out->packet_type = (u8)(w0 & MTK_DPMAIF_PIT_PT_MASK);
	if (out->packet_type == MTK_DPMAIF_PIT_PT_PD) {
		u16 bid_lo = (u16)dpmaif_get(w0, MTK_DPMAIF_PIT_BID_MASK,
					    MTK_DPMAIF_PIT_BID_SHIFT);
		u16 h_bid = (u16)dpmaif_get(w3, MTK_DPMAIF_PIT_HBID_MASK,
					   MTK_DPMAIF_PIT_HBID_SHIFT);

		out->pd.c_bit = (u8)dpmaif_get(w0, MTK_DPMAIF_PIT_CBIT_MASK,
					      MTK_DPMAIF_PIT_CBIT_SHIFT);
		out->pd.buffer_type = (u8)dpmaif_get(w0,
						    MTK_DPMAIF_PIT_BUFTYPE_MASK,
						    MTK_DPMAIF_PIT_BUFTYPE_SHIFT);
		out->pd.buffer_id = (u16)((h_bid << 13) | bid_lo);
		out->pd.data_len = (u16)dpmaif_get(w0,
						  MTK_DPMAIF_PIT_DATALEN_MASK,
						  MTK_DPMAIF_PIT_DATALEN_SHIFT);
		out->pd.data_addr = ((u64)(w2 & 0xffU) << 32) | (u64)w1;
		out->pd.data_addr_hi_rsv = w2 >> 8;
		out->pd.pit_seq = (u8)(w3 & MTK_DPMAIF_PIT_SEQ_MASK);
		out->pd.reserved2 = (u8)dpmaif_get(w3,
						  MTK_DPMAIF_PIT_PD_RSV2_MASK,
						  MTK_DPMAIF_PIT_PD_RSV2_SHIFT);
		out->pd.ig = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_IG_MASK,
					   MTK_DPMAIF_PIT_IG_SHIFT);
		out->pd.bi_f = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_BIF_MASK,
					     MTK_DPMAIF_PIT_BIF_SHIFT);
		out->pd.header_offset = (u8)dpmaif_get(w3,
						      MTK_DPMAIF_PIT_HOFF_MASK,
						      MTK_DPMAIF_PIT_HOFF_SHIFT);
		out->pd.ulq_done = (u8)dpmaif_get(w3,
						 MTK_DPMAIF_PIT_ULQ_DONE_MASK,
						 MTK_DPMAIF_PIT_ULQ_DONE_SHIFT);
		out->pd.dlq_done = (u8)dpmaif_get(w3,
						 MTK_DPMAIF_PIT_DLQ_DONE_MASK,
						 MTK_DPMAIF_PIT_DLQ_DONE_SHIFT);
		return 0;
	}

	out->msg.c_bit = (u8)dpmaif_get(w0, MTK_DPMAIF_PIT_CBIT_MASK,
				       MTK_DPMAIF_PIT_CBIT_SHIFT);
	out->msg.check_sum = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_CSUM_MASK,
					   MTK_DPMAIF_MPIT_CSUM_SHIFT);
	out->msg.error_bit = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_ERR_MASK,
					   MTK_DPMAIF_MPIT_ERR_SHIFT);
	out->msg.src_qid = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_SRCQ_MASK,
					 MTK_DPMAIF_MPIT_SRCQ_SHIFT);
	out->msg.hpc_idx = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_HPC_MASK,
					 MTK_DPMAIF_MPIT_HPC_SHIFT);
	out->msg.reserved = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_RSV1_MASK,
					  MTK_DPMAIF_MPIT_RSV1_SHIFT);
	out->msg.channel_id = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_CH_MASK,
					    MTK_DPMAIF_MPIT_CH_SHIFT);
	out->msg.network_type = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_NET_MASK,
					      MTK_DPMAIF_MPIT_NET_SHIFT);
	out->msg.reserved2 = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_RSV2_MASK,
					   MTK_DPMAIF_MPIT_RSV2_SHIFT);
	out->msg.dp = (u8)dpmaif_get(w0, MTK_DPMAIF_MPIT_DP_MASK,
				    MTK_DPMAIF_MPIT_DP_SHIFT);

	out->msg.count_l = (u16)(w1 & MTK_DPMAIF_MPIT_COUNTL_MASK);
	out->msg.flow = (u8)dpmaif_get(w1, MTK_DPMAIF_MPIT_FLOW_MASK,
				      MTK_DPMAIF_MPIT_FLOW_SHIFT);
	out->msg.reserved3 = (u8)dpmaif_get(w1, MTK_DPMAIF_MPIT_RSV3_MASK,
					   MTK_DPMAIF_MPIT_RSV3_SHIFT);
	out->msg.cmd = (u8)dpmaif_get(w1, MTK_DPMAIF_MPIT_CMD_MASK,
				     MTK_DPMAIF_MPIT_CMD_SHIFT);
	out->msg.hp_idx = (u8)dpmaif_get(w1, MTK_DPMAIF_MPIT_HPIDX_MASK,
					MTK_DPMAIF_MPIT_HPIDX_SHIFT);

	out->msg.reserved4 = (u8)(w2 & MTK_DPMAIF_MPIT_RSV4_MASK);
	out->msg.vbid = (u16)dpmaif_get(w2, MTK_DPMAIF_MPIT_VBID_MASK,
				       MTK_DPMAIF_MPIT_VBID_SHIFT);
	out->msg.pro = (u8)dpmaif_get(w2, MTK_DPMAIF_MPIT_PRO_MASK,
				     MTK_DPMAIF_MPIT_PRO_SHIFT);
	out->msg.reserved5 = (u8)dpmaif_get(w2, MTK_DPMAIF_MPIT_RSV5_MASK,
					   MTK_DPMAIF_MPIT_RSV5_SHIFT);
	out->msg.hash = (u8)dpmaif_get(w2, MTK_DPMAIF_MPIT_HASH_MASK,
				      MTK_DPMAIF_MPIT_HASH_SHIFT);

	out->msg.pit_seq = (u8)(w3 & MTK_DPMAIF_PIT_SEQ_MASK);
	out->msg.h_bid = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_HBID_MASK,
				       MTK_DPMAIF_PIT_HBID_SHIFT);
	out->msg.reserved6 = (u8)dpmaif_get(w3, MTK_DPMAIF_MPIT_RSV6_MASK,
					   MTK_DPMAIF_MPIT_RSV6_SHIFT);
	out->msg.ig = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_IG_MASK,
				    MTK_DPMAIF_PIT_IG_SHIFT);
	out->msg.reserved7 = (u8)dpmaif_get(w3, MTK_DPMAIF_MPIT_RSV7_MASK,
					   MTK_DPMAIF_MPIT_RSV7_SHIFT);
	out->msg.mr = (u8)dpmaif_get(w3, MTK_DPMAIF_MPIT_MR_MASK,
				    MTK_DPMAIF_MPIT_MR_SHIFT);
	out->msg.reserved8 = (u8)dpmaif_get(w3, MTK_DPMAIF_MPIT_RSV8_MASK,
					   MTK_DPMAIF_MPIT_RSV8_SHIFT);
	out->msg.ip = (u8)dpmaif_get(w3, MTK_DPMAIF_MPIT_IP_MASK,
				    MTK_DPMAIF_MPIT_IP_SHIFT);
	out->msg.ulq_done = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_ULQ_DONE_MASK,
					  MTK_DPMAIF_PIT_ULQ_DONE_SHIFT);
	out->msg.dlq_done = (u8)dpmaif_get(w3, MTK_DPMAIF_PIT_DLQ_DONE_MASK,
					  MTK_DPMAIF_PIT_DLQ_DONE_SHIFT);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_parse_pit);

int mtk_dpmaif_pack_drb(const struct mtk_dpmaif_drb_desc *in,
			void *out, size_t out_len)
{
	u32 w0, w1;

	if (!in || !out || out_len < MTK_DPMAIF_UL_DRB_SIZE)
		return -EINVAL;

	if (in->dtyp == MTK_DPMAIF_DRB_DTYP_PD) {
		const struct mtk_dpmaif_drb_pd_desc *pd = &in->pd;

		if (pd->c_bit > 1U || pd->reserved > 0x1fU)
			return -EINVAL;
		if (pd->data_addr > MTK_DPMAIF_MAX_DMA_ADDR)
			return -ERANGE;

		w0 = MTK_DPMAIF_DRB_DTYP_PD |
		     dpmaif_prep(pd->c_bit, MTK_DPMAIF_DRB_CBIT_MASK,
				MTK_DPMAIF_DRB_CBIT_SHIFT) |
		     dpmaif_prep(pd->reserved, MTK_DPMAIF_DRB_PD_RSV_MASK,
				MTK_DPMAIF_DRB_PD_RSV_SHIFT) |
		     dpmaif_prep((u32)(pd->data_addr >> 32),
				MTK_DPMAIF_DRB_PD_EXT_MASK,
				MTK_DPMAIF_DRB_PD_EXT_SHIFT) |
		     dpmaif_prep(pd->data_len, MTK_DPMAIF_DRB_LEN_MASK,
				MTK_DPMAIF_DRB_LEN_SHIFT);
		w1 = (u32)(pd->data_addr & 0xffffffffULL);
	} else if (in->dtyp == MTK_DPMAIF_DRB_DTYP_MSG) {
		const struct mtk_dpmaif_drb_msg_desc *m = &in->msg;

		if (m->c_bit > 1U || m->reserved > 0x1fffU ||
		    m->network_type > 7U || m->r > 1U || m->ipv4 > 1U ||
		    m->l4 > 1U || m->rsv > 3U)
			return -EINVAL;

		w0 = MTK_DPMAIF_DRB_DTYP_MSG |
		     dpmaif_prep(m->c_bit, MTK_DPMAIF_DRB_CBIT_MASK,
				MTK_DPMAIF_DRB_CBIT_SHIFT) |
		     dpmaif_prep(m->reserved, MTK_DPMAIF_DRB_MSG_RSV_MASK,
				MTK_DPMAIF_DRB_MSG_RSV_SHIFT) |
		     dpmaif_prep(m->packet_len, MTK_DPMAIF_DRB_LEN_MASK,
				MTK_DPMAIF_DRB_LEN_SHIFT);
		w1 = ((u32)m->count_l & MTK_DPMAIF_DRB_MSG_CNTL_MASK) |
		     dpmaif_prep(m->channel_id, MTK_DPMAIF_DRB_MSG_CH_MASK,
				MTK_DPMAIF_DRB_MSG_CH_SHIFT) |
		     dpmaif_prep(m->network_type, MTK_DPMAIF_DRB_MSG_NET_MASK,
				MTK_DPMAIF_DRB_MSG_NET_SHIFT) |
		     dpmaif_prep(m->r, MTK_DPMAIF_DRB_MSG_R_MASK,
				MTK_DPMAIF_DRB_MSG_R_SHIFT) |
		     dpmaif_prep(m->ipv4, MTK_DPMAIF_DRB_MSG_IPV4_MASK,
				MTK_DPMAIF_DRB_MSG_IPV4_SHIFT) |
		     dpmaif_prep(m->l4, MTK_DPMAIF_DRB_MSG_L4_MASK,
				MTK_DPMAIF_DRB_MSG_L4_SHIFT) |
		     dpmaif_prep(m->rsv, MTK_DPMAIF_DRB_MSG_RSV2_MASK,
				MTK_DPMAIF_DRB_MSG_RSV2_SHIFT);
	} else {
		return -EINVAL;
	}

	put_le32_at(out, 0x00, w0);
	put_le32_at(out, 0x04, w1);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_pack_drb);

int mtk_dpmaif_parse_drb(const void *in, size_t in_len,
			 struct mtk_dpmaif_drb_desc *out)
{
	u32 w0, w1;

	if (!in || !out || in_len < MTK_DPMAIF_UL_DRB_SIZE)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	w0 = get_le32_at(in, 0x00);
	w1 = get_le32_at(in, 0x04);

	out->dtyp = (u8)(w0 & MTK_DPMAIF_DRB_DTYP_MASK);
	if (out->dtyp == MTK_DPMAIF_DRB_DTYP_PD) {
		u32 ext = dpmaif_get(w0, MTK_DPMAIF_DRB_PD_EXT_MASK,
				    MTK_DPMAIF_DRB_PD_EXT_SHIFT);

		out->pd.c_bit = (u8)dpmaif_get(w0, MTK_DPMAIF_DRB_CBIT_MASK,
					      MTK_DPMAIF_DRB_CBIT_SHIFT);
		out->pd.reserved = (u8)dpmaif_get(w0, MTK_DPMAIF_DRB_PD_RSV_MASK,
						 MTK_DPMAIF_DRB_PD_RSV_SHIFT);
		out->pd.data_len = (u16)dpmaif_get(w0, MTK_DPMAIF_DRB_LEN_MASK,
						  MTK_DPMAIF_DRB_LEN_SHIFT);
		out->pd.data_addr = ((u64)ext << 32) | (u64)w1;
		return 0;
	}

	if (out->dtyp == MTK_DPMAIF_DRB_DTYP_MSG) {
		out->msg.c_bit = (u8)dpmaif_get(w0, MTK_DPMAIF_DRB_CBIT_MASK,
					       MTK_DPMAIF_DRB_CBIT_SHIFT);
		out->msg.reserved = (u16)dpmaif_get(w0,
						   MTK_DPMAIF_DRB_MSG_RSV_MASK,
						   MTK_DPMAIF_DRB_MSG_RSV_SHIFT);
		out->msg.packet_len = (u16)dpmaif_get(w0,
						     MTK_DPMAIF_DRB_LEN_MASK,
						     MTK_DPMAIF_DRB_LEN_SHIFT);
		out->msg.count_l = (u16)(w1 & MTK_DPMAIF_DRB_MSG_CNTL_MASK);
		out->msg.channel_id = (u8)dpmaif_get(w1,
						    MTK_DPMAIF_DRB_MSG_CH_MASK,
						    MTK_DPMAIF_DRB_MSG_CH_SHIFT);
		out->msg.network_type = (u8)dpmaif_get(w1,
						      MTK_DPMAIF_DRB_MSG_NET_MASK,
						      MTK_DPMAIF_DRB_MSG_NET_SHIFT);
		out->msg.r = (u8)dpmaif_get(w1, MTK_DPMAIF_DRB_MSG_R_MASK,
					   MTK_DPMAIF_DRB_MSG_R_SHIFT);
		out->msg.ipv4 = (u8)dpmaif_get(w1, MTK_DPMAIF_DRB_MSG_IPV4_MASK,
					      MTK_DPMAIF_DRB_MSG_IPV4_SHIFT);
		out->msg.l4 = (u8)dpmaif_get(w1, MTK_DPMAIF_DRB_MSG_L4_MASK,
					    MTK_DPMAIF_DRB_MSG_L4_SHIFT);
		out->msg.rsv = (u8)dpmaif_get(w1, MTK_DPMAIF_DRB_MSG_RSV2_MASK,
					     MTK_DPMAIF_DRB_MSG_RSV2_SHIFT);
		return 0;
	}

	return -EPROTO;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_parse_drb);

int mtk_dpmaif_drb_entries_to_words(u32 entries, u32 *words)
{
	if (!words || entries > (U32_MAX / MTK_DPMAIF_UL_DRB_WORDS))
		return -EINVAL;

	*words = entries * MTK_DPMAIF_UL_DRB_WORDS;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_drb_entries_to_words);

int mtk_dpmaif_drb_words_to_entries(u32 words, u32 *entries)
{
	if (!entries || (words % MTK_DPMAIF_UL_DRB_WORDS) != 0U)
		return -EINVAL;

	*entries = words / MTK_DPMAIF_UL_DRB_WORDS;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_drb_words_to_entries);

int mtk_dpmaif_pack_lhif_hdr(const struct mtk_dpmaif_lhif_hdr *in,
			     void *out, size_t out_len)
{
	u32 word;

	if (!in || !out || out_len < MTK_DPMAIF_LHIF_HDR_SIZE)
		return -EINVAL;
	if (in->flow > 0xfU || in->f > 7U || in->reserved > 1U ||
	    in->netif > 0x1fU || in->nw_type > 7U)
		return -EINVAL;

	word = ((u32)in->pdcp_count & MTK_DPMAIF_LHIF_PDCP_MASK) |
	       dpmaif_prep(in->flow, MTK_DPMAIF_LHIF_FLOW_MASK,
			  MTK_DPMAIF_LHIF_FLOW_SHIFT) |
	       dpmaif_prep(in->f, MTK_DPMAIF_LHIF_F_MASK,
			  MTK_DPMAIF_LHIF_F_SHIFT) |
	       dpmaif_prep(in->reserved, MTK_DPMAIF_LHIF_RSV_MASK,
			  MTK_DPMAIF_LHIF_RSV_SHIFT) |
	       dpmaif_prep(in->netif, MTK_DPMAIF_LHIF_NETIF_MASK,
			  MTK_DPMAIF_LHIF_NETIF_SHIFT) |
	       dpmaif_prep(in->nw_type, MTK_DPMAIF_LHIF_NW_MASK,
			  MTK_DPMAIF_LHIF_NW_SHIFT);

	put_le32_at(out, 0x00, word);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_pack_lhif_hdr);

int mtk_dpmaif_parse_lhif_hdr(const void *in, size_t in_len,
			      struct mtk_dpmaif_lhif_hdr *out)
{
	u32 word;

	if (!in || !out || in_len < MTK_DPMAIF_LHIF_HDR_SIZE)
		return -EINVAL;

	word = get_le32_at(in, 0x00);
	out->pdcp_count = (u16)(word & MTK_DPMAIF_LHIF_PDCP_MASK);
	out->flow = (u8)dpmaif_get(word, MTK_DPMAIF_LHIF_FLOW_MASK,
				  MTK_DPMAIF_LHIF_FLOW_SHIFT);
	out->f = (u8)dpmaif_get(word, MTK_DPMAIF_LHIF_F_MASK,
			       MTK_DPMAIF_LHIF_F_SHIFT);
	out->reserved = (u8)dpmaif_get(word, MTK_DPMAIF_LHIF_RSV_MASK,
				      MTK_DPMAIF_LHIF_RSV_SHIFT);
	out->netif = (u8)dpmaif_get(word, MTK_DPMAIF_LHIF_NETIF_MASK,
				   MTK_DPMAIF_LHIF_NETIF_SHIFT);
	out->nw_type = (u8)dpmaif_get(word, MTK_DPMAIF_LHIF_NW_MASK,
				     MTK_DPMAIF_LHIF_NW_SHIFT);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_parse_lhif_hdr);

int mtk_dpmaif_ccmni_to_ch(u8 ccmni_idx, u16 *rx_ch, u16 *tx_ch,
			   u16 *dl_ack_ch)
{
	const struct mtk_ccmni_ch_map *entry;

	if (ccmni_idx >= MTK_DPMAIF_CCMNI_MAX ||
	    ccmni_idx == MTK_DPMAIF_CCMNI_REPLICA_IDX)
		return -EINVAL;

	entry = &ccmni_ch_table[ccmni_idx];
	if (rx_ch)
		*rx_ch = entry->rx;
	if (tx_ch)
		*tx_ch = entry->tx;
	if (dl_ack_ch)
		*dl_ack_ch = entry->dl_ack;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ccmni_to_ch);

int mtk_dpmaif_ring_init(struct mtk_dpmaif_ring *ring, u32 size)
{
	if (!ring || size < 2U)
		return -EINVAL;

	ring->size = size;
	ring->wr_idx = 0U;
	ring->rd_idx = 0U;
	ring->rel_idx = 0U;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_init);

int mtk_dpmaif_ring_next_idx(u32 size, u32 idx, u32 cnt, u32 *next_out)
{
	if (!next_out || size < 2U || idx >= size)
		return -EINVAL;

	*next_out = (u32)(((u64)idx + (u64)cnt) % size);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_next_idx);

int mtk_dpmaif_ring_readable(u32 size, u32 rd_idx, u32 wr_idx, u32 *cnt_out)
{
	if (!cnt_out || size < 2U || rd_idx >= size || wr_idx >= size)
		return -EINVAL;

	if (wr_idx >= rd_idx)
		*cnt_out = wr_idx - rd_idx;
	else
		*cnt_out = size - rd_idx + wr_idx;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_readable);

int mtk_dpmaif_ring_writeable(u32 size, u32 rel_idx, u32 wr_idx, u32 *cnt_out)
{
	if (!cnt_out || size < 2U || rel_idx >= size || wr_idx >= size)
		return -EINVAL;

	if (wr_idx < rel_idx)
		*cnt_out = rel_idx - wr_idx - 1U;
	else
		*cnt_out = size - wr_idx + rel_idx - 1U;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_writeable);

int mtk_dpmaif_ring_releasable(u32 size, u32 rel_idx, u32 rd_idx, u32 *cnt_out)
{
	if (!cnt_out || size < 2U || rel_idx >= size || rd_idx >= size)
		return -EINVAL;

	if (rel_idx <= rd_idx)
		*cnt_out = rd_idx - rel_idx;
	else
		*cnt_out = size - rel_idx + rd_idx;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_releasable);

bool mtk_dpmaif_ring_is_empty(const struct mtk_dpmaif_ring *ring)
{
	if (!ring_indices_valid(ring))
		return false;

	return ring->wr_idx == ring->rd_idx && ring->rd_idx == ring->rel_idx;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_is_empty);

bool mtk_dpmaif_ring_is_full(const struct mtk_dpmaif_ring *ring)
{
	u32 free_cnt;

	if (!ring_indices_valid(ring))
		return false;

	if (mtk_dpmaif_ring_writeable(ring->size, ring->rel_idx,
				      ring->wr_idx, &free_cnt))
		return false;

	return free_cnt == 0U;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_is_full);

int mtk_dpmaif_ring_produce(struct mtk_dpmaif_ring *ring, u32 cnt)
{
	u32 free_cnt;
	int ret;

	if (!ring_indices_valid(ring))
		return -EINVAL;

	ret = mtk_dpmaif_ring_writeable(ring->size, ring->rel_idx,
					ring->wr_idx, &free_cnt);
	if (ret)
		return ret;
	if (cnt > free_cnt)
		return -ENOSPC;

	return mtk_dpmaif_ring_next_idx(ring->size, ring->wr_idx, cnt,
					&ring->wr_idx);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_produce);

int mtk_dpmaif_ring_consume(struct mtk_dpmaif_ring *ring, u32 cnt)
{
	u32 avail;
	int ret;

	if (!ring_indices_valid(ring))
		return -EINVAL;

	ret = mtk_dpmaif_ring_readable(ring->size, ring->rd_idx,
				       ring->wr_idx, &avail);
	if (ret)
		return ret;
	if (cnt > avail)
		return -EAGAIN;

	return mtk_dpmaif_ring_next_idx(ring->size, ring->rd_idx, cnt,
					&ring->rd_idx);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_consume);

int mtk_dpmaif_ring_release(struct mtk_dpmaif_ring *ring, u32 cnt)
{
	u32 rel_avail;
	int ret;

	if (!ring_indices_valid(ring))
		return -EINVAL;

	ret = mtk_dpmaif_ring_releasable(ring->size, ring->rel_idx,
					 ring->rd_idx, &rel_avail);
	if (ret)
		return ret;
	if (cnt > rel_avail)
		return -EINVAL;

	return mtk_dpmaif_ring_next_idx(ring->size, ring->rel_idx, cnt,
					&ring->rel_idx);
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_ring_release);

int mtk_dpmaif_validate_tx_pkt(u32 pkt_len, const u16 *seg_lens,
			       size_t seg_cnt, u32 mtu, u8 ip_ver,
			       bool csum_partial, bool *need_ipv4_csum,
			       bool *need_l4_csum)
{
	u64 seg_sum = 0ULL;
	size_t i;

	if (!seg_lens || seg_cnt == 0U || mtu == 0U || mtu > 0xffffU)
		return -EINVAL;
	if (pkt_len == 0U || pkt_len > mtu)
		return -EMSGSIZE;
	if (ip_ver != 4U && ip_ver != 6U)
		return -EPROTONOSUPPORT;

	for (i = 0U; i < seg_cnt; i++) {
		if (seg_lens[i] == 0U)
			return -EINVAL;
		seg_sum += seg_lens[i];
	}
	if (seg_sum != (u64)pkt_len)
		return -EINVAL;

	if (need_ipv4_csum)
		*need_ipv4_csum = (csum_partial && ip_ver == 4U);
	if (need_l4_csum)
		*need_l4_csum = csum_partial;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_validate_tx_pkt);

int mtk_dpmaif_validate_rx_csum(u8 check_sum, u8 error_bit,
				bool *csum_unnecessary)
{
	if (check_sum > 3U || error_bit > 1U || !csum_unnecessary)
		return -EINVAL;

	*csum_unnecessary = (check_sum == MTK_DPMAIF_CS_PASS &&
			     error_bit == 0U);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_validate_rx_csum);

int mtk_dpmaif_validate_rx_pkt(const struct mtk_dpmaif_pit_msg *msg,
			       const struct mtk_dpmaif_pit_pd *pds,
			       size_t pd_cnt, u32 bat_buf_sz, u32 frg_buf_sz,
			       u32 mtu, u32 *total_len_out)
{
	u64 total_len = 0ULL;
	size_t i;

	if (!pds || pd_cnt == 0U || bat_buf_sz == 0U || mtu == 0U ||
	    mtu > 0xffffU)
		return -EINVAL;
	if (msg && msg->c_bit != 1U)
		return -EPROTO;

	for (i = 0U; i < pd_cnt; i++) {
		bool is_last = (i == pd_cnt - 1U);
		u32 max_seg = (i == 0U) ? bat_buf_sz : frg_buf_sz;

		if (i == 0U) {
			if (pds[i].buffer_type != MTK_DPMAIF_BUF_NORMAL)
				return -EPROTO;
		} else {
			if (pds[i].buffer_type != MTK_DPMAIF_BUF_FRAG ||
			    frg_buf_sz == 0U)
				return -EPROTO;
		}

		if (is_last && pds[i].c_bit != 0U)
			return -EPROTO;
		if (!is_last && pds[i].c_bit != 1U)
			return -EPROTO;

		if (pds[i].data_len == 0U || pds[i].data_len > max_seg)
			return -EMSGSIZE;

		total_len += pds[i].data_len;
	}

	if (total_len > (u64)mtu)
		return -EMSGSIZE;

	if (total_len_out)
		*total_len_out = (u32)total_len;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_dpmaif_validate_rx_pkt);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("Pure MT6855 Gen97 DPMAIF v3 descriptor and ring helpers");
MODULE_LICENSE("GPL");
