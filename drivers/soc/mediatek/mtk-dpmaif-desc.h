/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Pure, hardware-free descriptor, ring-index, and validation helpers for the
 * MediaTek MT6855 / Gen97 DPMAIF v3 data path (#97).
 *
 * Bitfields and ring rules match MiCode/Xiaomi_Kernel_OpenSource
 * (branch beryl-u-oss, drivers/misc/mediatek/eccci/hif/ccci_hif_dpmaif_v3.*),
 * stock KingKong 11 ccci_dpmaif.ko / ccmni.ko, and upstream drivers/net/wwan/t7xx.
 */

#ifndef __MTK_DPMAIF_DESC_H__
#define __MTK_DPMAIF_DESC_H__

#include <linux/types.h>

/* Gen97 DPMAIF v3 queue counts and descriptor wire sizes (bytes) */
#define MTK_DPMAIF_V3_RXQ_NUM		1U
#define MTK_DPMAIF_V3_TXQ_NUM		4U

#define MTK_DPMAIF_DL_BAT_SIZE		8U
#define MTK_DPMAIF_DL_PIT_SIZE		16U
#define MTK_DPMAIF_UL_DRB_SIZE		8U	/* Gen97 v3: 8 B (t7xx: 16 B) */
#define MTK_DPMAIF_UL_DRB_WORDS		2U	/* 4-byte words per DRB */
#define MTK_DPMAIF_LHIF_HDR_SIZE	4U

/* Default ring & buffer parameters (ccci_hif_dpmaif_v3.h, KK11 DT) */
#define MTK_DPMAIF_DEFAULT_BAT_ENTRIES	0x2000U	/* 8192 (KK11 dl_bat_entry_size) */
#define MTK_DPMAIF_DEFAULT_PIT_ENTRIES	0x4000U	/* 2 * BAT */
#define MTK_DPMAIF_DEFAULT_DRB_ENTRIES	2048U
#define MTK_DPMAIF_HW_BAT_REMAIN	64U
#define MTK_DPMAIF_HW_BAT_PKTBUF_NOFRG	(128U * 28U)	/* 3584 B */
#define MTK_DPMAIF_HW_BAT_PKTBUF_FRG	(128U * 13U)	/* 1664 B */
#define MTK_DPMAIF_HW_FRG_PKTBUF	(128U * 15U)	/* 1920 B */
#define MTK_DPMAIF_HW_MTU_SIZE		(3U * 1024U + 8U)	/* 3080 B */
#define MTK_DPMAIF_DL_PIT_SEQ_VALUE	251U
#define MTK_DPMAIF_MAX_DMA_ADDR		((1ULL << 40) - 1ULL)

/* Descriptor types */
#define MTK_DPMAIF_PIT_PT_PD		0U
#define MTK_DPMAIF_PIT_PT_MSG		1U
#define MTK_DPMAIF_DRB_DTYP_PD		0U
#define MTK_DPMAIF_DRB_DTYP_MSG		1U

/* PIT PD buffer_type */
#define MTK_DPMAIF_BUF_NORMAL		0U
#define MTK_DPMAIF_BUF_FRAG		1U

/* PIT MSG checksum result (0 = pass -> CHECKSUM_UNNECESSARY) */
#define MTK_DPMAIF_CS_PASS		0U
#define MTK_DPMAIF_PIT_IP4		0U
#define MTK_DPMAIF_PIT_IP6		1U

/* CCMNI indices and channel constants (eccci/inc/ccci_core.h, port_net.c) */
#define MTK_DPMAIF_CCMNI_MAX		22U
#define MTK_DPMAIF_CCMNI_REPLICA_IDX	8U
#define MTK_DPMAIF_CCMNI_LAN_IDX	21U

/* DL BAT (8 B) bitfields */
#define MTK_DPMAIF_BAT_ADDR_EXT_MASK	0x000000ffU
#define MTK_DPMAIF_BAT_RSV_SHIFT	8U
#define MTK_DPMAIF_BAT_RSV_MASK		0xffffff00U

/* DL Normal PD PIT (16 B) bitfields */
#define MTK_DPMAIF_PIT_PT_MASK		0x00000001U
#define MTK_DPMAIF_PIT_CBIT_SHIFT	1U
#define MTK_DPMAIF_PIT_CBIT_MASK	0x00000002U
#define MTK_DPMAIF_PIT_BUFTYPE_SHIFT	2U
#define MTK_DPMAIF_PIT_BUFTYPE_MASK	0x00000004U
#define MTK_DPMAIF_PIT_BID_SHIFT	3U
#define MTK_DPMAIF_PIT_BID_MASK		0x0000fff8U
#define MTK_DPMAIF_PIT_DATALEN_SHIFT	16U
#define MTK_DPMAIF_PIT_DATALEN_MASK	0xffff0000U

#define MTK_DPMAIF_PIT_SEQ_MASK		0x000000ffU
#define MTK_DPMAIF_PIT_HBID_SHIFT	8U
#define MTK_DPMAIF_PIT_HBID_MASK	0x00000700U
#define MTK_DPMAIF_PIT_PD_RSV2_SHIFT	11U
#define MTK_DPMAIF_PIT_PD_RSV2_MASK	0x0000f800U
#define MTK_DPMAIF_PIT_IG_SHIFT		16U
#define MTK_DPMAIF_PIT_IG_MASK		0x00010000U
#define MTK_DPMAIF_PIT_BIF_SHIFT	17U
#define MTK_DPMAIF_PIT_BIF_MASK		0x00060000U
#define MTK_DPMAIF_PIT_HOFF_SHIFT	19U
#define MTK_DPMAIF_PIT_HOFF_MASK	0x00f80000U
#define MTK_DPMAIF_PIT_ULQ_DONE_SHIFT	24U
#define MTK_DPMAIF_PIT_ULQ_DONE_MASK	0x3f000000U
#define MTK_DPMAIF_PIT_DLQ_DONE_SHIFT	30U
#define MTK_DPMAIF_PIT_DLQ_DONE_MASK	0xc0000000U

/* DL MSG PIT (16 B) bitfields */
#define MTK_DPMAIF_MPIT_CSUM_SHIFT	2U
#define MTK_DPMAIF_MPIT_CSUM_MASK	0x0000000cU
#define MTK_DPMAIF_MPIT_ERR_SHIFT	4U
#define MTK_DPMAIF_MPIT_ERR_MASK	0x00000010U
#define MTK_DPMAIF_MPIT_SRCQ_SHIFT	5U
#define MTK_DPMAIF_MPIT_SRCQ_MASK	0x000000e0U
#define MTK_DPMAIF_MPIT_HPC_SHIFT	8U
#define MTK_DPMAIF_MPIT_HPC_MASK	0x00000f00U
#define MTK_DPMAIF_MPIT_RSV1_SHIFT	12U
#define MTK_DPMAIF_MPIT_RSV1_MASK	0x0000f000U
#define MTK_DPMAIF_MPIT_CH_SHIFT	16U
#define MTK_DPMAIF_MPIT_CH_MASK		0x00ff0000U
#define MTK_DPMAIF_MPIT_NET_SHIFT	24U
#define MTK_DPMAIF_MPIT_NET_MASK	0x07000000U
#define MTK_DPMAIF_MPIT_RSV2_SHIFT	27U
#define MTK_DPMAIF_MPIT_RSV2_MASK	0x78000000U
#define MTK_DPMAIF_MPIT_DP_SHIFT	31U
#define MTK_DPMAIF_MPIT_DP_MASK		0x80000000U

#define MTK_DPMAIF_MPIT_COUNTL_MASK	0x0000ffffU
#define MTK_DPMAIF_MPIT_FLOW_SHIFT	16U
#define MTK_DPMAIF_MPIT_FLOW_MASK	0x001f0000U
#define MTK_DPMAIF_MPIT_RSV3_SHIFT	21U
#define MTK_DPMAIF_MPIT_RSV3_MASK	0x00e00000U
#define MTK_DPMAIF_MPIT_CMD_SHIFT	24U
#define MTK_DPMAIF_MPIT_CMD_MASK	0x07000000U
#define MTK_DPMAIF_MPIT_HPIDX_SHIFT	27U
#define MTK_DPMAIF_MPIT_HPIDX_MASK	0xf8000000U

#define MTK_DPMAIF_MPIT_RSV4_MASK	0x00000007U
#define MTK_DPMAIF_MPIT_VBID_SHIFT	3U
#define MTK_DPMAIF_MPIT_VBID_MASK	0x0000fff8U
#define MTK_DPMAIF_MPIT_PRO_SHIFT	16U
#define MTK_DPMAIF_MPIT_PRO_MASK	0x00030000U
#define MTK_DPMAIF_MPIT_RSV5_SHIFT	18U
#define MTK_DPMAIF_MPIT_RSV5_MASK	0x00fc0000U
#define MTK_DPMAIF_MPIT_HASH_SHIFT	24U
#define MTK_DPMAIF_MPIT_HASH_MASK	0xff000000U

#define MTK_DPMAIF_MPIT_RSV6_SHIFT	11U
#define MTK_DPMAIF_MPIT_RSV6_MASK	0x0000f800U
#define MTK_DPMAIF_MPIT_RSV7_SHIFT	17U
#define MTK_DPMAIF_MPIT_RSV7_MASK	0x000e0000U
#define MTK_DPMAIF_MPIT_MR_SHIFT	20U
#define MTK_DPMAIF_MPIT_MR_MASK		0x00300000U
#define MTK_DPMAIF_MPIT_RSV8_SHIFT	22U
#define MTK_DPMAIF_MPIT_RSV8_MASK	0x00400000U
#define MTK_DPMAIF_MPIT_IP_SHIFT	23U
#define MTK_DPMAIF_MPIT_IP_MASK		0x00800000U

/* UL DRB (8 B, Gen97 v3) bitfields */
#define MTK_DPMAIF_DRB_DTYP_MASK	0x00000003U
#define MTK_DPMAIF_DRB_CBIT_SHIFT	2U
#define MTK_DPMAIF_DRB_CBIT_MASK	0x00000004U
#define MTK_DPMAIF_DRB_PD_RSV_SHIFT	3U
#define MTK_DPMAIF_DRB_PD_RSV_MASK	0x000000f8U
#define MTK_DPMAIF_DRB_PD_EXT_SHIFT	8U
#define MTK_DPMAIF_DRB_PD_EXT_MASK	0x0000ff00U
#define MTK_DPMAIF_DRB_LEN_SHIFT	16U
#define MTK_DPMAIF_DRB_LEN_MASK		0xffff0000U

#define MTK_DPMAIF_DRB_MSG_RSV_SHIFT	3U
#define MTK_DPMAIF_DRB_MSG_RSV_MASK	0x0000fff8U
#define MTK_DPMAIF_DRB_MSG_CNTL_MASK	0x0000ffffU
#define MTK_DPMAIF_DRB_MSG_CH_SHIFT	16U
#define MTK_DPMAIF_DRB_MSG_CH_MASK	0x00ff0000U
#define MTK_DPMAIF_DRB_MSG_NET_SHIFT	24U
#define MTK_DPMAIF_DRB_MSG_NET_MASK	0x07000000U
#define MTK_DPMAIF_DRB_MSG_R_SHIFT	27U
#define MTK_DPMAIF_DRB_MSG_R_MASK	0x08000000U
#define MTK_DPMAIF_DRB_MSG_IPV4_SHIFT	28U
#define MTK_DPMAIF_DRB_MSG_IPV4_MASK	0x10000000U
#define MTK_DPMAIF_DRB_MSG_L4_SHIFT	29U
#define MTK_DPMAIF_DRB_MSG_L4_MASK	0x20000000U
#define MTK_DPMAIF_DRB_MSG_RSV2_SHIFT	30U
#define MTK_DPMAIF_DRB_MSG_RSV2_MASK	0xc0000000U

/* LHIF header (4 B) bitfields */
#define MTK_DPMAIF_LHIF_PDCP_MASK	0x0000ffffU
#define MTK_DPMAIF_LHIF_FLOW_SHIFT	16U
#define MTK_DPMAIF_LHIF_FLOW_MASK	0x000f0000U
#define MTK_DPMAIF_LHIF_F_SHIFT		20U
#define MTK_DPMAIF_LHIF_F_MASK		0x00700000U
#define MTK_DPMAIF_LHIF_RSV_SHIFT	23U
#define MTK_DPMAIF_LHIF_RSV_MASK	0x00800000U
#define MTK_DPMAIF_LHIF_NETIF_SHIFT	24U
#define MTK_DPMAIF_LHIF_NETIF_MASK	0x1f000000U
#define MTK_DPMAIF_LHIF_NW_SHIFT	29U
#define MTK_DPMAIF_LHIF_NW_MASK		0xe0000000U

struct mtk_dpmaif_bat_desc {
	u64 dma_addr;
	u32 reserved;
};

struct mtk_dpmaif_pit_pd {
	u8 c_bit;
	u8 buffer_type;
	u16 buffer_id;		/* combined 16-bit BID: (h_bid << 13) | bid[12:0] */
	u16 data_len;
	u64 data_addr;
	u32 data_addr_hi_rsv;	/* upper 24 bits of word 2 (normally 0) */
	u8 pit_seq;
	u8 reserved2;
	u8 ig;
	u8 bi_f;
	u8 header_offset;
	u8 ulq_done;
	u8 dlq_done;
};

struct mtk_dpmaif_pit_msg {
	u8 c_bit;
	u8 check_sum;
	u8 error_bit;
	u8 src_qid;
	u8 hpc_idx;
	u8 reserved;
	u8 channel_id;
	u8 network_type;
	u8 reserved2;
	u8 dp;
	u16 count_l;
	u8 flow;
	u8 reserved3;
	u8 cmd;
	u8 hp_idx;
	u8 reserved4;
	u16 vbid;
	u8 pro;
	u8 reserved5;
	u8 hash;
	u8 pit_seq;
	u8 h_bid;
	u8 reserved6;
	u8 ig;
	u8 reserved7;
	u8 mr;
	u8 reserved8;
	u8 ip;
	u8 ulq_done;
	u8 dlq_done;
};

struct mtk_dpmaif_pit_desc {
	u8 packet_type;
	union {
		struct mtk_dpmaif_pit_pd pd;
		struct mtk_dpmaif_pit_msg msg;
	};
};

struct mtk_dpmaif_drb_pd_desc {
	u8 c_bit;
	u8 reserved;
	u16 data_len;
	u64 data_addr;
};

struct mtk_dpmaif_drb_msg_desc {
	u8 c_bit;
	u16 reserved;
	u16 packet_len;
	u16 count_l;
	u8 channel_id;
	u8 network_type;
	u8 r;
	u8 ipv4;
	u8 l4;
	u8 rsv;
};

struct mtk_dpmaif_drb_desc {
	u8 dtyp;
	union {
		struct mtk_dpmaif_drb_pd_desc pd;
		struct mtk_dpmaif_drb_msg_desc msg;
	};
};

struct mtk_dpmaif_lhif_hdr {
	u16 pdcp_count;
	u8 flow;
	u8 f;
	u8 reserved;
	u8 netif;
	u8 nw_type;
};

struct mtk_dpmaif_ring {
	u32 size;
	u32 wr_idx;
	u32 rd_idx;
	u32 rel_idx;
};

/* BAT descriptor pack / parse */
int mtk_dpmaif_pack_bat(const struct mtk_dpmaif_bat_desc *in,
			void *out, size_t out_len);
int mtk_dpmaif_parse_bat(const void *in, size_t in_len,
			 struct mtk_dpmaif_bat_desc *out);

/* PIT descriptor pack / parse */
int mtk_dpmaif_pack_pit(const struct mtk_dpmaif_pit_desc *in,
			void *out, size_t out_len);
int mtk_dpmaif_parse_pit(const void *in, size_t in_len,
			 struct mtk_dpmaif_pit_desc *out);

/* DRB descriptor pack / parse (Gen97 8-byte format) */
int mtk_dpmaif_pack_drb(const struct mtk_dpmaif_drb_desc *in,
			void *out, size_t out_len);
int mtk_dpmaif_parse_drb(const void *in, size_t in_len,
			 struct mtk_dpmaif_drb_desc *out);
int mtk_dpmaif_drb_entries_to_words(u32 entries, u32 *words);
int mtk_dpmaif_drb_words_to_entries(u32 words, u32 *entries);

/* LHIF header & CCMNI channel mapping */
int mtk_dpmaif_pack_lhif_hdr(const struct mtk_dpmaif_lhif_hdr *in,
			     void *out, size_t out_len);
int mtk_dpmaif_parse_lhif_hdr(const void *in, size_t in_len,
			      struct mtk_dpmaif_lhif_hdr *out);
int mtk_dpmaif_ccmni_to_ch(u8 ccmni_idx, u16 *rx_ch, u16 *tx_ch,
			   u16 *dl_ack_ch);

/* Ring index arithmetic, wrap, and full/empty helpers */
int mtk_dpmaif_ring_init(struct mtk_dpmaif_ring *ring, u32 size);
int mtk_dpmaif_ring_next_idx(u32 size, u32 idx, u32 cnt, u32 *next_out);
int mtk_dpmaif_ring_readable(u32 size, u32 rd_idx, u32 wr_idx, u32 *cnt_out);
int mtk_dpmaif_ring_writeable(u32 size, u32 rel_idx, u32 wr_idx, u32 *cnt_out);
int mtk_dpmaif_ring_releasable(u32 size, u32 rel_idx, u32 rd_idx, u32 *cnt_out);
bool mtk_dpmaif_ring_is_empty(const struct mtk_dpmaif_ring *ring);
bool mtk_dpmaif_ring_is_full(const struct mtk_dpmaif_ring *ring);
int mtk_dpmaif_ring_produce(struct mtk_dpmaif_ring *ring, u32 cnt);
int mtk_dpmaif_ring_consume(struct mtk_dpmaif_ring *ring, u32 cnt);
int mtk_dpmaif_ring_release(struct mtk_dpmaif_ring *ring, u32 cnt);

/* Checksum & packet length validation */
int mtk_dpmaif_validate_tx_pkt(u32 pkt_len, const u16 *seg_lens,
			       size_t seg_cnt, u32 mtu, u8 ip_ver,
			       bool csum_partial, bool *need_ipv4_csum,
			       bool *need_l4_csum);
int mtk_dpmaif_validate_rx_csum(u8 check_sum, u8 error_bit,
				bool *csum_unnecessary);
int mtk_dpmaif_validate_rx_pkt(const struct mtk_dpmaif_pit_msg *msg,
			       const struct mtk_dpmaif_pit_pd *pds,
			       size_t pd_cnt, u32 bat_buf_sz, u32 frg_buf_sz,
			       u32 mtu, u32 *total_len_out);

#endif /* __MTK_DPMAIF_DESC_H__ */
