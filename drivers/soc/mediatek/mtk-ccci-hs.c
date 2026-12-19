// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Pure, hardware-free helpers for MediaTek MT6855 / Gen97 CCCI handshake
 * (HS1 -> HS2 -> HS3) over SoC CCIF (#96).
 *
 * Contains zero MMIO, IRQ, SMC, or device-resource allocation calls.
 */

#include <linux/errno.h>
#include <linux/export.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/unaligned.h>
#ifdef __KERNEL__
#include <asm/barrier.h>
#include <linux/compiler.h>
#endif

#include "mtk-ccci-hs.h"

struct mtk_ccci_rt_feature_wire {
	u8 feature_id;
	u8 support_info;
	u8 reserved[2];
	__le32 data_len;
} __packed;

static u8 pack_feat(u8 mask, u8 ver)
{
	return (u8)((mask & 0x0fU) | ((ver & 0x0fU) << 4));
}

static u8 unpack_feat_mask(u8 val)
{
	return val & 0x0fU;
}

static u8 unpack_feat_ver(u8 val)
{
	return (val >> 4) & 0x0fU;
}

static int append_rt_tlv(u8 *dst, size_t cap, size_t *pos,
			 u8 feat_id, u8 mask, u8 ver,
			 const void *payload, u32 data_len)
{
	struct mtk_ccci_rt_feature_wire hdr;

	if (*pos > cap || cap - *pos < MTK_CCCI_RT_FEAT_HDR_SIZE)
		return -ENOSPC;
	if (data_len > cap - *pos - MTK_CCCI_RT_FEAT_HDR_SIZE)
		return -ENOSPC;

	hdr.feature_id = feat_id;
	hdr.support_info = pack_feat(mask, ver);
	hdr.reserved[0] = 0;
	hdr.reserved[1] = 0;
	hdr.data_len = cpu_to_le32(data_len);

	memcpy(dst + *pos, &hdr, sizeof(hdr));
	*pos += sizeof(hdr);

	if (data_len > 0 && payload) {
		memcpy(dst + *pos, payload, data_len);
		*pos += data_len;
	}

	return 0;
}

static void put_le32_at(void *base, size_t off, u32 val)
{
	put_unaligned_le32(val, (u8 *)base + off);
}

static void write_ccci_hdr(void *buf, u32 data0, u32 data1,
			   u16 ch, u16 seq, bool assert_bit, u32 reserved)
{
	u32 word2 = ((u32)ch & MTK_CCCI_HDR_CH_MASK) |
		    (((u32)seq << MTK_CCCI_HDR_SEQ_SHIFT) & MTK_CCCI_HDR_SEQ_MASK) |
		    (assert_bit ? MTK_CCCI_HDR_ASSERT_BIT : 0U);

	put_le32_at(buf, 0x00, data0);
	put_le32_at(buf, 0x04, data1);
	put_le32_at(buf, 0x08, word2);
	put_le32_at(buf, 0x0c, reserved);
}

static void read_ccci_hdr(const void *buf, u32 *data0, u32 *data1,
			  u16 *ch, u16 *seq, bool *assert_bit, u32 *reserved)
{
	u32 word2 = get_unaligned_le32((const u8 *)buf + 0x08);

	*data0 = get_unaligned_le32((const u8 *)buf + 0x00);
	*data1 = get_unaligned_le32((const u8 *)buf + 0x04);
	*ch = (u16)(word2 & MTK_CCCI_HDR_CH_MASK);
	*seq = (u16)((word2 & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT);
	*assert_bit = !!(word2 & MTK_CCCI_HDR_ASSERT_BIT);
	*reserved = get_unaligned_le32((const u8 *)buf + 0x0c);
}

enum mtk_ccci_ctrl_msg_kind mtk_ccci_classify_ctrl_msg(const void *buf, size_t len)
{
	u32 data0, data1, reserved;
	u16 ch, seq;
	bool assert_bit;

	if (!buf || len < MTK_CCCI_HDR_SIZE)
		return MTK_CCCI_CTRL_INVALID;

	read_ccci_hdr(buf, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	if (ch != MTK_CCCI_CH_CONTROL_RX)
		return MTK_CCCI_CTRL_INVALID;

	switch (data1) {
	case MTK_CCCI_MSG_MD_INIT_START_BOOT:
		return reserved == MTK_CCCI_CHK_ID_HS1 ?
			MTK_CCCI_CTRL_HS1 : MTK_CCCI_CTRL_HS3_READY;
	case MTK_CCCI_MSG_MD_EX:
		return MTK_CCCI_CTRL_MD_EX;
	case MTK_CCCI_MSG_MD_EX_REC_OK:
		return MTK_CCCI_CTRL_MD_EX_REC_OK;
	case MTK_CCCI_MSG_MD_EX_PASS:
		return MTK_CCCI_CTRL_MD_EX_PASS;
	case MTK_CCCI_MSG_DRV_VER_ERROR:
		return MTK_CCCI_CTRL_DRV_VER_ERROR;
	default:
		return MTK_CCCI_CTRL_UNKNOWN;
	}
}
EXPORT_SYMBOL_GPL(mtk_ccci_classify_ctrl_msg);

int mtk_ccci_parse_hs1(const void *buf, size_t len, struct mtk_ccci_hs1_info *out)
{
	const u8 *p = buf;
	u32 data0, data1, reserved;
	u32 head_pat, tail_pat;
	u16 ch, seq;
	bool assert_bit;
	size_t i;

	if (!buf || !out)
		return -EINVAL;

	if (len != MTK_CCCI_HS1_LEGACY_SIZE && len != MTK_CCCI_HS1_FULL_SIZE)
		return -EINVAL;

	read_ccci_hdr(buf, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	if (ch != MTK_CCCI_CH_CONTROL_RX ||
	    data1 != MTK_CCCI_MSG_MD_INIT_START_BOOT ||
	    reserved != MTK_CCCI_CHK_ID_HS1)
		return -EPROTO;

	memset(out, 0, sizeof(*out));
	out->data0 = data0;
	out->channel = ch;
	out->seq_num = seq;
	out->assert_bit = assert_bit;

	if (len == MTK_CCCI_HS1_LEGACY_SIZE) {
		out->has_feature_query = false;
		return 0;
	}

	/* struct md_query_ap_feature at +16: head(4), feat[64](64), tail(4) */
	head_pat = get_unaligned_le32(p + MTK_CCCI_HDR_SIZE);
	tail_pat = get_unaligned_le32(p + MTK_CCCI_HDR_SIZE + 4 + MTK_CCCI_FEATURE_COUNT);
	if (head_pat != MTK_CCCI_MD_FEATURE_PATTERN ||
	    tail_pat != MTK_CCCI_MD_FEATURE_PATTERN)
		return -EBADMSG;

	out->has_feature_query = true;
	for (i = 0; i < MTK_CCCI_FEATURE_COUNT; i++) {
		u8 raw = p[MTK_CCCI_HDR_SIZE + 4 + i];

		out->features[i].support_mask = unpack_feat_mask(raw);
		out->features[i].version = unpack_feat_ver(raw);
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_parse_hs1);

void mtk_ccci_hs2_cfg_init_gen97(struct mtk_ccci_hs2_cfg *cfg)
{
	if (!cfg)
		return;

	memset(cfg, 0, sizeof(*cfg));
	cfg->md_gen = 6297U;
	cfg->ccmni_mtu = MTK_CCCI_DEFAULT_NET_MTU;

	/* Mirrors config_ap_side_feature() in eccci/ccci_modem.c for md_gen=6297 */
	cfg->ap_features[MTK_CCCI_FT_BOOT_INFO].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_EXCEPTION_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_CCIF_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_SMART_LOGGING_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD1MD3_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_HIF_DMA_REMAP].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_RTC_32K_LESS].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_RANDOM_SEED].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_GPS_COCLOCK].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_SBP_ID].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_CCCI].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_CLIB_TIME].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_C2K].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_IMAGE_START_MEM].support_mask = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_CCISM_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_CCB_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_DHL_RAW_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_DT_NETD_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_DT_USB_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_EE_AFTER_EPOF].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_AP_CCMNI_MTU].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_CUSTOMER_VAL].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MISC_C2K_MEID].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_LWA_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_AUDIO_RAW_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MULTI_MD_MPU].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_CCISM_SMEM_EXP].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_PHY_CAPTURE].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_CONSYS_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_USIP_SMEM].support_mask = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_MTEE_SMEM_EN].support_mask = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_POS_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_UDC_RAW_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_WIFI_PROXY_SMEM].support_mask = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_NVRAM_CACHE_SMEM].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_SECURITY_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_MEM_AP_VIEW_INF].support_mask = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_AMMS_DRDI_COPY].support_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
	cfg->ap_features[MTK_CCCI_FT_MD_DATA_SMEM_INF].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
}
EXPORT_SYMBOL_GPL(mtk_ccci_hs2_cfg_init_gen97);

static void negotiate_feature(const struct mtk_ccci_feat_cap *md,
			      const struct mtk_ccci_feat_cap *ap,
			      u8 *out_mask, u8 *out_ver, int *err)
{
	*err = 0;

	if (md->support_mask == MTK_CCCI_FEAT_MUST_SUPPORT &&
	    ap->support_mask < MTK_CCCI_FEAT_MUST_SUPPORT) {
		*err = -EOPNOTSUPP;
		return;
	}

	switch (md->support_mask) {
	case MTK_CCCI_FEAT_NOT_EXIST:
	case MTK_CCCI_FEAT_MUST_SUPPORT:
		*out_mask = md->support_mask;
		*out_ver = md->version;
		break;
	case MTK_CCCI_FEAT_OPTIONAL_SUPPORT:
		if (md->version == ap->version &&
		    ap->support_mask >= MTK_CCCI_FEAT_MUST_SUPPORT)
			*out_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
		else
			*out_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
		*out_ver = ap->version;
		break;
	case MTK_CCCI_FEAT_BACKWARD_COMPAT:
		if (md->version >= ap->version &&
		    ap->support_mask >= MTK_CCCI_FEAT_MUST_SUPPORT)
			*out_mask = MTK_CCCI_FEAT_MUST_SUPPORT;
		else
			*out_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
		*out_ver = ap->version;
		break;
	default:
		*out_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
		*out_ver = ap->version;
		break;
	}
}

static void encode_shm_payload(const struct mtk_ccci_hs2_cfg *cfg,
			       enum mtk_ccci_smem_user_id uid,
			       u32 size_override, u8 payload[8],
			       u64 *announced_mask)
{
	u32 addr = cfg->smem[uid].md_view_phy;
	u32 size = size_override ? size_override : cfg->smem[uid].size;

	put_le32_at(payload, 0, addr);
	put_le32_at(payload, 4, size);
	if (size > 0 || addr > 0)
		*announced_mask |= (1ULL << uid);
}

static void encode_misc_words(u8 payload[16], u32 w0, u32 w1, u32 w2, u32 w3)
{
	put_le32_at(payload, 0, w0);
	put_le32_at(payload, 4, w1);
	put_le32_at(payload, 8, w2);
	put_le32_at(payload, 12, w3);
}

static bool smem_desc_in_bank4_nc(const struct mtk_ccci_hs2_cfg *cfg,
				  const struct mtk_ccci_smem_desc *desc,
				  u32 min_size)
{
	if (!desc->md_view_phy || !desc->size || desc->size < min_size)
		return false;
	if (desc->md_view_phy > ~(u32)0 - desc->size)
		return false;
	if (cfg->bank4_nc_size > 0 &&
	    (cfg->bank4_nc_md_phy > ~(u32)0 - cfg->bank4_nc_size ||
	     desc->md_view_phy < cfg->bank4_nc_md_phy ||
	     desc->md_view_phy + desc->size >
	     cfg->bank4_nc_md_phy + cfg->bank4_nc_size))
		return false;
	return true;
}

static int append_feature_payload(u8 *smem_buf, size_t smem_cap, size_t *pos,
				  u8 feat_id, u8 mask, u8 ver,
				  const struct mtk_ccci_hs2_cfg *cfg,
				  bool *multi_md_mpu, u64 *announced_mask)
{
	u8 payload[48];
	u32 ccb_total = 0;
	u32 i;

	if (mask != MTK_CCCI_FEAT_MUST_SUPPORT)
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, NULL, 0);

	memset(payload, 0, sizeof(payload));

	switch (feat_id) {
	case MTK_CCCI_FT_BOOT_INFO:
		encode_misc_words(payload, MTK_CCCI_CH_CONTROL_RX,
				  cfg->booting_start_id, cfg->boot_attributes, 0);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_EXCEPTION_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_MDCCCI_DBG,
				   MTK_CCCI_EE_SMEM_TOTAL_SIZE, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_CCIF_SMEM: {
		u32 ring_total = mtk_ccci_ccism_ringbuf_total_size_gen97(false);

		/*
		 * GPL md_ccif_ring_buf_init() sets ccism->size to the
		 * initialized Q0..Q15 ring total (ccci_hif_ccif.c:1818) before
		 * runtime-data prep (ccci_modem.c:1831-1837), rather than the
		 * larger LK reservation.
		 */
		if (!smem_desc_in_bank4_nc(cfg,
					   &cfg->smem[MTK_SMEM_USER_CCISM_MCU],
					   ring_total))
			return -EINVAL;
		encode_shm_payload(cfg, MTK_SMEM_USER_CCISM_MCU, ring_total,
				   payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask,
				     ver, payload, 8);
	}

	case MTK_CCCI_FT_CCISM_SMEM:
		if (!smem_desc_in_bank4_nc(cfg,
					   &cfg->smem[MTK_SMEM_USER_CCISM_SCP],
					   1U))
			return -EINVAL;
		encode_shm_payload(cfg, MTK_SMEM_USER_CCISM_SCP, 0, payload,
				   announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask,
				     ver, payload, 8);

	case MTK_CCCI_FT_CCB_SMEM:
		for (i = MTK_SMEM_USER_CCB_DHL; i <= MTK_SMEM_USER_CCB_META; i++) {
			if (cfg->smem[i].size > 0) {
				ccb_total += cfg->smem[i].size;
				*announced_mask |= (1ULL << i);
			}
		}
		if (cfg->smem[MTK_SMEM_USER_RAW_CCB_CTRL].size > 0 ||
		    cfg->smem[MTK_SMEM_USER_RAW_CCB_CTRL].md_view_phy > 0)
			*announced_mask |= (1ULL << MTK_SMEM_USER_RAW_CCB_CTRL);
		encode_misc_words(payload,
				  cfg->smem[MTK_SMEM_USER_RAW_CCB_CTRL].md_view_phy,
				  cfg->smem[MTK_SMEM_USER_RAW_CCB_CTRL].size,
				  cfg->smem[MTK_SMEM_USER_CCB_DHL].md_view_phy,
				  ccb_total);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_DHL_RAW_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_DHL, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_LWA_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_LWA, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_DATA_SMEM_INF:
		if (cfg->smem[MTK_SMEM_USER_MD_DATA].size == 0)
			return 0;
		encode_shm_payload(cfg, MTK_SMEM_USER_MD_DATA, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MULTI_MD_MPU:
		*multi_md_mpu = true;
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, NULL, 0);

	case MTK_CCCI_FT_DT_NETD_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_NETD, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_DT_USB_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_USB, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_SMART_LOGGING_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_SMART_LOGGING, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD1MD3_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_MD2MD, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MISC_HIF_DMA_REMAP:
	case MTK_CCCI_FT_MISC_RTC_32K_LESS:
	case MTK_CCCI_FT_MISC_GPS_COCLOCK:
	case MTK_CCCI_FT_EE_AFTER_EPOF:
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MISC_RANDOM_SEED:
		encode_misc_words(payload, cfg->random_seed, 0, 0, 0);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MISC_SBP_ID:
		encode_misc_words(payload, cfg->sbp_code, cfg->wm_id, 0, 0);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MISC_CCCI:
		encode_misc_words(payload, 0x3U, 0, 0, 0);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MISC_CLIB_TIME:
		encode_misc_words(payload,
				  (u32)(cfg->unix_sec & 0xffffffffULL),
				  (u32)(cfg->unix_sec >> 32),
				  cfg->tz_min, cfg->dst_time);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MISC_C2K:
		encode_misc_words(payload, cfg->c2k_flags, 0, 0, 0);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MD_IMAGE_START_MEM:
		put_le32_at(payload, 0, cfg->md_img_md_phy);
		put_le32_at(payload, 4, cfg->md_img_size);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_AP_CCMNI_MTU:
		put_le32_at(payload, 0, cfg->ccmni_mtu);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 4);

	case MTK_CCCI_FT_FAST_HEADER:
		put_le32_at(payload, 0, 1U);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 4);

	case MTK_CCCI_FT_AUDIO_RAW_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_AUDIO, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_CCISM_SMEM_EXP:
		encode_shm_payload(cfg, MTK_SMEM_USER_CCISM_MCU_EXP, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_PHY_CAPTURE:
		if (cfg->md_gen >= 6297U) {
			put_le32_at(payload, 0, 0);
			put_le32_at(payload, 4, cfg->sib_size);
		} else {
			encode_shm_payload(cfg, MTK_SMEM_USER_RAW_PHY_CAP, 0,
					   payload, announced_mask);
		}
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_UDC_RAW_SMEM:
		encode_misc_words(payload,
				  cfg->smem[MTK_SMEM_USER_RAW_UDC_DATA].md_view_phy,
				  cfg->smem[MTK_SMEM_USER_RAW_UDC_DATA].size,
				  cfg->smem[MTK_SMEM_USER_RAW_UDC_DESCTAB].md_view_phy,
				  cfg->smem[MTK_SMEM_USER_RAW_UDC_DESCTAB].size);
		if (cfg->smem[MTK_SMEM_USER_RAW_UDC_DATA].size > 0)
			*announced_mask |= (1ULL << MTK_SMEM_USER_RAW_UDC_DATA);
		if (cfg->smem[MTK_SMEM_USER_RAW_UDC_DESCTAB].size > 0)
			*announced_mask |= (1ULL << MTK_SMEM_USER_RAW_UDC_DESCTAB);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 16);

	case MTK_CCCI_FT_MD_CONSYS_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_MD_CONSYS, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_USIP_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_USIP, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_MTEE_SMEM_EN:
		put_le32_at(payload, 0, cfg->mtee_enabled);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 4);

	case MTK_CCCI_FT_MD_POS_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_RAW_AMMS_POS, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_WIFI_PROXY_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_MD_WIFI_PROXY, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_NVRAM_CACHE_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_MD_NVRAM_CACHE, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_SECURITY_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_SECURITY_SMEM, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_MD_MEM_AP_VIEW_INF:
		encode_misc_words(payload, 0U, cfg->bank0_size,
				  (u32)(cfg->bank0_ap_phy & 0xffffffffULL),
				  (u32)(cfg->bank0_ap_phy >> 32));
		encode_misc_words(payload + 16, cfg->bank4_nc_md_phy, cfg->bank4_nc_size,
				  (u32)(cfg->bank4_nc_ap_phy & 0xffffffffULL),
				  (u32)(cfg->bank4_nc_ap_phy >> 32));
		encode_misc_words(payload + 32, cfg->bank4_c_md_phy, cfg->bank4_c_size,
				  (u32)(cfg->bank4_c_ap_phy & 0xffffffffULL),
				  (u32)(cfg->bank4_c_ap_phy >> 32));
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 48);

	case MTK_CCCI_FT_AMMS_DRDI_COPY:
		encode_shm_payload(cfg, MTK_SMEM_USER_MD_DRDI, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	default:
		return 0;
	}
}

int mtk_ccci_build_hs2(const struct mtk_ccci_hs1_info *hs1,
		       const struct mtk_ccci_hs2_cfg *cfg,
		       void *sram_buf, size_t sram_cap,
		       void *smem_buf, size_t smem_cap,
		       struct mtk_ccci_hs2_result *res)
{
	u8 *smem = smem_buf;
	u8 *sram = sram_buf;
	u8 *payload;
	size_t smem_limit;
	size_t pos = 0;
	u64 announced_mask = 0;
	bool multi_md_mpu = false;
	u32 rt_md_phy;
	u32 pkt_sz;
	u8 i;
	int ret;

	if (!hs1 || !cfg || !sram_buf || !smem_buf || !res)
		return -EINVAL;

	if (!hs1->has_feature_query)
		return -EINVAL;

	rt_md_phy = cfg->smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].md_view_phy;
	if (!rt_md_phy ||
	    cfg->smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].size < MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ)
		return -EINVAL;

	smem_limit = smem_cap < MTK_CCCI_SMEM_RUNTIME_AP_SIZE ?
		     smem_cap : MTK_CCCI_SMEM_RUNTIME_AP_SIZE;

	for (i = 0; i < MTK_CCCI_FEATURE_COUNT; i++) {
		u8 mask = 0;
		u8 ver = 0;

		negotiate_feature(&hs1->features[i], &cfg->ap_features[i], &mask, &ver, &ret);
		if (ret)
			return ret;

		ret = append_feature_payload(smem, smem_limit, &pos, i, mask, ver,
					     cfg, &multi_md_mpu, &announced_mask);
		if (ret)
			return ret;
	}

	pkt_sz = multi_md_mpu ? MTK_CCCI_HS2_V2_1_PKT_SIZE : MTK_CCCI_HS2_V2_PKT_SIZE;
	if (sram_cap < pkt_sz)
		return -ENOSPC;

	memset(sram, 0, pkt_sz);
	write_ccci_hdr(sram, 0U, pkt_sz, MTK_CCCI_CH_CONTROL_TX, 0U, false,
		       MTK_CCCI_CHK_ID_HS1);
	payload = sram + MTK_CCCI_HDR_SIZE;

	/* Common ap_query_md_feature prefix (+0x00..+0x57) */
	put_le32_at(payload, 0x00, MTK_CCCI_AP_FEATURE_PATTERN);
	payload[0x04 + 1] = pack_feat(0U, 1U); /* feature_set[1] ver=1, mask=0 */
	put_le32_at(payload, 0x44, multi_md_mpu ?
		    MTK_CCCI_SHM_MULTI_MD_MPU : MTK_CCCI_SHM_INTERNAL_MODEM);
	put_le32_at(payload, 0x48, rt_md_phy);
	put_le32_at(payload, 0x4c, MTK_CCCI_SMEM_RUNTIME_AP_SIZE);
	put_le32_at(payload, 0x50, rt_md_phy + MTK_CCCI_SMEM_RUNTIME_AP_SIZE);
	put_le32_at(payload, 0x54, MTK_CCCI_SMEM_RUNTIME_MD_SIZE);

	if (multi_md_mpu) {
		put_le32_at(payload, 0x58, cfg->bank4_nc_md_phy);
		put_le32_at(payload, 0x5c, cfg->bank4_nc_size);
		put_le32_at(payload, 0x60, cfg->bank4_c_md_phy);
		put_le32_at(payload, 0x64, cfg->bank4_c_size);
		put_le32_at(payload, 0x98, MTK_CCCI_AP_FEATURE_PATTERN);
	} else {
		put_le32_at(payload, 0x58, cfg->bank4_nc_md_phy);
		put_le32_at(payload, 0x5c, cfg->bank4_nc_size);
		put_le32_at(payload, 0x60, MTK_CCCI_AP_FEATURE_PATTERN);
	}

	announced_mask |= (1ULL << MTK_SMEM_USER_RAW_RUNTIME_DATA);

	res->sram_len = pkt_sz;
	res->smem_len = (u32)pos;
	res->multi_md_mpu_support = multi_md_mpu;
	res->announced_smem_mask = announced_mask;
	res->feature_count = (u8)MTK_CCCI_FEATURE_COUNT;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_build_hs2);

int mtk_ccci_check_hs3(const void *buf, size_t len, struct mtk_ccci_hs3_info *out)
{
	u32 data0, data1, reserved;
	u16 ch, seq;
	bool assert_bit;

	if (!buf || !out)
		return -EINVAL;

	if (len < MTK_CCCI_HDR_SIZE)
		return -EINVAL;

	read_ccci_hdr(buf, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	if (ch != MTK_CCCI_CH_CONTROL_RX ||
	    data1 != MTK_CCCI_MSG_MD_NORMAL_BOOT ||
	    reserved == MTK_CCCI_CHK_ID_HS1)
		return -EPROTO;

	out->data0 = data0;
	out->channel = ch;
	out->seq_num = seq;
	out->assert_bit = assert_bit;
	out->boot_ready_id = reserved;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_check_hs3);

void mtk_ccci_hs_fsm_init(struct mtk_ccci_hs_fsm *fsm)
{
	if (!fsm)
		return;

	memset(fsm, 0, sizeof(*fsm));
	fsm->state = MTK_CCCI_HS_GATED;
	fsm->fail_reason = MTK_CCCI_FAIL_NONE;
	fsm->boot_timeout_ms = MTK_CCCI_BOOT_TIMEOUT_MS;
	fsm->ex_rec_ok_timeout_ms = MTK_CCCI_EX_REC_OK_TIMEOUT_MS;
	fsm->ex_pass_timeout_ms = MTK_CCCI_EX_PASS_TIMEOUT_MS;
}
EXPORT_SYMBOL_GPL(mtk_ccci_hs_fsm_init);

int mtk_ccci_hs_fsm_tick(struct mtk_ccci_hs_fsm *fsm, u64 now_ms)
{
	if (!fsm)
		return -EINVAL;

	switch (fsm->state) {
	case MTK_CCCI_HS_WAIT_HS1:
		if (!fsm->fs_ongoing && now_ms >= fsm->boot_deadline_ms) {
			fsm->state = MTK_CCCI_HS_EXCEPTION;
			fsm->fail_reason = MTK_CCCI_FAIL_HS1_TIMEOUT;
			return -ETIMEDOUT;
		}
		break;
	case MTK_CCCI_HS_WAIT_HS2_TX:
	case MTK_CCCI_HS_WAIT_HS3:
		if (!fsm->fs_ongoing && now_ms >= fsm->boot_deadline_ms) {
			fsm->state = MTK_CCCI_HS_EXCEPTION;
			fsm->fail_reason = MTK_CCCI_FAIL_HS2_TIMEOUT;
			return -ETIMEDOUT;
		}
		break;
	case MTK_CCCI_HS_EXCEPTION:
		if (fsm->fail_reason == MTK_CCCI_FAIL_EE &&
		    !fsm->ex_rec_ok_seen && now_ms >= fsm->ex_deadline_ms) {
			fsm->fail_reason = MTK_CCCI_FAIL_EX_REC_OK_TIMEOUT;
			return -ETIMEDOUT;
		}
		if ((fsm->fail_reason == MTK_CCCI_FAIL_EE ||
		     fsm->fail_reason == MTK_CCCI_FAIL_WDT) &&
		    !fsm->ex_pass_seen && now_ms >= fsm->ex_deadline_ms) {
			fsm->fail_reason = MTK_CCCI_FAIL_EX_PASS_TIMEOUT;
			return -ETIMEDOUT;
		}
		break;
	default:
		break;
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_hs_fsm_tick);

int mtk_ccci_hs_fsm_step(struct mtk_ccci_hs_fsm *fsm,
			 enum mtk_ccci_hs_event ev, u64 now_ms)
{
	int ret;

	if (!fsm)
		return -EINVAL;

	ret = mtk_ccci_hs_fsm_tick(fsm, now_ms);
	if (ret && ev != MTK_CCCI_FSM_EV_STOP)
		return ret;

	if (ev == MTK_CCCI_FSM_EV_FS_IN) {
		fsm->fs_ongoing = true;
		return 0;
	}
	if (ev == MTK_CCCI_FSM_EV_FS_OUT) {
		fsm->fs_ongoing = false;
		if (fsm->state == MTK_CCCI_HS_WAIT_HS1 ||
		    fsm->state == MTK_CCCI_HS_WAIT_HS2_TX ||
		    fsm->state == MTK_CCCI_HS_WAIT_HS3)
			fsm->boot_deadline_ms = now_ms + fsm->boot_timeout_ms;
		return 0;
	}

	if (ev == MTK_CCCI_FSM_EV_STOP) {
		if (fsm->state == MTK_CCCI_HS_GATED)
			return 0;
		if (fsm->state == MTK_CCCI_HS_STOPPING) {
			fsm->state = MTK_CCCI_HS_GATED;
			fsm->fs_ongoing = false;
			return 0;
		}
		fsm->state = MTK_CCCI_HS_STOPPING;
		fsm->fs_ongoing = false;
		return 0;
	}

	if (ev == MTK_CCCI_FSM_EV_MD_EX) {
		if (fsm->state == MTK_CCCI_HS_GATED || fsm->state == MTK_CCCI_HS_STOPPING) {
			fsm->fail_reason = MTK_CCCI_FAIL_INVALID_TRANSITION;
			return -EPROTO;
		}
		fsm->state = MTK_CCCI_HS_EXCEPTION;
		fsm->fail_reason = MTK_CCCI_FAIL_EE;
		fsm->ex_rec_ok_seen = false;
		fsm->ex_pass_seen = false;
		fsm->ex_deadline_ms = now_ms + fsm->ex_rec_ok_timeout_ms;
		return 0;
	}

	if (ev == MTK_CCCI_FSM_EV_WDT) {
		if (fsm->state == MTK_CCCI_HS_GATED || fsm->state == MTK_CCCI_HS_STOPPING) {
			fsm->fail_reason = MTK_CCCI_FAIL_INVALID_TRANSITION;
			return -EPROTO;
		}
		fsm->state = MTK_CCCI_HS_EXCEPTION;
		fsm->fail_reason = MTK_CCCI_FAIL_WDT;
		fsm->ex_rec_ok_seen = false;
		fsm->ex_pass_seen = false;
		fsm->ex_deadline_ms = now_ms + fsm->ex_pass_timeout_ms;
		return 0;
	}

	switch (fsm->state) {
	case MTK_CCCI_HS_GATED:
		if (ev == MTK_CCCI_FSM_EV_START) {
			fsm->state = MTK_CCCI_HS_WAIT_HS1;
			fsm->fail_reason = MTK_CCCI_FAIL_NONE;
			fsm->fs_ongoing = false;
			fsm->hs1_seen = false;
			fsm->hs2_sent = false;
			fsm->hs3_seen = false;
			fsm->ex_rec_ok_seen = false;
			fsm->ex_pass_seen = false;
			fsm->boot_deadline_ms = now_ms + fsm->boot_timeout_ms;
			return 0;
		}
		break;

	case MTK_CCCI_HS_WAIT_HS1:
		if (ev == MTK_CCCI_FSM_EV_HS1) {
			fsm->hs1_seen = true;
			fsm->state = MTK_CCCI_HS_WAIT_HS2_TX;
			return 0;
		}
		break;

	case MTK_CCCI_HS_WAIT_HS2_TX:
		if (ev == MTK_CCCI_FSM_EV_HS2_SENT) {
			fsm->hs2_sent = true;
			fsm->state = MTK_CCCI_HS_WAIT_HS3;
			return 0;
		}
		break;

	case MTK_CCCI_HS_WAIT_HS3:
		if (ev == MTK_CCCI_FSM_EV_HS3) {
			fsm->hs3_seen = true;
			fsm->fs_ongoing = false;
			fsm->state = MTK_CCCI_HS_READY;
			return 0;
		}
		break;

	case MTK_CCCI_HS_READY:
		/* Late/duplicate HS3 is ignored in eccci fsm_broadcast_state() */
		if (ev == MTK_CCCI_FSM_EV_HS3)
			return -EALREADY;
		break;

	case MTK_CCCI_HS_EXCEPTION:
		if (ev == MTK_CCCI_FSM_EV_MD_EX_REC_OK) {
			fsm->ex_rec_ok_seen = true;
			fsm->ex_deadline_ms = now_ms + fsm->ex_pass_timeout_ms;
			return 0;
		}
		if (ev == MTK_CCCI_FSM_EV_MD_EX_PASS) {
			fsm->ex_pass_seen = true;
			return 0;
		}
		break;

	case MTK_CCCI_HS_STOPPING:
		break;
	}

	fsm->fail_reason = MTK_CCCI_FAIL_INVALID_TRANSITION;
	return -EPROTO;
}
EXPORT_SYMBOL_GPL(mtk_ccci_hs_fsm_step);

/*
 * Gen97 CCIF queue buffer sizes (eccci/hif/ccci_hif_ccif.c:186-207):
 * rx_queue_buffer_size_up_95[], tx_queue_buffer_size_up_95[],
 * rx_exp_buffer_size_up_95[], tx_exp_buffer_size_up_95[].
 */
static const u32 gen97_rx_q_sizes[MTK_CCIF_QUEUE_NUM] = {
	80U * 1024U, 80U * 1024U, 40U * 1024U, 80U * 1024U,
	20U * 1024U, 20U * 1024U, 64U * 1024U, 0U,
	8U * 1024U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
};

static const u32 gen97_tx_q_sizes[MTK_CCIF_QUEUE_NUM] = {
	128U * 1024U, 40U * 1024U, 8U * 1024U, 40U * 1024U,
	20U * 1024U, 20U * 1024U, 64U * 1024U, 0U,
	8U * 1024U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
};

static const u32 gen97_rx_exp_sizes[MTK_CCIF_QUEUE_NUM] = {
	12U * 1024U, 32U * 1024U, 8U * 1024U, 0U,
	0U, 0U, 8U * 1024U, 0U,
	0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
};

static const u32 gen97_tx_exp_sizes[MTK_CCIF_QUEUE_NUM] = {
	12U * 1024U, 32U * 1024U, 8U * 1024U, 0U,
	0U, 0U, 8U * 1024U, 0U,
	0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
};

int mtk_ccci_ringbuf_create(void *buf, size_t buf_cap, u32 rx_size, u32 tx_size,
			    u32 *used_out)
{
	u64 buflen_64;
	u32 buflen;
	u8 *p = buf;

	if (used_out)
		*used_out = 0;

	if (!buf)
		return -EINVAL;

	buflen_64 = (u64)MTK_CCCI_RINGBUF_CTL_LEN + rx_size + tx_size;
	if (buflen_64 > 0x10000000ULL)
		return -EINVAL;

	buflen = (u32)buflen_64;
	if (buf_cap < buflen)
		return -ENOSPC;

	/* Matches ccci_create_ringbuf() in eccci/hif/ccci_ringbuf.c:145-173 */
	memset(p, 0, buflen);
	put_le32_at(p, 0x00, MTK_CCCI_RB_HDR_MAGIC);
	put_le32_at(p, 0x04, MTK_CCCI_RB_HDR_MAGIC);
	put_le32_at(p, 0x08, 0U);
	put_le32_at(p, 0x0c, 0U);
	put_le32_at(p, 0x10, rx_size);
	put_le32_at(p, 0x14, 0U);
	put_le32_at(p, 0x18, 0U);
	put_le32_at(p, 0x1c, tx_size);
	put_le32_at(p, (size_t)buflen - 8U, MTK_CCCI_RB_FTR_MAGIC);
	put_le32_at(p, (size_t)buflen - 4U, MTK_CCCI_RB_FTR_MAGIC);

	if (used_out)
		*used_out = buflen;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ringbuf_create);

int mtk_ccci_ccism_queue_geom_gen97(u32 qno, bool is_exp, u32 *off_out,
				    u32 *rx_sz_out, u32 *tx_sz_out)
{
	const u32 *rx_tbl = is_exp ? gen97_rx_exp_sizes : gen97_rx_q_sizes;
	const u32 *tx_tbl = is_exp ? gen97_tx_exp_sizes : gen97_tx_q_sizes;
	u32 off = 0;
	u32 i;

	if (qno >= MTK_CCIF_QUEUE_NUM)
		return -EINVAL;

	for (i = 0; i < qno; i++)
		off += MTK_CCCI_RINGBUF_CTL_LEN + rx_tbl[i] + tx_tbl[i];

	if (off_out)
		*off_out = off;
	if (rx_sz_out)
		*rx_sz_out = rx_tbl[qno];
	if (tx_sz_out)
		*tx_sz_out = tx_tbl[qno];

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ccism_queue_geom_gen97);

u32 mtk_ccci_ccism_ringbuf_total_size_gen97(bool is_exp)
{
	const u32 *rx_tbl = is_exp ? gen97_rx_exp_sizes : gen97_rx_q_sizes;
	const u32 *tx_tbl = is_exp ? gen97_tx_exp_sizes : gen97_tx_q_sizes;
	u32 total = 0;
	u32 i;

	for (i = 0; i < MTK_CCIF_QUEUE_NUM; i++)
		total += MTK_CCCI_RINGBUF_CTL_LEN + rx_tbl[i] + tx_tbl[i];

	return total;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ccism_ringbuf_total_size_gen97);

int mtk_ccci_ccism_ringbuf_init_gen97(void *smem_buf, size_t smem_cap,
				      bool is_exp, u32 *total_bytes_out)
{
	const u32 *rx_tbl = is_exp ? gen97_rx_exp_sizes : gen97_rx_q_sizes;
	const u32 *tx_tbl = is_exp ? gen97_tx_exp_sizes : gen97_tx_q_sizes;
	const u32 expected_total =
		mtk_ccci_ccism_ringbuf_total_size_gen97(is_exp);
	u8 *p = smem_buf;
	u32 total = 0;
	u32 i;
	int ret;

	if (total_bytes_out)
		*total_bytes_out = 0;

	if (!smem_buf)
		return -EINVAL;

	if (smem_cap < expected_total)
		return -ENOSPC;

	/* Matches memset_io(ccism->base_ap_view_vir, 0, ccism->size) */
	memset(p, 0, smem_cap);

	for (i = 0; i < MTK_CCIF_QUEUE_NUM; i++) {
		u32 used = 0;

		ret = mtk_ccci_ringbuf_create(p + total, smem_cap - total,
					      rx_tbl[i], tx_tbl[i], &used);
		if (ret)
			return ret;
		total += used;
	}

	if (total_bytes_out)
		*total_bytes_out = total;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ccism_ringbuf_init_gen97);

static void rb_copy_wrap(const u8 *rx_buf, u32 rx_len, u32 pos,
			 void *dst, u32 count)
{
	u32 first;

	if (!count)
		return;

	pos %= rx_len;
	first = rx_len - pos;
	if (count <= first) {
		memcpy(dst, rx_buf + pos, count);
	} else {
		memcpy(dst, rx_buf + pos, first);
		memcpy((u8 *)dst + first, rx_buf, count - first);
	}
}

static int ringbuf_inspect_common(const void *buf, size_t len,
				  bool allow_zero_rx,
				  struct mtk_ccci_ringbuf_info *info)
{
	const u8 *p;
	u64 total;

	if (!buf || !info)
		return -EINVAL;

	memset(info, 0, sizeof(*info));

	if (len < MTK_CCCI_RINGBUF_CTL_LEN)
		return -EPROTO;

	p = buf;
	if (get_unaligned_le32(p + 0x00) != MTK_CCCI_RB_HDR_MAGIC ||
	    get_unaligned_le32(p + 0x04) != MTK_CCCI_RB_HDR_MAGIC)
		return -EBADMSG;

	info->rx_read = get_unaligned_le32(p + 0x08);
	info->rx_write = get_unaligned_le32(p + 0x0c);
	info->rx_len = get_unaligned_le32(p + 0x10);
	info->tx_read = get_unaligned_le32(p + 0x14);
	info->tx_write = get_unaligned_le32(p + 0x18);
	info->tx_len = get_unaligned_le32(p + 0x1c);

	if (info->rx_len == 0) {
		if (!allow_zero_rx)
			return -EBADMSG;
	} else if (info->rx_len < MTK_CCCI_RB_PKT_HDR_LEN +
				  MTK_CCCI_RB_PKT_MIN_LEN +
				  MTK_CCCI_RB_PKT_FTR_LEN) {
		return -EBADMSG;
	}

	total = (u64)MTK_CCCI_RINGBUF_CTL_LEN + info->rx_len + info->tx_len;
	if (total > 0x10000000ULL)
		return -EBADMSG;
	if (len < total)
		return -EPROTO;

	if (info->rx_len == 0) {
		if (info->rx_read != 0 || info->rx_write != 0)
			return -EBADMSG;
	} else if (info->rx_read >= info->rx_len ||
		   info->rx_write >= info->rx_len) {
		return -EBADMSG;
	}

	if (info->tx_len == 0) {
		if (info->tx_read != 0 || info->tx_write != 0)
			return -EBADMSG;
	} else if (info->tx_read >= info->tx_len ||
		   info->tx_write >= info->tx_len) {
		return -EBADMSG;
	}

	if (get_unaligned_le32(p + (size_t)total - 8U) != MTK_CCCI_RB_FTR_MAGIC ||
	    get_unaligned_le32(p + (size_t)total - 4U) != MTK_CCCI_RB_FTR_MAGIC)
		return -EBADMSG;

	info->total_bytes = (u32)total;
	return 0;
}

int mtk_ccci_q0_ringbuf_inspect(const void *buf, size_t len,
				struct mtk_ccci_ringbuf_info *info)
{
	return ringbuf_inspect_common(buf, len, false, info);
}
EXPORT_SYMBOL_GPL(mtk_ccci_q0_ringbuf_inspect);

int mtk_ccci_ringbuf_inspect_q(const void *buf, size_t len,
			       struct mtk_ccci_ringbuf_info *info)
{
	return ringbuf_inspect_common(buf, len, true, info);
}
EXPORT_SYMBOL_GPL(mtk_ccci_ringbuf_inspect_q);

static void copy_sanitized_cstr(char *dst, size_t dst_sz, const u8 *src,
				size_t src_max)
{
	size_t i;

	if (!dst || dst_sz == 0)
		return;

	for (i = 0; i + 1 < dst_sz && i < src_max; i++) {
		u8 ch = src[i];

		if (ch == 0)
			break;
		dst[i] = (ch >= 0x20U && ch <= 0x7eU) ? (char)ch : '.';
	}
	dst[i] = '\0';
}

int mtk_ccci_parse_ee_smem(const void *mdccci_dbg, size_t mdccci_len,
			   const void *mdss_dbg, size_t mdss_len,
			   struct mtk_ccci_ee_dbg_info *out)
{
	const u8 *p;
	size_t i, words;

	if (!out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));

	if (mdccci_dbg && mdccci_len >= 4U) {
		p = mdccci_dbg;
		words = mdccci_len / 4U;
		for (i = 0; i < words; i++) {
			u32 w = get_unaligned_le32(p + i * 4U);

			if (i < 4U)
				out->mdccci_head[i] = w;
			if (w != 0U)
				out->mdccci_nonzero_words++;
		}
		if (mdccci_len >= MTK_CCCI_SMEM_OFF_SEQERR + 4U)
			out->mdccci_seqerr = get_unaligned_le32(p + MTK_CCCI_SMEM_OFF_SEQERR);
	}

	if (mdss_dbg && mdss_len >= 4U) {
		u32 verno, core_num;

		p = mdss_dbg;
		words = mdss_len / 4U;
		for (i = 0; i < words; i++) {
			u32 w = get_unaligned_le32(p + i * 4U);

			if (i < 4U)
				out->mdss_head[i] = w;
			if (w != 0U)
				out->mdss_nonzero_words++;
		}

		if (mdss_len >= MTK_CCCI_EX_OVERVIEW_MIN_SZ) {
			verno = get_unaligned_le32(p + 0x000);
			core_num = get_unaligned_le32(p + 0x004);
			if ((verno & MTK_CCCI_EX_OVERVIEW_VER_MASK) ==
			    MTK_CCCI_EX_OVERVIEW_VER_TAG &&
			    (verno & 0xFFFFU) == MTK_CCCI_EX_OVERVIEW_VER_V5 &&
			    core_num <= MTK_CCCI_EX_CORE_TOTAL_NUM) {
				u32 core_idx = 0;

				out->has_ex_overview_v5 = true;
				out->overview_verno = verno;
				out->core_num = core_num;
				for (i = 0; i < core_num; i++) {
					if (p[0x008 + i * 12U + 11U]) {
						core_idx = (u32)i;
						break;
					}
				}
				copy_sanitized_cstr(out->core_name,
						    sizeof(out->core_name),
						    p + 0x008 + core_idx * 12U,
						    11U);
				out->ex_type = get_unaligned_le16(p + 0x098);
				out->maincontent_type = p[0x09b];
				out->elm_status = p[0x09c];
				out->system_info1 = p[0x09d];
				out->system_info2 = p[0x09e];

				if (out->maincontent_type == 0U) {
					copy_sanitized_cstr(out->file_name,
							    sizeof(out->file_name),
							    p + 0x0a0, 256U);
					out->line_num = get_unaligned_le32(p + 0x1a0);
					out->code1 = get_unaligned_le32(p + 0x1a4);
					out->code2 = get_unaligned_le32(p + 0x1a8);
					out->code3 = get_unaligned_le32(p + 0x1ac);
					out->error_lr = get_unaligned_le32(p + 0x1b0);
				} else if (out->maincontent_type == 1U ||
					   out->maincontent_type == 2U) {
					out->code1 = get_unaligned_le32(p + 0x0a0);
					out->code2 = get_unaligned_le32(p + 0x0a4);
					out->code3 = get_unaligned_le32(p + 0x0a8);
					if (p[0x0ac] != 0xCCU && p[0x0ac] != 0U)
						copy_sanitized_cstr(out->offender,
								    sizeof(out->offender),
								    p + 0x0ac, 8U);
					out->error_pc = get_unaligned_le32(p + 0x0c4);
					out->error_lr = get_unaligned_le32(p + 0x0c8);
					out->error_addr = get_unaligned_le32(p + 0x0cc);
					if (p[0x0b5] == 1U && mdss_len > 0x0d4U)
						copy_sanitized_cstr(out->file_name,
								    sizeof(out->file_name),
								    p + 0x0d4,
								    mdss_len - 0x0d4U);
				}
			}
		}
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_parse_ee_smem);

static void rb_write_wrap(u8 *tx_buf, u32 tx_len, u32 pos,
			  const void *src, u32 count)
{
	u32 first;

	if (!count)
		return;

	pos %= tx_len;
	first = tx_len - pos;
	if (count <= first) {
		memcpy(tx_buf + pos, src, count);
	} else {
		memcpy(tx_buf + pos, src, first);
		memcpy(tx_buf, (const u8 *)src + first, count - first);
	}
}

static void rb_zero_wrap(u8 *tx_buf, u32 tx_len, u32 pos, u32 count)
{
	u32 first;

	if (!count)
		return;

	pos %= tx_len;
	first = tx_len - pos;
	if (count <= first) {
		memset(tx_buf + pos, 0, count);
	} else {
		memset(tx_buf + pos, 0, first);
		memset(tx_buf, 0, count - first);
	}
}

static int ringbuf_dequeue_common(const void *buf, size_t buf_len,
				  u32 start_pos, void *pkt_out,
				  size_t pkt_cap, size_t *pkt_len_out,
				  u32 *next_read_out)
{
	struct mtk_ccci_ringbuf_info info;
	const u8 *rx_buf;
	u8 hdr_raw[MTK_CCCI_RB_PKT_HDR_LEN];
	u8 ftr_raw[MTK_CCCI_RB_PKT_FTR_LEN];
	u32 read_pos, avail, hdr_magic, pkt_len, padded_len;
	u32 payload_pos, ftr_pos;
	int ret;

	if (pkt_len_out)
		*pkt_len_out = 0;

	if (!buf || !pkt_out || !pkt_len_out || !next_read_out)
		return -EINVAL;

	ret = mtk_ccci_q0_ringbuf_inspect(buf, buf_len, &info);
	if (ret)
		return ret;

	if (start_pos == MTK_CCCI_RB_CURSOR_INIT) {
		read_pos = info.rx_read;
	} else {
		if (start_pos >= info.rx_len)
			return -EINVAL;
		read_pos = start_pos;
	}

	avail = (info.rx_write >= read_pos) ?
		(info.rx_write - read_pos) :
		(info.rx_len - read_pos + info.rx_write);
	if (!avail) {
		*next_read_out = read_pos;
		return -EAGAIN;
	}
	if (avail < MTK_CCCI_RB_PKT_HDR_LEN)
		return -EPROTO;

	rx_buf = (const u8 *)buf + MTK_CCCI_RB_HDR_SIZE +
		 MTK_CCCI_RB_CTRL_STRUCT_SIZE;
	rb_copy_wrap(rx_buf, info.rx_len, read_pos, hdr_raw, sizeof(hdr_raw));
	hdr_magic = get_unaligned_le32(hdr_raw);
	pkt_len = get_unaligned_le32(hdr_raw + 4U);
	if (hdr_magic != MTK_CCCI_RB_PKT_HDR_MAGIC)
		return -EBADMSG;

	if (pkt_len < MTK_CCCI_RB_PKT_MIN_LEN ||
	    pkt_len > info.rx_len - (MTK_CCCI_RB_PKT_HDR_LEN +
				     MTK_CCCI_RB_PKT_FTR_LEN))
		return -EBADMSG;

	padded_len = (pkt_len + MTK_CCCI_RB_PKT_HDR_LEN +
		      MTK_CCCI_RB_PKT_FTR_LEN + 7U) & ~7U;
	if (padded_len > avail || padded_len >= info.rx_len)
		return -EPROTO;

	ftr_pos = (read_pos + padded_len - MTK_CCCI_RB_PKT_FTR_LEN) % info.rx_len;
	rb_copy_wrap(rx_buf, info.rx_len, ftr_pos, ftr_raw, sizeof(ftr_raw));
	if (get_unaligned_le32(ftr_raw) != MTK_CCCI_RB_PKT_FTR_MAGIC ||
	    get_unaligned_le32(ftr_raw + 4U) != MTK_CCCI_RB_PKT_FTR_MAGIC)
		return -EBADMSG;

	if ((size_t)pkt_len > pkt_cap) {
		*pkt_len_out = pkt_len;
		return -ENOSPC;
	}

	payload_pos = (read_pos + MTK_CCCI_RB_PKT_HDR_LEN) % info.rx_len;
	rb_copy_wrap(rx_buf, info.rx_len, payload_pos, pkt_out, pkt_len);
	*pkt_len_out = pkt_len;
	*next_read_out = (read_pos + padded_len) % info.rx_len;
	return 0;
}

int mtk_ccci_q0_ringbuf_dequeue_ro(const void *buf, size_t buf_len,
				   u32 *rx_cursor_io, void *pkt_out,
				   size_t pkt_cap, size_t *pkt_len_out)
{
	u32 next_read = 0;
	int ret;

	if (!rx_cursor_io)
		return -EINVAL;

	ret = ringbuf_dequeue_common(buf, buf_len, *rx_cursor_io, pkt_out,
				     pkt_cap, pkt_len_out, &next_read);
	if (ret == 0 || ret == -EAGAIN)
		*rx_cursor_io = next_read;
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_ccci_q0_ringbuf_dequeue_ro);

int mtk_ccci_ringbuf_dequeue_rx(void *buf, size_t buf_len, void *pkt_out,
				size_t pkt_cap, size_t *pkt_len_out)
{
	u32 next_read = 0;
	int ret;

	ret = ringbuf_dequeue_common(buf, buf_len, MTK_CCCI_RB_CURSOR_INIT,
				     pkt_out, pkt_cap, pkt_len_out, &next_read);
	if (ret == 0) {
		/* Matches ccci_ringbuf_move_rpointer() (ccci_ringbuf.c:375-395) */
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		put_le32_at(buf, 0x08, next_read);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	}
	return ret;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ringbuf_dequeue_rx);

int mtk_ccci_ringbuf_enqueue_tx(void *buf, size_t buf_len, const void *pkt,
				size_t pkt_len)
{
	struct mtk_ccci_ringbuf_info info;
	u8 hdr_raw[MTK_CCCI_RB_PKT_HDR_LEN];
	u8 ftr_raw[MTK_CCCI_RB_PKT_FTR_LEN];
	u8 *tx_buf;
	u32 aligned_data_len, need, avail, w;
	int ret;

	if (!buf || !pkt)
		return -EINVAL;

	ret = mtk_ccci_ringbuf_inspect_q(buf, buf_len, &info);
	if (ret)
		return ret;

	if (info.tx_len < MTK_CCCI_RB_PKT_HDR_LEN + MTK_CCCI_RB_PKT_MIN_LEN +
			  MTK_CCCI_RB_PKT_FTR_LEN)
		return -EBADMSG;

	if (pkt_len < MTK_CCCI_RB_PKT_MIN_LEN ||
	    pkt_len > info.tx_len - (MTK_CCCI_RB_PKT_HDR_LEN +
				     MTK_CCCI_RB_PKT_FTR_LEN))
		return -EINVAL;

	/* Matches ccci_ringbuf_writeable()/write() (ccci_ringbuf.c:176-266) */
	aligned_data_len = ((u32)pkt_len + 7U) & ~7U;
	need = MTK_CCCI_RB_PKT_HDR_LEN + aligned_data_len +
	       MTK_CCCI_RB_PKT_FTR_LEN;
	if (info.tx_read == info.tx_write)
		avail = info.tx_len - 1U;
	else if (info.tx_read < info.tx_write)
		avail = info.tx_len - info.tx_write - 1U + info.tx_read;
	else
		avail = info.tx_read - info.tx_write - 1U;

	if (need >= avail)
		return -ENOSPC;

	tx_buf = (u8 *)buf + MTK_CCCI_RB_HDR_SIZE +
		 MTK_CCCI_RB_CTRL_STRUCT_SIZE + info.rx_len;

	put_le32_at(hdr_raw, 0, MTK_CCCI_RB_PKT_HDR_MAGIC);
	put_le32_at(hdr_raw, 4, (u32)pkt_len);
	put_le32_at(ftr_raw, 0, MTK_CCCI_RB_PKT_FTR_MAGIC);
	put_le32_at(ftr_raw, 4, MTK_CCCI_RB_PKT_FTR_MAGIC);

	w = info.tx_write;
	rb_write_wrap(tx_buf, info.tx_len, w, hdr_raw, sizeof(hdr_raw));
	w = (w + MTK_CCCI_RB_PKT_HDR_LEN) % info.tx_len;
	rb_write_wrap(tx_buf, info.tx_len, w, pkt, (u32)pkt_len);
	if (aligned_data_len > (u32)pkt_len)
		rb_zero_wrap(tx_buf, info.tx_len,
			     (w + (u32)pkt_len) % info.tx_len,
			     aligned_data_len - (u32)pkt_len);
	w = (w + aligned_data_len) % info.tx_len;
	rb_write_wrap(tx_buf, info.tx_len, w, ftr_raw, sizeof(ftr_raw));
	w = (w + MTK_CCCI_RB_PKT_FTR_LEN) % info.tx_len;

#ifdef __KERNEL__
	wmb(); /* Drain WC payload/header writes before readback sync */
	(void)READ_ONCE(*(const u8 *)(tx_buf +
				      ((w + info.tx_len -
					MTK_CCCI_RB_PKT_FTR_LEN) %
				       info.tx_len)));
	mb(); /* Ensure MEMREMAP_WC payload retires to DRAM before tx_write */
#else
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
	put_le32_at(buf, 0x18, w);
#ifdef __KERNEL__
	wmb(); /* Drain tx_write update before readback sync */
	(void)READ_ONCE(*(const u32 *)((const u8 *)buf + 0x18));
	mb(); /* Ensure tx_write retires to DRAM before CCIF kick */
#else
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ringbuf_enqueue_tx);

static int parse_tlv_req_common(const void *buf, size_t len,
				u16 expected_ch, u32 max_reserved,
				u32 max_args, size_t max_buf_len,
				bool reject_send_again, bool check_data1_len,
				bool reject_zero_arg,
				u32 *data0_out, u32 *data1_out,
				u16 *ch_out, u16 *seq_out, bool *assert_out,
				u32 *reserved_out, u32 *op_id_out,
				u32 *argc_out, struct mtk_ccci_rpc_arg *args_out)
{
	const u8 *p = buf;
	size_t off, parse_end;
	u32 data0, data1, reserved, op_id, argc, i;
	u16 ch, seq;
	bool assert_bit;

	if (!buf || !args_out)
		return -EINVAL;

	if (len < MTK_CCCI_RPC_HDR_SIZE || len > max_buf_len)
		return -EINVAL;

	read_ccci_hdr(buf, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	if (ch != expected_ch || reserved > max_reserved)
		return -EPROTO;

	if (reject_send_again && (data0 & MTK_CCCI_FS_REQ_SEND_AGAIN))
		return -EOPNOTSUPP;

	if (check_data1_len &&
	    (data1 < MTK_CCCI_FS_HDR_SIZE || (size_t)data1 > len))
		return -EPROTO;

	parse_end = check_data1_len ? (size_t)data1 : len;

	op_id = get_unaligned_le32(p + 0x10);
	argc = get_unaligned_le32(p + 0x14);
	if (argc > max_args)
		return -EPROTO;

	*data0_out = data0;
	*data1_out = data1;
	*ch_out = ch;
	*seq_out = seq;
	*assert_out = assert_bit;
	*reserved_out = reserved;
	*op_id_out = op_id;
	*argc_out = argc;

	off = MTK_CCCI_RPC_HDR_SIZE;
	for (i = 0; i < argc; i++) {
		u32 arg_len, aligned_len;

		if (parse_end - off < 4U)
			return -EPROTO;
		arg_len = get_unaligned_le32(p + off);
		off += 4U;

		if (reject_zero_arg && arg_len == 0U)
			return -EPROTO;
		if (arg_len >= parse_end || arg_len > parse_end - off)
			return -EPROTO;
		aligned_len = (arg_len + 3U) & ~3U;
		if (aligned_len > parse_end - off)
			return -EPROTO;

		args_out[i].len = arg_len;
		args_out[i].data = p + off;
		off += aligned_len;
	}

	return 0;
}

static int build_tlv_reply_common(u32 data0, u32 reserved, u16 tx_ch,
				  u16 tx_seq, bool assert_bit,
				  u32 resp_op_id,
				  const struct mtk_ccci_rpc_arg *out_args,
				  u32 out_argc, u32 max_args,
				  size_t max_pkt_size,
				  void *reply_buf, size_t reply_cap,
				  size_t *reply_len_out)
{
	u8 *dst = reply_buf;
	size_t off;
	u32 i;

	if (reply_len_out)
		*reply_len_out = 0;

	if (!reply_buf || !reply_len_out)
		return -EINVAL;
	if (out_argc > max_args)
		return -EINVAL;
	if (out_argc > 0 && !out_args)
		return -EINVAL;

	off = MTK_CCCI_RPC_HDR_SIZE;
	for (i = 0; i < out_argc; i++) {
		u32 arg_len = out_args[i].len;
		u32 aligned_len;

		if (arg_len > max_pkt_size)
			return -ENOSPC;
		if (arg_len > 0 && !out_args[i].data)
			return -EINVAL;
		aligned_len = (arg_len + 3U) & ~3U;
		if (off + 4U + aligned_len > max_pkt_size)
			return -ENOSPC;
		if (off + 4U + aligned_len > reply_cap)
			return -ENOSPC;
		off += 4U + aligned_len;
	}

	if (off > reply_cap)
		return -ENOSPC;

	write_ccci_hdr(dst, data0, (u32)off, tx_ch, tx_seq, assert_bit,
		       reserved);
	put_le32_at(dst, 0x10, resp_op_id);
	put_le32_at(dst, 0x14, out_argc);

	off = MTK_CCCI_RPC_HDR_SIZE;
	for (i = 0; i < out_argc; i++) {
		u32 arg_len = out_args[i].len;
		u32 aligned_len = (arg_len + 3U) & ~3U;

		put_le32_at(dst, off, arg_len);
		off += 4U;
		if (arg_len > 0)
			memcpy(dst + off, out_args[i].data, arg_len);
		if (aligned_len > arg_len)
			memset(dst + off + arg_len, 0, aligned_len - arg_len);
		off += aligned_len;
	}

	*reply_len_out = off;
	return 0;
}

int mtk_ccci_rpc_parse_req(const void *buf, size_t len,
			   struct mtk_ccci_rpc_req *out)
{
	if (!out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	return parse_tlv_req_common(buf, len, MTK_CCCI_CH_RPC_RX,
				    MTK_CCCI_RPC_REQ_BUF_NUM,
				    MTK_CCCI_RPC_MAX_ARG_NUM,
				    MTK_CCCI_RPC_MAX_BUF_SIZE,
				    false, false, false,
				    &out->data0, &out->data1,
				    &out->channel, &out->seq_num,
				    &out->assert_bit, &out->reserved,
				    &out->op_id, &out->para_num, out->args);
}
EXPORT_SYMBOL_GPL(mtk_ccci_rpc_parse_req);

int mtk_ccci_rpc_build_reply(const struct mtk_ccci_rpc_req *req,
			     u16 tx_seq, bool assert_bit,
			     const struct mtk_ccci_rpc_arg *out_args,
			     u32 out_para_num,
			     void *reply_buf, size_t reply_cap,
			     size_t *reply_len_out)
{
	if (!req) {
		if (reply_len_out)
			*reply_len_out = 0;
		return -EINVAL;
	}

	return build_tlv_reply_common(req->data0, req->reserved,
				      MTK_CCCI_CH_RPC_TX, tx_seq, assert_bit,
				      req->op_id | MTK_CCCI_RPC_API_RESP_ID,
				      out_args, out_para_num,
				      MTK_CCCI_RPC_MAX_ARG_NUM,
				      MTK_CCCI_RPC_MAX_BUF_SIZE,
				      reply_buf, reply_cap, reply_len_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_rpc_build_reply);

const char *mtk_ccci_rpc_map_gpio_name(const char *md_name, size_t len)
{
	/* Matches gpio_mapping_table[] in eccci/port/port_rpc.c:49-72 */
	static const struct {
		const char *md_name;
		const char *dts_name;
	} map[] = {
		{ "GPIO_FDD_Band_Support_Detection_1",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_1ST_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_2",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_2ND_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_3",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_3RD_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_4",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_4TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_5",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_5TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_6",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_6TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_7",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_7TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_8",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_8TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_9",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_9TH_PIN" },
		{ "GPIO_FDD_Band_Support_Detection_A",
		  "GPIO_FDD_BAND_SUPPORT_DETECT_ATH_PIN" },
		{ "GPIO_RF_PWREN_RST_PIN",
		  "GPIO_RF_PWREN_RST_PIN" },
		{ NULL, NULL },
	};
	size_t i, n;

	if (!md_name || len == 0)
		return NULL;

	for (n = 0; n < len && md_name[n] != '\0'; n++)
		;
	if (n == 0)
		return NULL;

	for (i = 0; map[i].md_name; i++) {
		if (strncmp(md_name, map[i].md_name, n) == 0 &&
		    map[i].md_name[n] == '\0')
			return map[i].dts_name;
	}

	return NULL;
}
EXPORT_SYMBOL_GPL(mtk_ccci_rpc_map_gpio_name);

int mtk_ccci_rpc_eint_attr_val(const struct mtk_ccci_rpc_sim_eint_attr *attr,
			       u32 query_type, int *val_out)
{
	int val = MTK_CCCI_ERR_SIM_EINT_QUERY_TYPE;

	if (!attr || !val_out)
		return MTK_CCCI_ERR_SIM_EINT_NULL_PTR;

	if (query_type >= MTK_CCCI_SIM_EINT_MAX)
		return MTK_CCCI_ERR_SIM_EINT_QUERY_TYPE;

	/* Mirrors get_eint_attr_val() in eccci/port/port_rpc.c:223-285 */
	switch (query_type) {
	case MTK_CCCI_SIM_EINT_NUM:
		if (attr->has_irq)
			val = (int)attr->irq_num;
		break;
	case MTK_CCCI_SIM_EINT_DEBOUNCE:
		if (attr->has_debounce)
			val = (int)(attr->debounce_us / 1000U);
		break;
	case MTK_CCCI_SIM_EINT_POLA:
		if (attr->has_irq) {
			if (attr->irq_flags == 1U || attr->irq_flags == 2U ||
			    attr->irq_flags == 4U || attr->irq_flags == 8U)
				val = (attr->irq_flags & 0x5U) ? 1 : 0;
			else
				val = -1;
		}
		break;
	case MTK_CCCI_SIM_EINT_SENS:
		if (attr->has_irq) {
			if (attr->irq_flags == 1U || attr->irq_flags == 2U ||
			    attr->irq_flags == 4U || attr->irq_flags == 8U)
				val = (attr->irq_flags & 0x3U) ? 1 : 0;
			else
				val = -1;
		}
		break;
	case MTK_CCCI_SIM_EINT_SOCKE:
		if (attr->has_sockettype)
			val = (int)attr->sockettype;
		break;
	case MTK_CCCI_SIM_EINT_DEDICATEDEN:
		if (attr->has_dedicated)
			val = (int)attr->dedicated;
		break;
	case MTK_CCCI_SIM_EINT_SRCPIN:
		if (attr->has_src_pin)
			val = (int)attr->src_pin;
		break;
	default:
		return MTK_CCCI_ERR_SIM_EINT_QUERY_TYPE;
	}

	*val_out = val;
	return val >= 0 ? 0 : MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
}
EXPORT_SYMBOL_GPL(mtk_ccci_rpc_eint_attr_val);

static int amms_drdi_handle_init(const u8 *req_buf,
				 struct mtk_ccci_amms_drdi_state *state,
				 u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE],
				 s32 *ret_val_out)
{
	u8 seq_id = req_buf[1];
	u8 ver = req_buf[4];
	u8 total_num = req_buf[5];
	u32 i;

	if (!state || !state->ready || !state->drdi_img_size) {
		resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		resp_buf[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
		resp_buf[6] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		*ret_val_out = -1;
		return 0;
	}

	resp_buf[1] = seq_id;
	if (ver != MTK_CCCI_RPC_AMMS_DRDI_INIT_VER ||
	    total_num > MTK_CCCI_RPC_AMMS_DRDI_MAX_SETS) {
		resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		resp_buf[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
		resp_buf[6] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		*ret_val_out = -1;
		return 0;
	}

	resp_buf[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
	state->total_sets = total_num;
	for (i = 0; i < total_num; i++) {
		u32 start_addr = get_unaligned_le32(req_buf + 8U + i * 8U);
		u32 size = get_unaligned_le32(req_buf + 8U + i * 8U + 4U);

		if ((u64)start_addr + (u64)size > (u64)state->drdi_img_size) {
			resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_RANGE_ERR;
			resp_buf[6] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
			*ret_val_out = -1;
			return 0;
		}
	}

	resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_OK;
	resp_buf[5] = (state->copy_state == 1) ?
		MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL : 0U;
	resp_buf[6] = MTK_CCCI_RPC_AMMS_DRDI_STAT_OK;
	*ret_val_out = 0;
	return 0;
}

static int amms_drdi_handle_copy(const u8 *req_buf,
				 struct mtk_ccci_amms_drdi_state *state,
				 const struct mtk_ccci_amms_drdi_copy_ops *ops,
				 u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE],
				 s32 *ret_val_out)
{
	u8 seq_id = req_buf[1];
	u8 is_last = req_buf[4];
	u32 total_sets;
	u32 i;

	if (!state || !state->ready || !state->drdi_img_size ||
	    !state->smem_size) {
		resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		*ret_val_out = -1;
		return 0;
	}

	resp_buf[1] = seq_id;
	total_sets = state->total_sets < MTK_CCCI_RPC_AMMS_DRDI_MAX_SETS ?
		state->total_sets : MTK_CCCI_RPC_AMMS_DRDI_MAX_SETS;

	for (i = 0; i < total_sets; i++) {
		size_t off = 8U + (size_t)i * 12U;
		u32 src_off = get_unaligned_le32(req_buf + off);
		u32 dst_off = get_unaligned_le32(req_buf + off + 4U);
		u32 len = get_unaligned_le32(req_buf + off + 8U);

		if (len == 0U)
			continue;
		if (len > state->smem_size ||
		    (u64)src_off + (u64)len > (u64)state->drdi_img_size ||
		    (u64)dst_off + (u64)len > (u64)state->smem_size) {
			state->copy_state = -1;
			resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
			*ret_val_out = -1;
			return 0;
		}
	}

	if (state->copy_state == 1) {
		resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_OK;
		*ret_val_out = 0;
		return 0;
	}

	resp_buf[4] = (is_last == MTK_CCCI_RPC_AMMS_DRDI_COPY_LAST) ?
		0U : MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;

	for (i = 0; i < total_sets; i++) {
		size_t off = 8U + (size_t)i * 12U;
		u32 src_off = get_unaligned_le32(req_buf + off);
		u32 dst_off = get_unaligned_le32(req_buf + off + 4U);
		u32 len = get_unaligned_le32(req_buf + off + 8U);

		if (len == 0U)
			continue;
		if (!ops || !ops->copy_slice ||
		    ops->copy_slice(ops->priv, src_off, dst_off, len) != 0) {
			state->copy_state = -1;
			resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
			*ret_val_out = -1;
			return 0;
		}
		state->copy_state =
			(is_last == MTK_CCCI_RPC_AMMS_DRDI_COPY_LAST) ? 1 : 0;
	}

	resp_buf[0] = (state->copy_state == -1) ?
		MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL :
		MTK_CCCI_RPC_AMMS_DRDI_STAT_OK;
	*ret_val_out = 0;
	return 0;
}

int mtk_ccci_rpc_handle_amms_drdi(const u8 *req_buf, size_t req_len,
				  struct mtk_ccci_amms_drdi_state *state,
				  const struct mtk_ccci_amms_drdi_copy_ops *ops,
				  u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE],
				  s32 *ret_val_out)
{
	if (!req_buf || !resp_buf || !ret_val_out)
		return -EINVAL;

	memset(resp_buf, 0, MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE);
	if (req_len != MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE) {
		*ret_val_out = -1;
		return 0;
	}

	switch (req_buf[0]) {
	case MTK_CCCI_RPC_AMMS_DRDI_CMD_INIT:
		return amms_drdi_handle_init(req_buf, state, resp_buf,
					     ret_val_out);
	case MTK_CCCI_RPC_AMMS_DRDI_CMD_COPY:
		return amms_drdi_handle_copy(req_buf, state, ops, resp_buf,
					     ret_val_out);
	default:
		resp_buf[0] = MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL;
		resp_buf[1] = req_buf[1];
		*ret_val_out = -1;
		return 0;
	}
}
EXPORT_SYMBOL_GPL(mtk_ccci_rpc_handle_amms_drdi);

static int fs_parse_req_limit(const void *buf, size_t len, size_t max_buf_len,
			      struct mtk_ccci_fs_req *out)
{
	if (!out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	return parse_tlv_req_common(buf, len, MTK_CCCI_CH_FS_RX,
				    MTK_CCCI_FS_REQ_BUF_NUM - 1U,
				    MTK_CCCI_FS_MAX_ARG_NUM,
				    max_buf_len,
				    true, true, true,
				    &out->data0, &out->data1,
				    &out->channel, &out->seq_num,
				    &out->assert_bit, &out->reserved,
				    &out->op_id, &out->argc, out->args);
}

int mtk_ccci_fs_parse_req(const void *buf, size_t len,
			  struct mtk_ccci_fs_req *out)
{
	return fs_parse_req_limit(buf, len, MTK_CCCI_FS_MAX_BUF_SIZE, out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_parse_req);

int mtk_ccci_fs_parse_req_full(const void *buf, size_t len,
			       struct mtk_ccci_fs_req *out)
{
	return fs_parse_req_limit(buf, len, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_parse_req_full);

int mtk_ccci_fs_rx_feed(struct mtk_ccci_fs_rx_slots *slots,
			const void *pkt, size_t pkt_len,
			const u8 **full_buf_out, size_t *full_len_out)
{
	struct mtk_ccci_fs_rx_slot *slot;
	u32 data0, data1, reserved, frag_payload, total;
	u16 ch, seq;
	bool assert_bit, send_again;

	if (full_buf_out)
		*full_buf_out = NULL;
	if (full_len_out)
		*full_len_out = 0;

	if (!slots || !pkt || !full_buf_out || !full_len_out)
		return -EINVAL;
	if (pkt_len < 20U || pkt_len > MTK_CCCI_FS_MAX_FULL_BUF_SIZE)
		return -EINVAL;

	read_ccci_hdr(pkt, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	(void)seq;
	(void)assert_bit;

	if (ch != MTK_CCCI_CH_FS_RX || reserved >= MTK_CCCI_FS_REQ_BUF_NUM)
		return -EPROTO;
	if (data1 < 20U || (size_t)data1 > pkt_len ||
	    (size_t)data1 > MTK_CCCI_FS_MAX_FULL_BUF_SIZE)
		return -EPROTO;

	slot = &slots->slots[reserved];
	send_again = !!(data0 & MTK_CCCI_FS_REQ_SEND_AGAIN);

	/*
	 * Multi-packet FS RX reassembly mirroring ccci_fsd.c:3640-3711:
	 * SEND_AGAIN fragments append payload after the 20B (CCCI_H + OP_ID)
	 * header until the final fragment clears SEND_AGAIN.
	 */
	if (send_again) {
		if (!slot->wait) {
			if (data1 < MTK_CCCI_FS_HDR_SIZE)
				return -EPROTO;
			memcpy(slot->buf, pkt, data1);
			slot->offset = data1;
			slot->wait = true;
		} else {
			frag_payload = data1 - 20U;
			if (frag_payload == 0U ||
			    frag_payload >
			    MTK_CCCI_FS_MAX_FULL_BUF_SIZE - slot->offset) {
				slot->wait = false;
				slot->offset = 0U;
				return -EPROTO;
			}
			memcpy(slot->buf + slot->offset,
			       (const u8 *)pkt + 20U, frag_payload);
			slot->offset += frag_payload;
		}
		return -EAGAIN;
	}

	if (!slot->wait) {
		if (data1 < MTK_CCCI_FS_HDR_SIZE)
			return -EPROTO;
		memcpy(slot->buf, pkt, data1);
		*full_buf_out = slot->buf;
		*full_len_out = data1;
		return 0;
	}

	frag_payload = data1 - 20U;
	if (frag_payload > MTK_CCCI_FS_MAX_FULL_BUF_SIZE - slot->offset) {
		slot->wait = false;
		slot->offset = 0U;
		return -EPROTO;
	}
	if (frag_payload > 0U)
		memcpy(slot->buf + slot->offset, (const u8 *)pkt + 20U,
		       frag_payload);
	total = slot->offset + frag_payload;
	memcpy(slot->buf, pkt, 16U);
	put_le32_at(slot->buf, 4U, total);
	slot->wait = false;
	slot->offset = 0U;
	*full_buf_out = slot->buf;
	*full_len_out = total;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_rx_feed);

static int fs_build_reply_limit(const struct mtk_ccci_fs_req *req,
				u16 tx_seq, bool assert_bit,
				const struct mtk_ccci_rpc_arg *out_args,
				u32 out_argc, size_t max_pkt_size,
				void *reply_buf, size_t reply_cap,
				size_t *reply_len_out)
{
	if (!req) {
		if (reply_len_out)
			*reply_len_out = 0;
		return -EINVAL;
	}

	return build_tlv_reply_common(req->data0 & ~MTK_CCCI_FS_REQ_SEND_AGAIN,
				      req->reserved, MTK_CCCI_CH_FS_TX,
				      tx_seq, assert_bit,
				      req->op_id | MTK_CCCI_FS_API_RESP_ID,
				      out_args, out_argc,
				      MTK_CCCI_FS_MAX_ARG_NUM,
				      max_pkt_size,
				      reply_buf, reply_cap, reply_len_out);
}

int mtk_ccci_fs_build_reply(const struct mtk_ccci_fs_req *req,
			    u16 tx_seq, bool assert_bit,
			    const struct mtk_ccci_rpc_arg *out_args,
			    u32 out_argc,
			    void *reply_buf, size_t reply_cap,
			    size_t *reply_len_out)
{
	return fs_build_reply_limit(req, tx_seq, assert_bit, out_args, out_argc,
				    MTK_CCCI_FS_MAX_PKT_SIZE, reply_buf,
				    reply_cap, reply_len_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_build_reply);

int mtk_ccci_fs_build_reply_full(const struct mtk_ccci_fs_req *req,
				 u16 tx_seq, bool assert_bit,
				 const struct mtk_ccci_rpc_arg *out_args,
				 u32 out_argc,
				 void *reply_buf, size_t reply_cap,
				 size_t *reply_len_out)
{
	return fs_build_reply_limit(req, tx_seq, assert_bit, out_args, out_argc,
				    MTK_CCCI_FS_MAX_FULL_BUF_SIZE, reply_buf,
				    reply_cap, reply_len_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_build_reply_full);

int mtk_ccci_fs_next_tx_frag(const void *full_buf, size_t full_len,
			     u32 *offset_io, u16 *tx_seq_io,
			     void *frag_buf, size_t frag_cap,
			     size_t *frag_len_out)
{
	const u8 *src = full_buf;
	u32 data_len, rem, chunk, orig_data0, frag_data0, orig_word2, seq_word2;
	size_t frag_len;
	bool again;

	if (frag_len_out)
		*frag_len_out = 0;

	if (!full_buf || !offset_io || !tx_seq_io || !frag_buf || !frag_len_out)
		return -EINVAL;
	if (full_len < MTK_CCCI_FS_HDR_SIZE ||
	    full_len > MTK_CCCI_FS_MAX_FULL_BUF_SIZE)
		return -EINVAL;

	/*
	 * Matches FS_WriteToMD() / FS_PreparePktEx() in ccci_fsd.c:531-575,641-691,
	 * port_dev_write()/port_send_skb_to_md() in port_proxy.c:480-599,1189-1223,
	 * and md_ccif_op_send_skb()/ccci_md_inc_tx_seq_num() in
	 * ccci_hif_ccif.c:1474-1475 / ccci_hif_internal.h:151-174:
	 * payload after the 20B (CCCI_H + OP_ID) header fragments across
	 * MTK_CCCI_FS_MAX_PKT_SIZE chunks with SEND_AGAIN set on non-final pkts,
	 * while each transmitted CCIF packet receives its own consecutive 15-bit
	 * per-channel seq_num (preserving channel, assert_bit, reserved, OP_ID).
	 */
	orig_data0 = get_unaligned_le32(src);
	orig_word2 = get_unaligned_le32(src + 8U);
	seq_word2 = (orig_word2 & ~MTK_CCCI_HDR_SEQ_MASK) |
		    (((u32)*tx_seq_io << MTK_CCCI_HDR_SEQ_SHIFT) &
		     MTK_CCCI_HDR_SEQ_MASK);

	data_len = (u32)(full_len - 20U);
	if (data_len <= MTK_CCCI_FS_MAX_PKT_SIZE) {
		if (*offset_io != 0U)
			return -EINVAL;
		if (full_len > frag_cap)
			return -ENOSPC;
		memcpy(frag_buf, full_buf, full_len);
		put_le32_at(frag_buf, 0U,
			    orig_data0 & ~MTK_CCCI_FS_REQ_SEND_AGAIN);
		put_le32_at(frag_buf, 8U, seq_word2);
		*tx_seq_io = (u16)((*tx_seq_io + 1U) & 0x7fffU);
		*offset_io = data_len;
		*frag_len_out = full_len;
		return 0;
	}

	if (*offset_io >= data_len)
		return -EINVAL;

	rem = data_len - *offset_io;
	chunk = rem > MTK_CCCI_FS_MAX_PKT_SIZE ?
		MTK_CCCI_FS_MAX_PKT_SIZE : rem;
	again = rem > MTK_CCCI_FS_MAX_PKT_SIZE;
	frag_len = 20U + (size_t)chunk;
	if (frag_len > frag_cap)
		return -ENOSPC;

	frag_data0 = (orig_data0 & ~MTK_CCCI_FS_REQ_SEND_AGAIN) |
		     (again ? MTK_CCCI_FS_REQ_SEND_AGAIN : 0U);
	memcpy(frag_buf, src, 20U);
	put_le32_at(frag_buf, 0U, frag_data0);
	put_le32_at(frag_buf, 4U, (u32)frag_len);
	put_le32_at(frag_buf, 8U, seq_word2);
	memcpy((u8 *)frag_buf + 20U, src + 20U + *offset_io, chunk);
	*tx_seq_io = (u16)((*tx_seq_io + 1U) & 0x7fffU);
	*offset_io += chunk;
	*frag_len_out = frag_len;
	return again ? 1 : 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_next_tx_frag);

static char ascii_tolower(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c + ('a' - 'A'));
	return c;
}

static bool ascii_contains_icase(const char *haystack, const char *needle)
{
	size_t i, j;

	if (!haystack || !needle || !needle[0])
		return false;

	for (i = 0; haystack[i] != '\0'; i++) {
		for (j = 0; needle[j] != '\0'; j++) {
			if (haystack[i + j] == '\0')
				return false;
			if (ascii_tolower(haystack[i + j]) !=
			    ascii_tolower(needle[j]))
				break;
		}
		if (needle[j] == '\0')
			return true;
	}
	return false;
}

static bool fs_path_has_sensitive_token(const char *path)
{
	static const char *const tokens[] = {
		"nvram",
		"nvdata",
		"nvcfg",
		"protect",
		"imei",
		"imsi",
		"iccid",
		"serial",
		"calib",
		"otp",
		"secro",
		"mp0b",
	};
	size_t i;

	for (i = 0; i < (sizeof(tokens) / sizeof((tokens)[0])); i++) {
		if (ascii_contains_icase(path, tokens[i]))
			return true;
	}
	return false;
}

static bool fs_decode_utf16le_ascii(const u8 *utf16le, size_t byte_len,
				    bool require_nul, char *out,
				    size_t out_cap, size_t *out_len)
{
	size_t nchars, i, len = 0;
	bool nul_found = false;

	if (!utf16le || byte_len < 2U || (byte_len % 2U) != 0 ||
	    byte_len > MTK_CCCI_FS_PATH_MAX * 2U || !out || out_cap == 0U)
		return false;

	nchars = byte_len / 2U;
	for (i = 0; i < nchars; i++) {
		u16 wc = get_unaligned_le16(utf16le + i * 2U);

		if (wc == 0U) {
			size_t j;

			for (j = i + 1U; j < nchars; j++) {
				if (get_unaligned_le16(utf16le + j * 2U) != 0U)
					return false;
			}
			nul_found = true;
			break;
		}
		if (wc < 0x20U || wc > 0x7eU)
			return false;
		if (len + 1U >= out_cap)
			return false;
		out[len++] = (wc == '\\') ? '/' : (char)wc;
	}

	if ((require_nul && !nul_found) || len == 0U)
		return false;

	out[len] = '\0';
	*out_len = len;
	return true;
}

static bool fs_decode_ascii(const u8 *raw, size_t byte_len, char *out,
			    size_t out_cap, size_t *out_len)
{
	size_t i, len = 0;

	if (!raw || byte_len == 0U || byte_len > MTK_CCCI_FS_PATH_MAX ||
	    !out || out_cap == 0U)
		return false;

	for (i = 0; i < byte_len; i++) {
		u8 ch = raw[i];

		if (ch == 0U) {
			size_t j;

			for (j = i + 1U; j < byte_len; j++) {
				if (raw[j] != 0U)
					return false;
			}
			break;
		}
		if (ch < 0x20U || ch > 0x7eU)
			return false;
		if (len + 1U >= out_cap)
			return false;
		out[len++] = (ch == '\\') ? '/' : (char)ch;
	}

	if (len == 0U)
		return false;

	out[len] = '\0';
	*out_len = len;
	return true;
}

static bool fs_has_dot_traversal(const char *path, size_t len)
{
	size_t i;

	if (len >= 3U && path[1] == ':' && path[2] == '.' &&
	    (len == 3U || path[3] == '/'))
		return true;

	for (i = 0; i < len; i++) {
		if (path[i] == '.' && i + 1U < len && path[i + 1U] == '.')
			return true;
		if (path[i] == '/' && i + 1U < len && path[i + 1U] == '.' &&
		    (i + 2U == len || path[i + 2U] == '/'))
			return true;
	}
	return false;
}

static const char *fs_sensitive_drive_label(char drv)
{
	/*
	 * Drive roots defined in ccci_fsd.h:33-60,333-335, ccci_fsd.c:48-53,
	 * and stock /vendor/bin/ccci_fsd FsRootDir_MD1[9] (Q: /data/vendor_de/md).
	 */
	switch (drv) {
	case 'Z':
		return "sensitive:nvdata";
	case 'X':
		return "sensitive:protect-f";
	case 'Y':
		return "sensitive:protect-s";
	case 'V':
		return "sensitive:nvdata-cmn";
	case 'U':
		return "sensitive:mdlpm";
	case 'S':
		return "sensitive:nvcfg";
	case 'Q':
		return "sensitive:vendor-de";
	default:
		return NULL;
	}
}

const char *mtk_ccci_scratch_drive_label(char drv)
{
	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	switch (drv) {
	case 'Z':
		return "scratch:z";
	case 'X':
		return "scratch:x";
	case 'Y':
		return "scratch:y";
	case 'V':
		return "scratch:v";
	case 'U':
		return "scratch:u";
	case 'S':
		return "scratch:s";
	case 'Q':
		return "scratch:q";
	default:
		return NULL;
	}
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_drive_label);

const char *mtk_ccci_real_drive_label(char drv)
{
	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	switch (drv) {
	case 'Z':
		return "real:z";
	case 'X':
		return "real:x";
	case 'Y':
		return "real:y";
	case 'V':
		return "real:v";
	case 'S':
		return "real:s";
	default:
		return NULL;
	}
}
EXPORT_SYMBOL_GPL(mtk_ccci_real_drive_label);

static const char *fs_real_drive_root(char drv)
{
	switch (drv) {
	case 'Z':
		return "/mnt/vendor/nvdata/md";
	case 'X':
		return "/mnt/vendor/protect_f/md";
	case 'Y':
		return "/mnt/vendor/protect_s/md";
	case 'V':
		return "/mnt/vendor/nvdata/md_cmn";
	case 'S':
		return "/mnt/vendor/nvcfg";
	default:
		return NULL;
	}
}

static enum mtk_ccci_fs_path_class
fs_classify_drive_prefix(const char *conv, size_t len, bool disk_only,
			 enum mtk_ccci_fs_root_mode mode, char *drv_out,
			 const char **root_out, const char **class_label_out,
			 int *fs_err_out)
{
	const char *sens_lbl;
	char drv = '\0';

	if (fs_has_dot_traversal(conv, len) ||
	    (len == 3U && conv[1] == ':' && conv[2] == '.')) {
		if (class_label_out)
			*class_label_out = "invalid:traversal";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_ACCESS_DENIED;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	if (len >= 2U && conv[1] == ':') {
		drv = conv[0];
		if (drv >= 'a' && drv <= 'z')
			drv = (char)(drv - ('a' - 'A'));
		sens_lbl = fs_sensitive_drive_label(drv);
		if (sens_lbl) {
			const char *real_root = (mode == MTK_CCCI_FS_ROOT_REAL) ?
				fs_real_drive_root(drv) : NULL;
			bool use_scratch = (mode == MTK_CCCI_FS_ROOT_SCRATCH) ||
					   (mode == MTK_CCCI_FS_ROOT_REAL &&
					    drv == 'Q');
			bool allow_drive = use_scratch || (real_root != NULL);

			if (!allow_drive) {
				if (class_label_out)
					*class_label_out = sens_lbl;
				if (fs_err_out)
					*fs_err_out = MTK_CCCI_FS_ACCESS_DENIED;
				return MTK_CCCI_FS_PATH_SENSITIVE;
			}
			if (!disk_only && len > 2U && conv[2] != '/') {
				if (class_label_out)
					*class_label_out = "invalid:syntax";
				if (fs_err_out)
					*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;
				return MTK_CCCI_FS_PATH_INVALID;
			}
			if (disk_only && len != 2U &&
			    !(len == 3U && conv[2] == '/')) {
				if (class_label_out)
					*class_label_out = "invalid:syntax";
				if (fs_err_out)
					*fs_err_out = MTK_CCCI_FS_DRIVE_NOT_FOUND;
				return MTK_CCCI_FS_PATH_INVALID;
			}
			if (drv_out)
				*drv_out = drv;
			if (root_out)
				*root_out = use_scratch ? NULL : real_root;
			if (class_label_out)
				*class_label_out = use_scratch ?
					mtk_ccci_scratch_drive_label(drv) :
					mtk_ccci_real_drive_label(drv);
			if (fs_err_out)
				*fs_err_out = MTK_CCCI_FS_NO_ERROR;
			return use_scratch ? MTK_CCCI_FS_PATH_SCRATCH :
					     MTK_CCCI_FS_PATH_REAL_RW;
		}
	}

	if (fs_path_has_sensitive_token(conv)) {
		if (class_label_out)
			*class_label_out = "sensitive:token";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_ACCESS_DENIED;
		return MTK_CCCI_FS_PATH_SENSITIVE;
	}

	if (len < 2U || conv[1] != ':' || drv < 'A' || drv > 'Z') {
		if (class_label_out)
			*class_label_out = "invalid:syntax";
		if (fs_err_out)
			*fs_err_out = disk_only ? MTK_CCCI_FS_DRIVE_NOT_FOUND :
						  MTK_CCCI_FS_PATH_NOT_FOUND;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	if (disk_only && len != 2U && !(len == 3U && conv[2] == '/')) {
		if (class_label_out)
			*class_label_out = "invalid:syntax";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_DRIVE_NOT_FOUND;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	/*
	 * Non-identifying read-only configuration/firmware roots designated in
	 * ccci_fsd.h:36,59,333,335, ccci_fsd.c:48,52, and stock KINGKONG_11
	 * /vendor/bin/ccci_fsd FsRootDir_MD1[8] (R: -> /vendor/etc/md).
	 */
	if (drv == 'R') {
		if (root_out)
			*root_out = "/vendor/etc/md";
		if (class_label_out)
			*class_label_out = "allowed-ro:md";
	} else if (drv == 'T') {
		if (root_out)
			*root_out = "/vendor/etc/mdota";
		if (class_label_out)
			*class_label_out = "allowed-ro:mdota";
	} else if (drv == 'W') {
		if (root_out)
			*root_out = "/vendor/firmware";
		if (class_label_out)
			*class_label_out = "allowed-ro:firmware";
	} else {
		if (class_label_out)
			*class_label_out = "unknown-drive";
		if (fs_err_out)
			*fs_err_out = disk_only ? MTK_CCCI_FS_DRIVE_NOT_FOUND :
						  MTK_CCCI_FS_PATH_NOT_FOUND;
		return MTK_CCCI_FS_PATH_UNKNOWN_DRIVE;
	}

	if (drv_out)
		*drv_out = drv;
	return MTK_CCCI_FS_PATH_ALLOWED_RO;
}

/*
 * Normalize a drive subpath against GPL ccci_fsd semantics
 * (external/ccci_fsd/ccci_fsd.c:266-302 FS_ConvWcsToCs and :821 snprintf):
 * ccci_fsd converts '\\' -> '/' while preserving consecutive slashes for the
 * kernel VFS to collapse inside the fixed root. Collapse leading, internal,
 * and trailing '/' runs into a bounded relative subpath before joining with
 * the confined host root.
 */
static bool fs_normalize_subpath(const char *sub, char *norm, size_t norm_cap,
				 size_t *norm_len_out)
{
	size_t i = 0, out = 0;

	if (!sub || !norm || norm_cap == 0U || !norm_len_out)
		return false;

	while (sub[i] == '/')
		i++;

	for (; sub[i] != '\0'; i++) {
		char ch = sub[i];

		if (ch == '/' && (out == 0U || norm[out - 1U] == '/'))
			continue;
		if (out + 1U >= norm_cap)
			return false;
		norm[out++] = ch;
	}

	if (out > 0U && norm[out - 1U] == '/')
		out--;

	norm[out] = '\0';
	*norm_len_out = out;
	return true;
}

static bool fs_copy_classified_subpath(const char *root, const char *sub,
				       size_t sub_len, char *host_path_out,
				       size_t host_cap)
{
	size_t root_len;

	if (!host_path_out || host_cap == 0U)
		return true;

	if (!root) {
		if (sub_len + 1U > host_cap)
			return false;
		if (sub_len > 0U)
			memcpy(host_path_out, sub, sub_len);
		host_path_out[sub_len] = '\0';
		return true;
	}

	root_len = strlen(root);
	if (sub_len == 0U) {
		if (root_len + 1U > host_cap)
			return false;
		memcpy(host_path_out, root, root_len + 1U);
		return true;
	}

	if (root_len + 1U + sub_len + 1U > host_cap)
		return false;
	memcpy(host_path_out, root, root_len);
	host_path_out[root_len] = '/';
	memcpy(host_path_out + root_len + 1U, sub, sub_len);
	host_path_out[root_len + 1U + sub_len] = '\0';
	return true;
}

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_root_mode(const u8 *utf16le, size_t byte_len,
				     enum mtk_ccci_fs_root_mode mode,
				     bool allow_root_only,
				     char *drive_letter_out,
				     char *host_path_out, size_t host_cap,
				     const char **class_label_out,
				     int *fs_err_out)
{
	char conv[MTK_CCCI_FS_PATH_MAX];
	char norm[MTK_CCCI_FS_PATH_MAX];
	const char *root = NULL;
	const char *sub;
	enum mtk_ccci_fs_path_class cls;
	size_t out_len = 0, sub_len = 0;
	char drv = '\0';

	if (drive_letter_out)
		*drive_letter_out = '\0';
	if (host_path_out && host_cap > 0)
		host_path_out[0] = '\0';
	if (class_label_out)
		*class_label_out = "invalid:syntax";
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;

	if (!fs_decode_utf16le_ascii(utf16le, byte_len, true, conv,
				     sizeof(conv), &out_len))
		return MTK_CCCI_FS_PATH_INVALID;

	cls = fs_classify_drive_prefix(conv, out_len, false, mode,
				       &drv, &root, class_label_out,
				       fs_err_out);
	if (cls != MTK_CCCI_FS_PATH_ALLOWED_RO &&
	    cls != MTK_CCCI_FS_PATH_SCRATCH &&
	    cls != MTK_CCCI_FS_PATH_REAL_RW)
		return cls;

	sub = conv + 2U;
	if (!fs_normalize_subpath(sub, norm, sizeof(norm), &sub_len)) {
		if (class_label_out)
			*class_label_out = "invalid:syntax";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	if (cls == MTK_CCCI_FS_PATH_SCRATCH ||
	    cls == MTK_CCCI_FS_PATH_REAL_RW) {
		if (sub_len == 0U && !allow_root_only) {
			if (class_label_out)
				*class_label_out = "invalid:syntax";
			if (fs_err_out)
				*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;
			return MTK_CCCI_FS_PATH_INVALID;
		}
		if (!fs_copy_classified_subpath(
			    cls == MTK_CCCI_FS_PATH_REAL_RW ? root : NULL,
			    norm, sub_len, host_path_out, host_cap)) {
			if (class_label_out)
				*class_label_out = "invalid:overlen";
			if (fs_err_out)
				*fs_err_out = MTK_CCCI_FS_PATH_OVER_LEN;
			return MTK_CCCI_FS_PATH_INVALID;
		}
		if (drive_letter_out)
			*drive_letter_out = drv;
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_NO_ERROR;
		return cls;
	}

	if (conv[2] != '/' || sub_len == 0U) {
		if (class_label_out)
			*class_label_out = "invalid:syntax";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	if (!fs_copy_classified_subpath(root, norm, sub_len,
					host_path_out, host_cap)) {
		if (class_label_out)
			*class_label_out = "invalid:overlen";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_PATH_OVER_LEN;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	if (drive_letter_out)
		*drive_letter_out = drv;
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_NO_ERROR;
	return MTK_CCCI_FS_PATH_ALLOWED_RO;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_wpath_root_mode);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_mode(const u8 *utf16le, size_t byte_len,
				bool allow_scratch, bool allow_root_only,
				char *drive_letter_out,
				char *host_path_out, size_t host_cap,
				const char **class_label_out,
				int *fs_err_out)
{
	return mtk_ccci_fs_classify_wpath_root_mode(
		utf16le, byte_len,
		allow_scratch ? MTK_CCCI_FS_ROOT_SCRATCH : MTK_CCCI_FS_ROOT_DENY,
		allow_root_only, drive_letter_out, host_path_out, host_cap,
		class_label_out, fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_wpath_mode);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_ex(const u8 *utf16le, size_t byte_len,
			      char *host_path_out, size_t host_cap,
			      const char **class_label_out,
			      int *fs_err_out)
{
	return mtk_ccci_fs_classify_wpath_mode(utf16le, byte_len,
					       false, false, NULL,
					       host_path_out, host_cap,
					       class_label_out, fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_wpath_ex);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath(const u8 *utf16le, size_t byte_len,
			   char *host_path_out, size_t host_cap,
			   int *fs_err_out)
{
	return mtk_ccci_fs_classify_wpath_ex(utf16le, byte_len,
					     host_path_out, host_cap,
					     NULL, fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_wpath);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_root_mode(const u8 *raw, size_t byte_len,
					 enum mtk_ccci_fs_root_mode mode,
					 char *drive_letter_out,
					 const char **host_root_out,
					 const char **class_label_out,
					 int *fs_err_out)
{
	char conv[MTK_CCCI_FS_PATH_MAX];
	const char *root = NULL;
	enum mtk_ccci_fs_path_class cls;
	size_t out_len = 0;
	bool decoded;
	char drv = '\0';

	if (drive_letter_out)
		*drive_letter_out = '\0';
	if (host_root_out)
		*host_root_out = NULL;
	if (class_label_out)
		*class_label_out = "invalid:syntax";
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_DRIVE_NOT_FOUND;

	if (!raw || byte_len == 0U) {
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_PARAM_ERROR;
		return MTK_CCCI_FS_PATH_INVALID;
	}
	if (byte_len < 2U)
		return MTK_CCCI_FS_PATH_INVALID;

	if ((byte_len % 2U) == 0U && raw[1] == 0x00U)
		decoded = fs_decode_utf16le_ascii(raw, byte_len, false, conv,
						  sizeof(conv), &out_len);
	else
		decoded = fs_decode_ascii(raw, byte_len, conv,
					  sizeof(conv), &out_len);
	if (!decoded)
		return MTK_CCCI_FS_PATH_INVALID;

	cls = fs_classify_drive_prefix(conv, out_len, true, mode,
				       &drv, &root, class_label_out,
				       fs_err_out);
	if (cls != MTK_CCCI_FS_PATH_ALLOWED_RO &&
	    cls != MTK_CCCI_FS_PATH_SCRATCH &&
	    cls != MTK_CCCI_FS_PATH_REAL_RW)
		return cls;

	if (drive_letter_out)
		*drive_letter_out = drv;
	if (host_root_out)
		*host_root_out = root;
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_NO_ERROR;
	return cls;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_disk_name_root_mode);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_mode(const u8 *raw, size_t byte_len,
				    bool allow_scratch,
				    char *drive_letter_out,
				    const char **host_root_out,
				    const char **class_label_out,
				    int *fs_err_out)
{
	return mtk_ccci_fs_classify_disk_name_root_mode(
		raw, byte_len,
		allow_scratch ? MTK_CCCI_FS_ROOT_SCRATCH : MTK_CCCI_FS_ROOT_DENY,
		drive_letter_out, host_root_out, class_label_out, fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_disk_name_mode);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_ex(const u8 *raw, size_t byte_len,
				  char *drive_letter_out,
				  const char **host_root_out,
				  const char **class_label_out,
				  int *fs_err_out)
{
	return mtk_ccci_fs_classify_disk_name_mode(raw, byte_len, false,
						   drive_letter_out,
						   host_root_out,
						   class_label_out,
						   fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_disk_name_ex);

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name(const u8 *raw, size_t byte_len,
			       char *drive_letter_out,
			       const char **host_root_out,
			       int *fs_err_out)
{
	return mtk_ccci_fs_classify_disk_name_ex(raw, byte_len,
						 drive_letter_out,
						 host_root_out,
						 NULL, fs_err_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_classify_disk_name);

int mtk_ccci_fs_attr_from_mode(u32 mode)
{
	int attr = 0;

	/*
	 * Mirrors FS_AttrReconv() / FS_IsReadOnly() / FS_IsDIR() in
	 * external/ccci_fsd/ccci_fsd.c:123-177.
	 */
	if ((mode & 0444U) && !(mode & 0222U) && !(mode & 0111U))
		attr |= MTK_CCCI_FS_ATTR_READ_ONLY;
	if ((mode & 0170000U) == 0040000U)
		attr |= MTK_CCCI_FS_ATTR_DIR;

	return attr;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_attr_from_mode);

static u32 fs_quantize_size_class_clusters(u64 blocks, u64 cap)
{
	u64 clamped = blocks < cap ? blocks : cap;

	if (clamped >= MTK_CCCI_FS_DISK_CLASS_CLUSTERS)
		clamped &= ~((u64)MTK_CCCI_FS_DISK_CLASS_CLUSTERS - 1ULL);
	return (u32)clamped;
}

int mtk_ccci_fs_encode_disk_info(const struct mtk_ccci_fs_disk_facts *facts,
				 void *out_buf, size_t out_cap)
{
	u8 *dst = out_buf;
	u64 spc64;
	u32 spc, total_clusters, free_clusters;

	if (!out_buf)
		return -EINVAL;
	if (out_cap < MTK_CCCI_FS_DISKINFO_SIZE)
		return -ENOSPC;

	/*
	 * Zero all 84 bytes of FS_DiskInfo (ccci_fsd.h:387-407) so Label[24],
	 * SerialNumber, and internal FAT counters remain strictly empty.
	 */
	memset(dst, 0, MTK_CCCI_FS_DISKINFO_SIZE);
	if (!facts)
		return 0;

	spc64 = (u64)facts->block_size / MTK_CCCI_FS_DISK_SECTOR_BYTES;
	if (spc64 == 0ULL)
		spc64 = 1ULL;
	else if (spc64 > 0xffffffffULL)
		spc64 = 0xffffffffULL;
	spc = (u32)spc64;

	total_clusters = fs_quantize_size_class_clusters(facts->total_blocks,
							 0xffffffffULL);
	free_clusters = fs_quantize_size_class_clusters(facts->free_blocks,
							total_clusters);

	dst[0x18] = (u8)facts->drive_letter;
	dst[0x19] = facts->write_protect ? 1U : 0U;
	put_le32_at(dst, 0x30, MTK_CCCI_FS_DISK_SECTOR_BYTES);
	put_le32_at(dst, 0x34, spc);
	put_le32_at(dst, 0x38, total_clusters);
	put_le32_at(dst, 0x40, free_clusters);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_encode_disk_info);

int mtk_ccci_fs_encode_file_detail(
	const struct mtk_ccci_fs_file_detail *detail,
	void *out_buf, size_t out_cap)
{
	u8 *dst = out_buf;

	if (!out_buf)
		return -EINVAL;
	if (out_cap < MTK_CCCI_FS_FILE_DETAIL_SIZE)
		return -ENOSPC;

	/*
	 * FS_FileDetail (ccci_fsd.h:409-414, ccci_fsd.c:179-198):
	 * three little-endian 64-bit timestamps {mtime, atime, ctime}.
	 */
	memset(dst, 0, MTK_CCCI_FS_FILE_DETAIL_SIZE);
	if (!detail)
		return 0;

	put_unaligned_le64(detail->mtime, dst + 0x00U);
	put_unaligned_le64(detail->atime, dst + 0x08U);
	put_unaligned_le64(detail->ctime, dst + 0x10U);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_encode_file_detail);

#define MTK_CCCI_SCRATCH_DRIVE_COUNT	7U

struct mtk_ccci_scratch_node {
	char name[MTK_CCCI_SCRATCH_NAME_MAX];
	char drv_letter;
	bool is_dir;
	bool is_drive_root;
	u32 mode;
	u8 *data;
	size_t size;
	size_t cap;
	struct mtk_ccci_scratch_node *parent;
	struct mtk_ccci_scratch_node *first_child;
	struct mtk_ccci_scratch_node *next_sibling;
};

struct mtk_ccci_scratch_handle {
	bool in_use;
	bool is_search;
	bool writable;
	char drv_letter;
	struct mtk_ccci_scratch_node *node;
	u64 pos;
	struct mtk_ccci_scratch_node *search_dir;
	u32 search_idx;
	char search_pattern[MTK_CCCI_SCRATCH_NAME_MAX];
	u8 attr_req;
	u8 attr_mask;
};

struct mtk_ccci_scratch_fs {
	struct mutex lock;
	struct mtk_ccci_scratch_mem_ops mem;
	struct mtk_ccci_scratch_node *root;
	struct mtk_ccci_scratch_node *drives[MTK_CCCI_SCRATCH_DRIVE_COUNT];
	struct mtk_ccci_scratch_handle handles[MTK_CCCI_SCRATCH_MAX_HANDLES];
	u32 open_handles;
	u32 node_count;
	u32 file_count;
	u32 user_dir_count;
	size_t total_bytes;
	s64 alloc_balance;
};

static const char scratch_drive_letters[MTK_CCCI_SCRATCH_DRIVE_COUNT] = {
	'Z', 'X', 'Y', 'V', 'U', 'S', 'Q',
};

static int scratch_drive_index(char drv)
{
	u32 i;

	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	for (i = 0; i < MTK_CCCI_SCRATCH_DRIVE_COUNT; i++) {
		if (scratch_drive_letters[i] == drv)
			return (int)i;
	}
	return -1;
}

static void *scratch_zalloc(struct mtk_ccci_scratch_fs *sfs, size_t size)
{
	void *p;

	if (!sfs || !sfs->mem.zalloc || size == 0U)
		return NULL;
	p = sfs->mem.zalloc(sfs->mem.priv, size);
	if (p)
		sfs->alloc_balance++;
	return p;
}

static void scratch_free(struct mtk_ccci_scratch_fs *sfs, void *ptr)
{
	if (!sfs || !sfs->mem.free_mem || !ptr)
		return;
	sfs->mem.free_mem(sfs->mem.priv, ptr);
	sfs->alloc_balance--;
}

static void scratch_link_child(struct mtk_ccci_scratch_node *parent,
			       struct mtk_ccci_scratch_node *child)
{
	struct mtk_ccci_scratch_node **tail = &parent->first_child;

	while (*tail)
		tail = &(*tail)->next_sibling;
	child->parent = parent;
	child->next_sibling = NULL;
	*tail = child;
}

static void scratch_unlink_child(struct mtk_ccci_scratch_node *node)
{
	struct mtk_ccci_scratch_node **cur;

	if (!node || !node->parent)
		return;
	cur = &node->parent->first_child;
	while (*cur) {
		if (*cur == node) {
			*cur = node->next_sibling;
			node->next_sibling = NULL;
			node->parent = NULL;
			return;
		}
		cur = &(*cur)->next_sibling;
	}
}

static struct mtk_ccci_scratch_node *
scratch_find_child(struct mtk_ccci_scratch_node *dir, const char *name,
		   size_t name_len)
{
	struct mtk_ccci_scratch_node *cur;

	if (!dir || !dir->is_dir)
		return NULL;
	for (cur = dir->first_child; cur; cur = cur->next_sibling) {
		if (strlen(cur->name) == name_len &&
		    memcmp(cur->name, name, name_len) == 0)
			return cur;
	}
	return NULL;
}

static struct mtk_ccci_scratch_node *
scratch_alloc_node_raw(struct mtk_ccci_scratch_fs *sfs,
		       const char *name, size_t name_len,
		       char drv_letter, bool is_dir, bool is_drive_root)
{
	struct mtk_ccci_scratch_node *node;

	if (name_len == 0U || name_len >= MTK_CCCI_SCRATCH_NAME_MAX)
		return NULL;

	node = scratch_zalloc(sfs, sizeof(*node));
	if (!node)
		return NULL;

	memcpy(node->name, name, name_len);
	node->name[name_len] = '\0';
	node->drv_letter = drv_letter;
	node->is_dir = is_dir;
	node->is_drive_root = is_drive_root;
	node->mode = is_dir ? 0040755U : 0100644U;
	return node;
}

static struct mtk_ccci_scratch_node *
scratch_alloc_node(struct mtk_ccci_scratch_fs *sfs,
		   struct mtk_ccci_scratch_node *parent,
		   const char *name, size_t name_len,
		   char drv_letter, bool is_dir, bool is_drive_root)
{
	struct mtk_ccci_scratch_node *node;

	if (sfs->node_count >= MTK_CCCI_SCRATCH_MAX_NODES)
		return NULL;

	node = scratch_alloc_node_raw(sfs, name, name_len, drv_letter,
				      is_dir, is_drive_root);
	if (!node)
		return NULL;

	if (parent)
		scratch_link_child(parent, node);

	sfs->node_count++;
	if (is_dir && !is_drive_root && parent)
		sfs->user_dir_count++;
	else if (!is_dir)
		sfs->file_count++;
	return node;
}

static void scratch_subtree_accounting(const struct mtk_ccci_scratch_node *sub,
				       u32 *nodes_out, size_t *bytes_out)
{
	const struct mtk_ccci_scratch_node *cur = sub;
	bool going_down = true;
	u32 nodes = 0U;
	size_t bytes = 0U;

	while (cur) {
		if (going_down) {
			nodes++;
			if (cur->data)
				bytes += cur->cap;
			if (cur->first_child) {
				cur = cur->first_child;
				continue;
			}
		}
		if (cur == sub)
			break;
		if (cur->next_sibling) {
			cur = cur->next_sibling;
			going_down = true;
		} else {
			cur = cur->parent;
			going_down = false;
		}
	}
	if (nodes_out)
		*nodes_out = nodes;
	if (bytes_out)
		*bytes_out = bytes;
}

static void scratch_set_subtree_drive(struct mtk_ccci_scratch_node *sub,
				      char drv_letter)
{
	struct mtk_ccci_scratch_node *cur = sub;
	bool going_down = true;

	while (cur) {
		if (going_down) {
			cur->drv_letter = drv_letter;
			if (cur->first_child) {
				cur = cur->first_child;
				continue;
			}
		}
		if (cur == sub)
			break;
		if (cur->next_sibling) {
			cur = cur->next_sibling;
			going_down = true;
		} else {
			cur = cur->parent;
			going_down = false;
		}
	}
}

static void scratch_free_single_node(struct mtk_ccci_scratch_fs *sfs,
				     struct mtk_ccci_scratch_node *node,
				     u32 *freed_files, u32 *freed_dirs,
				     u32 *freed_nodes, size_t *freed_bytes)
{
	if (!node)
		return;

	if (node->data) {
		if (freed_bytes)
			*freed_bytes += node->cap;
		if (sfs->total_bytes >= node->cap)
			sfs->total_bytes -= node->cap;
		else
			sfs->total_bytes = 0U;
		scratch_free(sfs, node->data);
		node->data = NULL;
		node->cap = 0U;
		node->size = 0U;
	}
	if (node->is_dir) {
		if (freed_dirs)
			(*freed_dirs)++;
		if (!node->is_drive_root && node->parent &&
		    sfs->user_dir_count > 0U)
			sfs->user_dir_count--;
	} else {
		if (freed_files)
			(*freed_files)++;
		if (sfs->file_count > 0U)
			sfs->file_count--;
	}
	if (freed_nodes)
		(*freed_nodes)++;
	if (sfs->node_count > 0U)
		sfs->node_count--;
	scratch_free(sfs, node);
}

static void scratch_free_subtree(struct mtk_ccci_scratch_fs *sfs,
				 struct mtk_ccci_scratch_node *sub_root,
				 u32 *freed_files, u32 *freed_dirs,
				 u32 *freed_nodes, size_t *freed_bytes)
{
	struct mtk_ccci_scratch_node *cur = sub_root;

	if (!sub_root)
		return;
	scratch_unlink_child(sub_root);
	while (cur) {
		struct mtk_ccci_scratch_node *parent;
		struct mtk_ccci_scratch_node *next;

		if (cur->first_child) {
			cur = cur->first_child;
			continue;
		}
		parent = cur->parent;
		next = cur->next_sibling;
		if (parent) {
			parent->first_child = next;
			cur->next_sibling = NULL;
		}
		scratch_free_single_node(sfs, cur, freed_files, freed_dirs,
					 freed_nodes, freed_bytes);
		cur = next ? next : parent;
	}
}

static bool scratch_validate_rel_path(const char *rel)
{
	const char *p = rel;

	if (!rel)
		return false;
	if (rel[0] == '\0')
		return true;
	if (rel[0] == '/')
		return false;

	while (*p != '\0') {
		const char *slash = strchr(p, '/');
		size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);

		if (seg_len == 0U || seg_len >= MTK_CCCI_SCRATCH_NAME_MAX)
			return false;
		if ((seg_len == 1U && p[0] == '.') ||
		    (seg_len == 2U && p[0] == '.' && p[1] == '.'))
			return false;
		if (!slash)
			break;
		p = slash + 1U;
	}
	return true;
}

static int scratch_resolve_path(struct mtk_ccci_scratch_fs *sfs, char drv,
				const char *rel, bool need_parent,
				struct mtk_ccci_scratch_node **node_out,
				struct mtk_ccci_scratch_node **parent_out,
				const char **leaf_out, size_t *leaf_len_out)
{
	struct mtk_ccci_scratch_node *cur;
	const char *p;
	int idx;

	if (node_out)
		*node_out = NULL;
	if (parent_out)
		*parent_out = NULL;
	if (leaf_out)
		*leaf_out = NULL;
	if (leaf_len_out)
		*leaf_len_out = 0U;

	if (!sfs || !scratch_validate_rel_path(rel))
		return MTK_CCCI_FS_INVALID_FILENAME;

	idx = scratch_drive_index(drv);
	if (idx < 0 || !sfs->drives[idx])
		return MTK_CCCI_FS_DRIVE_NOT_FOUND;

	cur = sfs->drives[idx];
	if (rel[0] == '\0') {
		if (need_parent)
			return MTK_CCCI_FS_ACCESS_DENIED;
		if (node_out)
			*node_out = cur;
		return MTK_CCCI_FS_NO_ERROR;
	}

	p = rel;
	while (*p != '\0') {
		const char *slash = strchr(p, '/');
		size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);
		struct mtk_ccci_scratch_node *child;

		if (!cur->is_dir)
			return MTK_CCCI_FS_FILE_NOT_FOUND;
		child = scratch_find_child(cur, p, seg_len);
		if (!slash) {
			if (parent_out)
				*parent_out = cur;
			if (leaf_out)
				*leaf_out = p;
			if (leaf_len_out)
				*leaf_len_out = seg_len;
			if (node_out)
				*node_out = child;
			return child ? MTK_CCCI_FS_NO_ERROR :
				       MTK_CCCI_FS_FILE_NOT_FOUND;
		}
		if (!child)
			return MTK_CCCI_FS_FILE_NOT_FOUND;
		cur = child;
		p = slash + 1U;
	}

	return MTK_CCCI_FS_INVALID_FILENAME;
}

static bool scratch_node_is_ancestor(const struct mtk_ccci_scratch_node *anc,
				     const struct mtk_ccci_scratch_node *node)
{
	while (node) {
		if (node == anc)
			return true;
		node = node->parent;
	}
	return false;
}

static bool scratch_subtree_in_use(const struct mtk_ccci_scratch_fs *sfs,
				   const struct mtk_ccci_scratch_node *sub)
{
	u32 i;

	for (i = 1U; i < MTK_CCCI_SCRATCH_MAX_HANDLES; i++) {
		const struct mtk_ccci_scratch_handle *h = &sfs->handles[i];

		if (!h->in_use)
			continue;
		if (h->node && scratch_node_is_ancestor(sub, h->node))
			return true;
		if (h->search_dir &&
		    scratch_node_is_ancestor(sub, h->search_dir))
			return true;
	}
	return false;
}

static struct mtk_ccci_scratch_handle *
scratch_get_handle(struct mtk_ccci_scratch_fs *sfs, u32 ext_handle,
		   bool expect_search)
{
	u32 idx;
	struct mtk_ccci_scratch_handle *h;

	if (!sfs || ext_handle <= MTK_CCCI_FS_HANDLE_SCRATCH_BASE)
		return NULL;
	idx = ext_handle - MTK_CCCI_FS_HANDLE_SCRATCH_BASE;
	if (idx == 0U || idx >= MTK_CCCI_SCRATCH_MAX_HANDLES)
		return NULL;
	h = &sfs->handles[idx];
	if (!h->in_use || h->is_search != expect_search)
		return NULL;
	return h;
}

static int scratch_alloc_handle(struct mtk_ccci_scratch_fs *sfs, u32 *idx_out)
{
	u32 i;

	for (i = 1U; i < MTK_CCCI_SCRATCH_MAX_HANDLES; i++) {
		if (!sfs->handles[i].in_use) {
			*idx_out = i;
			return 0;
		}
	}
	return MTK_CCCI_FS_TOO_MANY_FILES;
}

bool mtk_ccci_fs_pat_match(const char *pat, const char *str)
{
	const char *p = pat;
	const char *s = str;
	const char *star_p = NULL;
	const char *star_s = NULL;

	if (!pat || !str)
		return false;

	/* Iterative wildcard matcher mirroring ccci_fsd.c:368-385 */
	while (*s != '\0') {
		if (*p == '*') {
			star_p = p++;
			star_s = s;
		} else if (*p == '?' || *p == *s) {
			p++;
			s++;
		} else if (star_p) {
			p = star_p + 1U;
			s = ++star_s;
		} else {
			return false;
		}
	}
	while (*p == '*')
		p++;
	return *p == '\0';
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_pat_match);

void mtk_ccci_fs_encode_dos_entry_raw(u32 mode, u64 size, u8 lfn_match,
				      u8 *out_buf, size_t out_cap)
{
	u32 fsz;

	if (!out_buf || out_cap < MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
		return;
	memset(out_buf, 0, MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
	out_buf[0x0b] = (u8)mtk_ccci_fs_attr_from_mode(mode);
	out_buf[0x0c] = lfn_match;
	fsz = ((mode & 0170000U) == 0040000U) ? 0U :
		(u32)(size > 0xffffffffU ? 0xffffffffU : size);
	put_le32_at(out_buf, 0x1c, fsz);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_encode_dos_entry_raw);

static void scratch_encode_dos_entry(const struct mtk_ccci_scratch_node *node,
				     u8 lfn_match, u8 *out_buf, size_t out_cap)
{
	if (!out_buf || out_cap < MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
		return;
	if (!node) {
		memset(out_buf, 0, MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
		return;
	}
	mtk_ccci_fs_encode_dos_entry_raw(node->mode, node->size, lfn_match,
					 out_buf, out_cap);
}

void mtk_ccci_fs_encode_wname(const char *name, u32 max_chars,
			      u8 *wname_out, size_t wname_cap,
			      size_t *wname_bytes_out, u8 *lfn_match_out)
{
	size_t nlen, copy_chars, i;

	if (!wname_bytes_out || !lfn_match_out)
		return;
	*wname_bytes_out = 0U;
	*lfn_match_out = MTK_CCCI_FS_FIND_NOT_MATCH;
	if (!name || !wname_out || max_chars == 0U || wname_cap < 2U)
		return;

	nlen = strlen(name);
	if (nlen < max_chars) {
		copy_chars = nlen;
		*lfn_match_out = MTK_CCCI_FS_FIND_LFN_MATCH;
	} else {
		copy_chars = (size_t)max_chars - 1U;
		*lfn_match_out = MTK_CCCI_FS_FIND_NOT_MATCH;
	}
	if ((copy_chars + 1U) * 2U > wname_cap)
		copy_chars = (wname_cap / 2U) - 1U;

	for (i = 0U; i < copy_chars; i++) {
		char ch = (name[i] == '/') ? '\\' : name[i];

		wname_out[i * 2U] = (u8)ch;
		wname_out[i * 2U + 1U] = 0U;
	}
	wname_out[copy_chars * 2U] = 0U;
	wname_out[copy_chars * 2U + 1U] = 0U;
	*wname_bytes_out = (copy_chars + 1U) * 2U;
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_encode_wname);

static bool scratch_pat_match(const char *pat, const char *str)
{
	return mtk_ccci_fs_pat_match(pat, str);
}

static void scratch_encode_wname(const char *name, u32 max_chars,
				 u8 *wname_out, size_t wname_cap,
				 size_t *wname_bytes_out, u8 *lfn_match_out)
{
	mtk_ccci_fs_encode_wname(name, max_chars, wname_out, wname_cap,
				 wname_bytes_out, lfn_match_out);
}

struct mtk_ccci_scratch_fs *
mtk_ccci_scratch_fs_create(const struct mtk_ccci_scratch_mem_ops *mem_ops)
{
	struct mtk_ccci_scratch_fs *sfs;
	struct mtk_ccci_scratch_teardown_stats dummy;
	u32 i;

	if (!mem_ops || !mem_ops->zalloc || !mem_ops->free_mem)
		return NULL;

	sfs = mem_ops->zalloc(mem_ops->priv, sizeof(*sfs));
	if (!sfs)
		return NULL;

	mutex_init(&sfs->lock);
	sfs->mem = *mem_ops;
	sfs->alloc_balance = 1;
	sfs->root = scratch_alloc_node(sfs, NULL, "/", 1U, '\0', true, true);
	if (!sfs->root) {
		mtk_ccci_scratch_fs_destroy(sfs, &dummy);
		return NULL;
	}

	for (i = 0; i < MTK_CCCI_SCRATCH_DRIVE_COUNT; i++) {
		char name[2] = { scratch_drive_letters[i], '\0' };

		sfs->drives[i] = scratch_alloc_node(sfs, sfs->root, name, 1U,
						    scratch_drive_letters[i],
						    true, true);
		if (!sfs->drives[i]) {
			mtk_ccci_scratch_fs_destroy(sfs, &dummy);
			return NULL;
		}
	}

	return sfs;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_fs_create);

int mtk_ccci_scratch_fs_destroy(struct mtk_ccci_scratch_fs *sfs,
				struct mtk_ccci_scratch_teardown_stats *stats_out)
{
	struct mtk_ccci_scratch_teardown_stats stats;
	struct mtk_ccci_scratch_mem_ops mem;
	u32 i;

	memset(&stats, 0, sizeof(stats));
	if (!sfs) {
		stats.clean = true;
		if (stats_out)
			*stats_out = stats;
		return 0;
	}

	mutex_lock(&sfs->lock);
	for (i = 1U; i < MTK_CCCI_SCRATCH_MAX_HANDLES; i++) {
		if (sfs->handles[i].in_use) {
			memset(&sfs->handles[i], 0, sizeof(sfs->handles[i]));
			if (sfs->open_handles > 0U)
				sfs->open_handles--;
			stats.closed_handles++;
		}
	}

	if (sfs->root) {
		scratch_free_subtree(sfs, sfs->root, &stats.freed_files,
				     &stats.freed_dirs, &stats.freed_nodes,
				     &stats.freed_bytes);
		sfs->root = NULL;
	}
	memset(sfs->drives, 0, sizeof(sfs->drives));

	stats.remaining_handles = sfs->open_handles;
	stats.remaining_nodes = sfs->node_count;
	stats.remaining_bytes = sfs->total_bytes;

	mem = sfs->mem;
	sfs->alloc_balance--;
	stats.alloc_balance = sfs->alloc_balance;
	mutex_unlock(&sfs->lock);
	mutex_destroy(&sfs->lock);
	mem.free_mem(mem.priv, sfs);

	stats.clean = (stats.remaining_handles == 0U &&
		       stats.remaining_nodes == 0U &&
		       stats.remaining_bytes == 0U &&
		       stats.alloc_balance == 0);
	if (stats_out)
		*stats_out = stats;
	return stats.clean ? 0 : -EFAULT;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_fs_destroy);

int mtk_ccci_scratch_fs_stats(const struct mtk_ccci_scratch_fs *sfs,
			      u32 *files_out, u32 *dirs_out,
			      size_t *bytes_out, u32 *handles_out)
{
	struct mtk_ccci_scratch_fs *mut = (struct mtk_ccci_scratch_fs *)sfs;

	if (!sfs)
		return -EINVAL;
	mutex_lock(&mut->lock);
	if (files_out)
		*files_out = sfs->file_count;
	if (dirs_out)
		*dirs_out = sfs->user_dir_count;
	if (bytes_out)
		*bytes_out = sfs->total_bytes;
	if (handles_out)
		*handles_out = sfs->open_handles;
	mutex_unlock(&mut->lock);
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_fs_stats);

const char *mtk_ccci_scratch_handle_class(const struct mtk_ccci_scratch_fs *sfs,
					  u32 handle)
{
	struct mtk_ccci_scratch_fs *mut = (struct mtk_ccci_scratch_fs *)sfs;
	u32 idx;
	const char *lbl = NULL;

	if (!sfs || handle <= MTK_CCCI_FS_HANDLE_SCRATCH_BASE)
		return "handle";
	idx = handle - MTK_CCCI_FS_HANDLE_SCRATCH_BASE;
	if (idx == 0U || idx >= MTK_CCCI_SCRATCH_MAX_HANDLES)
		return "handle";
	mutex_lock(&mut->lock);
	if (sfs->handles[idx].in_use)
		lbl = mtk_ccci_scratch_drive_label(sfs->handles[idx].drv_letter);
	mutex_unlock(&mut->lock);
	return lbl ? lbl : "handle";
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_handle_class);

static int scratch_open_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
			       const char *rel_path, u32 flags,
			       s32 *handle_out)
{
	struct mtk_ccci_scratch_node *node = NULL, *parent = NULL;
	const char *leaf = NULL;
	size_t leaf_len = 0U;
	u32 hidx = 0U;
	int rc;

	rc = scratch_resolve_path(sfs, drv, rel_path, false, &node, &parent,
				  &leaf, &leaf_len);
	if (rc == MTK_CCCI_FS_INVALID_FILENAME ||
	    rc == MTK_CCCI_FS_DRIVE_NOT_FOUND ||
	    rc == MTK_CCCI_FS_ACCESS_DENIED) {
		*handle_out = rc;
		return 0;
	}

	if (node) {
		if (node->is_dir) {
			if (!(flags & MTK_CCCI_FS_OPEN_DIR) ||
			    (flags & (MTK_CCCI_FS_CREATE |
				      MTK_CCCI_FS_CREATE_ALWAYS |
				      MTK_CCCI_FS_OPEN_NO_DIR))) {
				*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
				return 0;
			}
		} else if (flags & MTK_CCCI_FS_OPEN_DIR) {
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
	} else {
		if (!parent || !leaf ||
		    (flags & MTK_CCCI_FS_READ_ONLY) ||
		    (flags & MTK_CCCI_FS_OPEN_DIR) ||
		    !(flags & (MTK_CCCI_FS_CREATE | MTK_CCCI_FS_CREATE_ALWAYS))) {
			*handle_out = MTK_CCCI_FS_FILE_NOT_FOUND;
			return 0;
		}
	}

	/* Reserve handle slot before mutating/creating nodes so TOO_MANY_FILES never leaks or truncates */
	rc = scratch_alloc_handle(sfs, &hidx);
	if (rc != 0) {
		*handle_out = rc;
		return 0;
	}

	if (node) {
		if (!node->is_dir &&
		    (flags & MTK_CCCI_FS_CREATE_ALWAYS) &&
		    !(flags & MTK_CCCI_FS_READ_ONLY)) {
			if (node->data) {
				sfs->total_bytes -= node->cap;
				scratch_free(sfs, node->data);
				node->data = NULL;
				node->cap = 0U;
			}
			node->size = 0U;
		}
	} else {
		node = scratch_alloc_node(sfs, parent, leaf, leaf_len,
					  parent->drv_letter, false, false);
		if (!node) {
			*handle_out = (sfs->node_count >=
				       MTK_CCCI_SCRATCH_MAX_NODES) ?
				      MTK_CCCI_FS_DISK_FULL :
				      MTK_CCCI_FS_GENERAL_FAILURE;
			return 0;
		}
	}

	sfs->handles[hidx].in_use = true;
	sfs->handles[hidx].is_search = false;
	sfs->handles[hidx].writable = !node->is_dir &&
				      !(flags & MTK_CCCI_FS_READ_ONLY);
	sfs->handles[hidx].drv_letter = node->drv_letter;
	sfs->handles[hidx].node = node;
	sfs->handles[hidx].pos = 0ULL;
	sfs->open_handles++;
	*handle_out = (s32)(MTK_CCCI_FS_HANDLE_SCRATCH_BASE + hidx);
	return 0;
}

int mtk_ccci_scratch_open(struct mtk_ccci_scratch_fs *sfs, char drv,
			  const char *rel_path, u32 flags, s32 *handle_out)
{
	int rc;

	if (!handle_out)
		return -EINVAL;
	*handle_out = MTK_CCCI_FS_PARAM_ERROR;
	if (!sfs || !rel_path)
		return -EINVAL;

	mutex_lock(&sfs->lock);
	rc = scratch_open_locked(sfs, drv, rel_path, flags, handle_out);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_open);

int mtk_ccci_scratch_get_size(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			      u32 *size_out)
{
	struct mtk_ccci_scratch_handle *h;
	int rc = MTK_CCCI_FS_NO_ERROR;

	if (!size_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*size_out = 0U;
	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	h = scratch_get_handle(sfs, handle, false);
	if (!h || !h->node || h->node->is_dir)
		rc = MTK_CCCI_FS_INVALID_FILE_HANDLE;
	else if (h->node->size > 0xffffffffU)
		rc = MTK_CCCI_FS_GENERAL_FAILURE;
	else
		*size_out = (u32)h->node->size;
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_get_size);

static int scratch_seek_locked(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			       s32 offset, u32 whence, s32 *pos_out)
{
	struct mtk_ccci_scratch_handle *h;
	s64 base;
	s64 next_pos;

	h = scratch_get_handle(sfs, handle, false);
	if (!h || !h->node || h->node->is_dir) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		return 0;
	}

	switch (whence) {
	case MTK_CCCI_FS_SEEK_SET:
		base = 0;
		break;
	case MTK_CCCI_FS_SEEK_CUR:
		base = (s64)h->pos;
		break;
	case MTK_CCCI_FS_SEEK_END:
		base = (s64)h->node->size;
		break;
	default:
		*pos_out = MTK_CCCI_FS_PARAM_ERROR;
		return 0;
	}

	next_pos = base + (s64)offset;
	if (next_pos < 0 || next_pos > (s64)0x7fffffff) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_POS;
		return 0;
	}

	h->pos = (u64)next_pos;
	*pos_out = (s32)next_pos;
	return 0;
}

int mtk_ccci_scratch_seek(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			  s32 offset, u32 whence, s32 *pos_out)
{
	int rc;

	if (!pos_out)
		return -EINVAL;
	if (!sfs) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		return 0;
	}

	mutex_lock(&sfs->lock);
	rc = scratch_seek_locked(sfs, handle, offset, whence, pos_out);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_seek);

static int scratch_read_locked(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			       u8 *buf, u32 num_bytes, u32 *read_bytes_out)
{
	struct mtk_ccci_scratch_handle *h;
	size_t avail, to_copy;

	h = scratch_get_handle(sfs, handle, false);
	if (!h || !h->node || h->node->is_dir)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	if (num_bytes == 0U || h->pos >= h->node->size)
		return MTK_CCCI_FS_NO_ERROR;

	avail = h->node->size - (size_t)h->pos;
	to_copy = avail < num_bytes ? avail : num_bytes;
	if (to_copy > 0U && h->node->data)
		memcpy(buf, h->node->data + h->pos, to_copy);
	h->pos += to_copy;
	*read_bytes_out = (u32)to_copy;
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_read(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			  u8 *buf, u32 num_bytes, u32 *read_bytes_out)
{
	int rc;

	if (!buf || !read_bytes_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*read_bytes_out = 0U;
	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	rc = scratch_read_locked(sfs, handle, buf, num_bytes, read_bytes_out);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_read);

static int scratch_write_locked(struct mtk_ccci_scratch_fs *sfs, u32 handle,
				const u8 *buf, u32 num_bytes, u32 *written_out)
{
	struct mtk_ccci_scratch_handle *h;
	u64 end_pos;
	size_t new_cap, delta;
	u8 *new_buf;

	h = scratch_get_handle(sfs, handle, false);
	if (!h || !h->node)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (!h->writable || h->node->is_dir)
		return MTK_CCCI_FS_ACCESS_DENIED;
	if (num_bytes == 0U)
		return MTK_CCCI_FS_NO_ERROR;
	if (!buf)
		return MTK_CCCI_FS_PARAM_ERROR;

	end_pos = h->pos + (u64)num_bytes;
	if (end_pos > MTK_CCCI_SCRATCH_MAX_FILE_BYTES)
		return MTK_CCCI_FS_DISK_FULL;

	if (end_pos > h->node->cap) {
		new_cap = h->node->cap ? h->node->cap * 2U : 256U;
		if (new_cap < (size_t)end_pos)
			new_cap = (size_t)end_pos;
		if (new_cap > MTK_CCCI_SCRATCH_MAX_FILE_BYTES)
			new_cap = MTK_CCCI_SCRATCH_MAX_FILE_BYTES;
		delta = new_cap - h->node->cap;
		if (sfs->total_bytes + delta >
		    MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES) {
			new_cap = (size_t)end_pos;
			delta = new_cap - h->node->cap;
			if (sfs->total_bytes + delta >
			    MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES)
				return MTK_CCCI_FS_DISK_FULL;
		}
		new_buf = scratch_zalloc(sfs, new_cap);
		if (!new_buf)
			return MTK_CCCI_FS_GENERAL_FAILURE;
		if (h->node->data && h->node->size > 0U)
			memcpy(new_buf, h->node->data, h->node->size);
		if (h->node->data)
			scratch_free(sfs, h->node->data);
		h->node->data = new_buf;
		h->node->cap = new_cap;
		sfs->total_bytes += delta;
	}

	memcpy(h->node->data + h->pos, buf, num_bytes);
	h->pos = end_pos;
	if (end_pos > h->node->size)
		h->node->size = (size_t)end_pos;
	*written_out = num_bytes;
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_write(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			   const u8 *buf, u32 num_bytes, u32 *written_out)
{
	int rc;

	if (!written_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*written_out = 0U;
	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	rc = scratch_write_locked(sfs, handle, buf, num_bytes, written_out);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_write);

int mtk_ccci_scratch_close(struct mtk_ccci_scratch_fs *sfs, u32 handle)
{
	struct mtk_ccci_scratch_handle *h;

	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	h = scratch_get_handle(sfs, handle, false);
	if (!h) {
		mutex_unlock(&sfs->lock);
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}

	memset(h, 0, sizeof(*h));
	if (sfs->open_handles > 0U)
		sfs->open_handles--;
	mutex_unlock(&sfs->lock);
	return MTK_CCCI_FS_NO_ERROR;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_close);

int mtk_ccci_scratch_close_all(struct mtk_ccci_scratch_fs *sfs)
{
	u32 i;

	if (!sfs)
		return MTK_CCCI_FS_NO_ERROR;

	mutex_lock(&sfs->lock);
	for (i = 1U; i < MTK_CCCI_SCRATCH_MAX_HANDLES; i++) {
		if (sfs->handles[i].in_use) {
			memset(&sfs->handles[i], 0, sizeof(sfs->handles[i]));
			if (sfs->open_handles > 0U)
				sfs->open_handles--;
		}
	}
	mutex_unlock(&sfs->lock);
	return MTK_CCCI_FS_NO_ERROR;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_close_all);

static int scratch_mkdir_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
				const char *rel_path)
{
	struct mtk_ccci_scratch_node *node = NULL, *parent = NULL;
	const char *leaf = NULL;
	size_t leaf_len = 0U;
	int rc;

	rc = scratch_resolve_path(sfs, drv, rel_path, true, &node, &parent,
				  &leaf, &leaf_len);
	if (rc == MTK_CCCI_FS_NO_ERROR)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	if (rc != MTK_CCCI_FS_FILE_NOT_FOUND || !parent || !leaf)
		return rc;

	if (!scratch_alloc_node(sfs, parent, leaf, leaf_len,
				parent->drv_letter, true, false))
		return (sfs->node_count >= MTK_CCCI_SCRATCH_MAX_NODES) ?
		       MTK_CCCI_FS_DISK_FULL : MTK_CCCI_FS_GENERAL_FAILURE;

	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_mkdir(struct mtk_ccci_scratch_fs *sfs, char drv,
			   const char *rel_path)
{
	int rc;

	if (!sfs || !rel_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (rel_path[0] == '\0')
		return MTK_CCCI_FS_GENERAL_FAILURE;

	mutex_lock(&sfs->lock);
	rc = scratch_mkdir_locked(sfs, drv, rel_path);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_mkdir);

static int scratch_rmdir_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
				const char *rel_path)
{
	struct mtk_ccci_scratch_node *node = NULL;
	int rc;

	rc = scratch_resolve_path(sfs, drv, rel_path, true, &node, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !node)
		return rc;
	if (node->is_drive_root)
		return MTK_CCCI_FS_ACCESS_DENIED;
	if (!node->is_dir || node->first_child != NULL)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	if (scratch_subtree_in_use(sfs, node))
		return MTK_CCCI_FS_ACCESS_DENIED;

	scratch_unlink_child(node);
	scratch_free_single_node(sfs, node, NULL, NULL, NULL, NULL);
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_rmdir(struct mtk_ccci_scratch_fs *sfs, char drv,
			   const char *rel_path)
{
	int rc;

	if (!sfs || !rel_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (rel_path[0] == '\0')
		return MTK_CCCI_FS_ACCESS_DENIED;

	mutex_lock(&sfs->lock);
	rc = scratch_rmdir_locked(sfs, drv, rel_path);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_rmdir);

static int scratch_unlink_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
				 const char *rel_path)
{
	struct mtk_ccci_scratch_node *node = NULL;
	int rc;

	rc = scratch_resolve_path(sfs, drv, rel_path, true, &node, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !node)
		return rc;
	if (node->is_dir)
		return MTK_CCCI_FS_ACCESS_DENIED;
	if (scratch_subtree_in_use(sfs, node))
		return MTK_CCCI_FS_ACCESS_DENIED;

	scratch_unlink_child(node);
	scratch_free_single_node(sfs, node, NULL, NULL, NULL, NULL);
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_unlink(struct mtk_ccci_scratch_fs *sfs, char drv,
			    const char *rel_path)
{
	int rc;

	if (!sfs || !rel_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (rel_path[0] == '\0')
		return MTK_CCCI_FS_ACCESS_DENIED;

	mutex_lock(&sfs->lock);
	rc = scratch_unlink_locked(sfs, drv, rel_path);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_unlink);

static int scratch_xdelete_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
				  const char *rel_path, u32 flags)
{
	struct mtk_ccci_scratch_node *target = NULL, *cur;
	bool going_down = true;
	int deleted = 0, rc;

	rc = scratch_resolve_path(sfs, drv, rel_path, false, &target, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !target)
		return rc;
	if (!target->is_dir)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (scratch_subtree_in_use(sfs, target))
		return MTK_CCCI_FS_ACCESS_DENIED;

	/* Iterative post-order traversal; going_down prevents re-entering preserved dirs */
	cur = target->first_child;
	while (cur) {
		struct mtk_ccci_scratch_node *next = cur->next_sibling;
		struct mtk_ccci_scratch_node *parent = cur->parent;

		if (going_down && cur->is_dir && cur->first_child &&
		    (flags & MTK_CCCI_FS_RECURSIVE_TYPE)) {
			cur = cur->first_child;
			continue;
		}
		if (!cur->is_dir && (flags & MTK_CCCI_FS_FILE_TYPE)) {
			scratch_unlink_child(cur);
			scratch_free_single_node(sfs, cur, NULL, NULL,
						 NULL, NULL);
			deleted++;
		} else if (cur->is_dir && !cur->first_child &&
			   (flags & MTK_CCCI_FS_DIR_TYPE)) {
			scratch_unlink_child(cur);
			scratch_free_single_node(sfs, cur, NULL, NULL,
						 NULL, NULL);
			deleted++;
		}
		if (next) {
			cur = next;
			going_down = true;
		} else if (parent && parent != target) {
			cur = parent;
			going_down = false;
		} else {
			cur = NULL;
		}
	}

	if ((flags & MTK_CCCI_FS_DIR_TYPE) &&
	    (flags & MTK_CCCI_FS_RECURSIVE_TYPE) &&
	    !target->is_drive_root && !target->first_child) {
		scratch_unlink_child(target);
		scratch_free_single_node(sfs, target, NULL, NULL, NULL, NULL);
		deleted++;
	}
	return deleted;
}

int mtk_ccci_scratch_xdelete(struct mtk_ccci_scratch_fs *sfs, char drv,
			     const char *rel_path, u32 flags)
{
	u32 allowed = MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE |
		      MTK_CCCI_FS_RECURSIVE_TYPE;
	int rc;

	if (!sfs || !rel_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if ((flags & allowed) == 0U || (flags & ~allowed) != 0U)
		return MTK_CCCI_FS_PARAM_ERROR;

	mutex_lock(&sfs->lock);
	rc = scratch_xdelete_locked(sfs, drv, rel_path, flags);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_xdelete);

static int scratch_rename_locked(struct mtk_ccci_scratch_fs *sfs, char src_drv,
				 const char *src_rel, char dst_drv,
				 const char *dst_rel)
{
	struct mtk_ccci_scratch_node *src_node = NULL, *dst_node = NULL;
	struct mtk_ccci_scratch_node *dst_parent = NULL;
	const char *dst_leaf = NULL;
	size_t dst_leaf_len = 0U;
	int rc;

	rc = scratch_resolve_path(sfs, src_drv, src_rel, true, &src_node, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !src_node)
		return rc;
	if (src_node->is_drive_root || scratch_subtree_in_use(sfs, src_node))
		return MTK_CCCI_FS_ACCESS_DENIED;

	rc = scratch_resolve_path(sfs, dst_drv, dst_rel, true, &dst_node,
				  &dst_parent, &dst_leaf, &dst_leaf_len);
	if (rc == MTK_CCCI_FS_NO_ERROR)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	if (rc != MTK_CCCI_FS_FILE_NOT_FOUND || !dst_parent || !dst_leaf ||
	    dst_leaf_len >= MTK_CCCI_SCRATCH_NAME_MAX)
		return rc;
	if (scratch_node_is_ancestor(src_node, dst_parent))
		return MTK_CCCI_FS_PARAM_ERROR;

	scratch_unlink_child(src_node);
	memcpy(src_node->name, dst_leaf, dst_leaf_len);
	src_node->name[dst_leaf_len] = '\0';
	if (src_node->drv_letter != dst_parent->drv_letter)
		scratch_set_subtree_drive(src_node, dst_parent->drv_letter);
	scratch_link_child(dst_parent, src_node);
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_rename(struct mtk_ccci_scratch_fs *sfs, char src_drv,
			    const char *src_rel, char dst_drv,
			    const char *dst_rel)
{
	int rc;

	if (!sfs || !src_rel || !dst_rel)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (src_rel[0] == '\0' || dst_rel[0] == '\0')
		return MTK_CCCI_FS_ACCESS_DENIED;

	mutex_lock(&sfs->lock);
	rc = scratch_rename_locked(sfs, src_drv, src_rel, dst_drv, dst_rel);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_rename);

static int scratch_move_locked(struct mtk_ccci_scratch_fs *sfs, char src_drv,
			       const char *src_rel, char dst_drv,
			       const char *dst_rel, u32 flags)
{
	struct mtk_ccci_scratch_node *src_node = NULL, *dst_node = NULL;
	struct mtk_ccci_scratch_node *dst_parent = NULL, *copy_node;
	const char *dst_leaf = NULL;
	size_t dst_leaf_len = 0U, dst_bytes = 0U;
	u32 dst_nodes = 0U;
	int rc;

	rc = scratch_resolve_path(sfs, src_drv, src_rel, true, &src_node, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !src_node)
		return rc;
	if (src_node->is_drive_root)
		return MTK_CCCI_FS_ACCESS_DENIED;
	if ((flags & MTK_CCCI_FS_MOVE_KILL) &&
	    scratch_subtree_in_use(sfs, src_node))
		return MTK_CCCI_FS_ACCESS_DENIED;

	rc = scratch_resolve_path(sfs, dst_drv, dst_rel, true, &dst_node,
				  &dst_parent, &dst_leaf, &dst_leaf_len);
	if (rc != MTK_CCCI_FS_NO_ERROR && rc != MTK_CCCI_FS_FILE_NOT_FOUND)
		return rc;
	if (!dst_parent || !dst_leaf ||
	    dst_leaf_len >= MTK_CCCI_SCRATCH_NAME_MAX)
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	if (src_node == dst_node)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (scratch_node_is_ancestor(src_node, dst_parent))
		return MTK_CCCI_FS_PARAM_ERROR;

	if ((flags & MTK_CCCI_FS_MOVE_COPY) && src_node->is_dir)
		return MTK_CCCI_FS_ACCESS_DENIED;

	if (dst_node) {
		if (!(flags & MTK_CCCI_FS_MOVE_OVERWRITE))
			return MTK_CCCI_FS_GENERAL_FAILURE;
		if (dst_node->is_dir &&
		    (!src_node->is_dir || (flags & MTK_CCCI_FS_MOVE_COPY) ||
		     dst_node->first_child != NULL))
			return MTK_CCCI_FS_ACCESS_DENIED;
		if (scratch_subtree_in_use(sfs, dst_node))
			return MTK_CCCI_FS_ACCESS_DENIED;
		scratch_subtree_accounting(dst_node, &dst_nodes, &dst_bytes);
	}

	if (flags & MTK_CCCI_FS_MOVE_COPY) {
		if (sfs->node_count - dst_nodes >= MTK_CCCI_SCRATCH_MAX_NODES)
			return MTK_CCCI_FS_DISK_FULL;
		if (sfs->total_bytes - dst_bytes + src_node->size >
		    MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES)
			return MTK_CCCI_FS_DISK_FULL;

		/* Allocate replacement before deleting dst_node so OOM preserves dst_node */
		copy_node = scratch_alloc_node_raw(sfs, dst_leaf, dst_leaf_len,
						   dst_parent->drv_letter,
						   false, false);
		if (!copy_node)
			return MTK_CCCI_FS_GENERAL_FAILURE;
		if (src_node->size > 0U && src_node->data) {
			copy_node->data = scratch_zalloc(sfs, src_node->size);
			if (!copy_node->data) {
				scratch_free(sfs, copy_node);
				return MTK_CCCI_FS_GENERAL_FAILURE;
			}
			memcpy(copy_node->data, src_node->data, src_node->size);
			copy_node->cap = src_node->size;
			copy_node->size = src_node->size;
		}
		if (dst_node)
			scratch_free_subtree(sfs, dst_node, NULL, NULL,
					     NULL, NULL);
		scratch_link_child(dst_parent, copy_node);
		sfs->node_count++;
		sfs->file_count++;
		sfs->total_bytes += copy_node->cap;
		if (flags & MTK_CCCI_FS_MOVE_KILL) {
			scratch_unlink_child(src_node);
			scratch_free_single_node(sfs, src_node, NULL, NULL,
						 NULL, NULL);
		}
		return MTK_CCCI_FS_NO_ERROR;
	}

	/* MOVE_KILL without COPY: reparent/rename in RAM */
	if (dst_node)
		scratch_free_subtree(sfs, dst_node, NULL, NULL, NULL, NULL);
	scratch_unlink_child(src_node);
	memcpy(src_node->name, dst_leaf, dst_leaf_len);
	src_node->name[dst_leaf_len] = '\0';
	if (src_node->drv_letter != dst_parent->drv_letter)
		scratch_set_subtree_drive(src_node, dst_parent->drv_letter);
	scratch_link_child(dst_parent, src_node);
	return MTK_CCCI_FS_NO_ERROR;
}

int mtk_ccci_scratch_move(struct mtk_ccci_scratch_fs *sfs, char src_drv,
			  const char *src_rel, char dst_drv,
			  const char *dst_rel, u32 flags)
{
	u32 allowed = MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_KILL |
		      MTK_CCCI_FS_MOVE_OVERWRITE;
	int rc;

	if (!sfs || !src_rel || !dst_rel)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (src_rel[0] == '\0' || dst_rel[0] == '\0')
		return MTK_CCCI_FS_ACCESS_DENIED;
	if ((flags & (MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_KILL)) == 0U ||
	    (flags & ~allowed) != 0U)
		return MTK_CCCI_FS_PARAM_ERROR;

	mutex_lock(&sfs->lock);
	rc = scratch_move_locked(sfs, src_drv, src_rel, dst_drv, dst_rel,
				 flags);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_move);

int mtk_ccci_scratch_get_attr(struct mtk_ccci_scratch_fs *sfs, char drv,
			      const char *rel_path)
{
	struct mtk_ccci_scratch_node *node = NULL;
	int rc;

	if (!sfs || !rel_path)
		return MTK_CCCI_FS_PARAM_ERROR;

	mutex_lock(&sfs->lock);
	rc = scratch_resolve_path(sfs, drv, rel_path, false, &node, NULL,
				  NULL, NULL);
	if (rc == MTK_CCCI_FS_NO_ERROR && node)
		rc = mtk_ccci_fs_attr_from_mode(node->mode);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_get_attr);

int mtk_ccci_scratch_get_file_detail(
	struct mtk_ccci_scratch_fs *sfs, char drv, const char *rel_path,
	struct mtk_ccci_fs_file_detail *detail_out)
{
	struct mtk_ccci_scratch_node *node = NULL;
	int rc;

	if (!sfs || !rel_path || !detail_out)
		return MTK_CCCI_FS_PARAM_ERROR;

	memset(detail_out, 0, sizeof(*detail_out));

	mutex_lock(&sfs->lock);
	rc = scratch_resolve_path(sfs, drv, rel_path, false, &node, NULL,
				  NULL, NULL);
	mutex_unlock(&sfs->lock);
	if (rc == MTK_CCCI_FS_NO_ERROR && !node)
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_get_file_detail);

int mtk_ccci_scratch_get_disk_info(struct mtk_ccci_scratch_fs *sfs, char drv,
				   struct mtk_ccci_fs_disk_facts *facts_out)
{
	size_t used, free_bytes;
	int idx;

	if (!sfs || !facts_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	idx = scratch_drive_index(drv);
	if (idx < 0)
		return MTK_CCCI_FS_DRIVE_NOT_FOUND;

	mutex_lock(&sfs->lock);
	used = sfs->total_bytes;
	mutex_unlock(&sfs->lock);
	free_bytes = (used < MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES) ?
		     (MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES - used) : 0U;

	memset(facts_out, 0, sizeof(*facts_out));
	facts_out->drive_letter = scratch_drive_letters[idx];
	facts_out->write_protect = false;
	facts_out->block_size = MTK_CCCI_SCRATCH_BLK_SIZE;
	facts_out->total_blocks = MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES /
				  MTK_CCCI_SCRATCH_BLK_SIZE;
	facts_out->free_blocks = free_bytes / MTK_CCCI_SCRATCH_BLK_SIZE;
	return MTK_CCCI_FS_NO_ERROR;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_get_disk_info);

static int scratch_scan_dir(struct mtk_ccci_scratch_node *dir,
			    const char *pattern, u8 attr_req, u8 attr_mask,
			    u32 *idx_io, u32 max_chars,
			    u8 *dos_entry_out, size_t dos_entry_cap,
			    u8 *wname_out, size_t wname_cap,
			    size_t *wname_bytes_out)
{
	struct mtk_ccci_scratch_node *cur = dir->first_child;
	u32 pos = 0U;

	while (cur && pos < *idx_io) {
		cur = cur->next_sibling;
		pos++;
	}

	while (cur) {
		pos++;
		if (scratch_pat_match(pattern, cur->name)) {
			u8 file_attr = (u8)mtk_ccci_fs_attr_from_mode(cur->mode);

			if ((file_attr & attr_req) == attr_req &&
			    (file_attr & attr_mask) == 0U) {
				u8 lfn = MTK_CCCI_FS_FIND_NOT_MATCH;

				*idx_io = pos;
				scratch_encode_wname(cur->name, max_chars,
						     wname_out, wname_cap,
						     wname_bytes_out, &lfn);
				scratch_encode_dos_entry(cur, lfn,
							 dos_entry_out,
							 dos_entry_cap);
				return MTK_CCCI_FS_NO_ERROR;
			}
		}
		cur = cur->next_sibling;
	}

	*idx_io = pos;
	return MTK_CCCI_FS_NO_MORE_FILES;
}

static int scratch_find_first_locked(struct mtk_ccci_scratch_fs *sfs, char drv,
				     const char *rel_pattern, u8 attr,
				     u8 attr_mask, u32 max_chars,
				     u8 *dos_entry_out, size_t dos_entry_cap,
				     u8 *wname_out, size_t wname_cap,
				     size_t *wname_bytes_out, s32 *handle_out)
{
	char dir_rel[MTK_CCCI_FS_PATH_MAX];
	struct mtk_ccci_scratch_node *dir = NULL;
	const char *last_slash, *pat;
	size_t dir_len, pat_len;
	u32 scan_idx = 0U, hidx = 0U;
	int rc;

	if (rel_pattern[0] == '/') {
		*handle_out = MTK_CCCI_FS_INVALID_FILENAME;
		return 0;
	}

	last_slash = strrchr(rel_pattern, '/');
	if (last_slash) {
		dir_len = (size_t)(last_slash - rel_pattern);
		if (dir_len >= sizeof(dir_rel)) {
			*handle_out = MTK_CCCI_FS_PATH_OVER_LEN;
			return 0;
		}
		memcpy(dir_rel, rel_pattern, dir_len);
		dir_rel[dir_len] = '\0';
		pat = last_slash + 1U;
	} else {
		dir_rel[0] = '\0';
		pat = rel_pattern;
	}

	pat_len = strlen(pat);
	if (pat_len == 0U || pat_len >= MTK_CCCI_SCRATCH_NAME_MAX ||
	    (pat_len == 1U && pat[0] == '.') ||
	    (pat_len == 2U && pat[0] == '.' && pat[1] == '.')) {
		*handle_out = MTK_CCCI_FS_INVALID_FILENAME;
		return 0;
	}

	rc = scratch_resolve_path(sfs, drv, dir_rel, false, &dir, NULL,
				  NULL, NULL);
	if (rc != MTK_CCCI_FS_NO_ERROR || !dir || !dir->is_dir) {
		*handle_out = (rc == MTK_CCCI_FS_NO_ERROR) ?
			      MTK_CCCI_FS_PATH_NOT_FOUND : rc;
		return 0;
	}

	rc = scratch_alloc_handle(sfs, &hidx);
	if (rc != 0) {
		*handle_out = rc;
		return 0;
	}

	rc = scratch_scan_dir(dir, pat, attr, attr_mask, &scan_idx, max_chars,
			      dos_entry_out, dos_entry_cap, wname_out,
			      wname_cap, wname_bytes_out);
	if (rc != MTK_CCCI_FS_NO_ERROR) {
		*wname_bytes_out = 0U;
		if (dos_entry_out &&
		    dos_entry_cap >= MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
			memset(dos_entry_out, 0,
			       MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
		*handle_out = rc;
		return 0;
	}

	sfs->handles[hidx].in_use = true;
	sfs->handles[hidx].is_search = true;
	sfs->handles[hidx].drv_letter = dir->drv_letter;
	sfs->handles[hidx].search_dir = dir;
	sfs->handles[hidx].search_idx = scan_idx;
	memcpy(sfs->handles[hidx].search_pattern, pat, pat_len + 1U);
	sfs->handles[hidx].attr_req = attr;
	sfs->handles[hidx].attr_mask = attr_mask;
	sfs->open_handles++;
	*handle_out = (s32)(MTK_CCCI_FS_HANDLE_SCRATCH_BASE + hidx);
	return 0;
}

int mtk_ccci_scratch_find_first(struct mtk_ccci_scratch_fs *sfs, char drv,
				const char *rel_pattern, u8 attr, u8 attr_mask,
				u32 max_chars, u8 *dos_entry_out,
				size_t dos_entry_cap, u8 *wname_out,
				size_t wname_cap, size_t *wname_bytes_out,
				s32 *handle_out)
{
	int rc;

	if (!handle_out || !wname_bytes_out)
		return -EINVAL;
	*wname_bytes_out = 0U;
	*handle_out = MTK_CCCI_FS_PARAM_ERROR;
	if (dos_entry_out && dos_entry_cap >= MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
		memset(dos_entry_out, 0, MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
	if (!sfs || !rel_pattern)
		return -EINVAL;

	mutex_lock(&sfs->lock);
	rc = scratch_find_first_locked(sfs, drv, rel_pattern, attr, attr_mask,
				       max_chars, dos_entry_out, dos_entry_cap,
				       wname_out, wname_cap, wname_bytes_out,
				       handle_out);
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_find_first);

int mtk_ccci_scratch_find_next(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			       u32 max_chars, u8 *dos_entry_out,
			       size_t dos_entry_cap, u8 *wname_out,
			       size_t wname_cap, size_t *wname_bytes_out)
{
	struct mtk_ccci_scratch_handle *h;
	int rc;

	if (!wname_bytes_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*wname_bytes_out = 0U;
	if (dos_entry_out && dos_entry_cap >= MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
		memset(dos_entry_out, 0, MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	h = scratch_get_handle(sfs, handle, true);
	if (!h || !h->search_dir) {
		mutex_unlock(&sfs->lock);
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}

	rc = scratch_scan_dir(h->search_dir, h->search_pattern,
			      h->attr_req, h->attr_mask, &h->search_idx,
			      max_chars, dos_entry_out, dos_entry_cap,
			      wname_out, wname_cap, wname_bytes_out);
	if (rc != MTK_CCCI_FS_NO_ERROR) {
		*wname_bytes_out = 0U;
		if (dos_entry_out &&
		    dos_entry_cap >= MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
			memset(dos_entry_out, 0,
			       MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
	}
	mutex_unlock(&sfs->lock);
	return rc;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_find_next);

int mtk_ccci_scratch_find_close(struct mtk_ccci_scratch_fs *sfs, u32 handle)
{
	struct mtk_ccci_scratch_handle *h;

	if (!sfs)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	mutex_lock(&sfs->lock);
	h = scratch_get_handle(sfs, handle, true);
	if (!h) {
		mutex_unlock(&sfs->lock);
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}

	memset(h, 0, sizeof(*h));
	if (sfs->open_handles > 0U)
		sfs->open_handles--;
	mutex_unlock(&sfs->lock);
	return MTK_CCCI_FS_NO_ERROR;
}
EXPORT_SYMBOL_GPL(mtk_ccci_scratch_find_close);

struct mtk_ccci_ccb_buf_cfg {
	u32 dl_page_size;
	u32 ul_page_size;
	u32 dl_buf_size;
	u32 ul_buf_size;
};

static const struct mtk_ccci_ccb_buf_cfg gen97_ccb_cfgs[MTK_CCCI_CCB_CFG_COUNT] = {
	/* SMEM_USER_CCB_DHL (entries 0..17, offset 0) */
	{ 1024U, 1024U, 32U * 1024U, 32U * 1024U },
	{ 20U * 1024U, 128U, 120U * 1024U, 128U },
	{ 512U, 1024U, 36U * 1024U, 32U * 1024U },
	{ 512U, 128U, 32U * 1024U, 128U },
	{ 512U, 128U, 32U * 1024U, 128U },
	{ 512U, 128U, 128U * 1024U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 128U, 128U },
	{ 128U, 128U, 640U, 128U },
	/* SMEM_USER_CCB_MD_MONITOR (entry 18) */
	{ 512U, 1024U, 16U * 1024U, 16U * 1024U },
	/* SMEM_USER_CCB_META (entry 19) */
	{ 65U * 1024U, 65U * 1024U, 520U * 1024U, 520U * 1024U },
};

int mtk_ccci_ccb_ctrl_init(void *ctrl_buf, size_t ctrl_cap, u32 *used_out)
{
	u32 i;

	if (used_out)
		*used_out = 0U;

	if (!ctrl_buf)
		return -EINVAL;
	if (ctrl_cap < MTK_CCCI_CCB_CTRL_USED_SIZE)
		return -ENOSPC;

	memset(ctrl_buf, 0, ctrl_cap);
	for (i = 0; i < MTK_CCCI_CCB_CFG_COUNT; i++) {
		u8 *hdr = (u8 *)ctrl_buf + (size_t)i * MTK_CCCI_CCB_CTRL_HDR_SIZE;

		/* Matches libccci_util.so ccci_ccb_init_users() (0x8360..0x83dc) */
		put_le32_at(hdr, 0x14U, gen97_ccb_cfgs[i].dl_page_size);
		put_le32_at(hdr, 0x18U, gen97_ccb_cfgs[i].dl_buf_size);
		put_le32_at(hdr, 0x1cU, MTK_CCCI_CCB_GUARD_INIT);
		put_le32_at(hdr, 0x34U, gen97_ccb_cfgs[i].ul_page_size);
		put_le32_at(hdr, 0x38U, gen97_ccb_cfgs[i].ul_buf_size);
		put_le32_at(hdr, 0x3cU, MTK_CCCI_CCB_GUARD_INIT);
	}

	if (used_out)
		*used_out = MTK_CCCI_CCB_CTRL_USED_SIZE;

	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_ccb_ctrl_init);

/*
 * Registration order and queue assignment match MiCode beryl-u-oss
 * eccci/port/port_cfg.c:365-367 (ttyC0 AT) -> 484-487 (ttyCMIPC0),
 * both bound to DATA_AT_CMD_Q = 5.
 */
static const struct mtk_ccci_q5_port_cfg gen97_q5_port_cfgs[MTK_CCCI_Q5_PORT_COUNT] = {
	[MTK_CCCI_Q5_PORT_AT] = {
		.id = MTK_CCCI_Q5_PORT_AT,
		.tx_ch = MTK_CCCI_CH_UART2_TX,
		.rx_ch = MTK_CCCI_CH_UART2_RX,
		.q_idx = MTK_CCCI_Q5_IDX,
		.allow_rx_when_closed = true,
		.stock_name = "ttyC0",
	},
	[MTK_CCCI_Q5_PORT_MIPC0] = {
		.id = MTK_CCCI_Q5_PORT_MIPC0,
		.tx_ch = MTK_CCCI_CH_MIPC0_TX,
		.rx_ch = MTK_CCCI_CH_MIPC0_RX,
		.q_idx = MTK_CCCI_Q5_IDX,
		.allow_rx_when_closed = false,
		.stock_name = "ttyCMIPC0",
	},
};

const struct mtk_ccci_q5_port_cfg *mtk_ccci_q5_port_cfgs(size_t *count_out)
{
	if (count_out)
		*count_out = ARRAY_SIZE(gen97_q5_port_cfgs);
	return gen97_q5_port_cfgs;
}
EXPORT_SYMBOL_GPL(mtk_ccci_q5_port_cfgs);

const struct mtk_ccci_q5_port_cfg *mtk_ccci_q5_port_by_rx_ch(u16 rx_ch)
{
	size_t i;

	for (i = 0U; i < ARRAY_SIZE(gen97_q5_port_cfgs); i++) {
		if (gen97_q5_port_cfgs[i].rx_ch == rx_ch)
			return &gen97_q5_port_cfgs[i];
	}
	return NULL;
}
EXPORT_SYMBOL_GPL(mtk_ccci_q5_port_by_rx_ch);

int mtk_ccci_build_port_tx_pkt(u16 tx_ch, u16 tx_seq, bool assert_bit,
			       const void *payload, size_t payload_len,
			       void *pkt_out, size_t pkt_cap,
			       size_t *pkt_len_out)
{
	size_t total_len;

	if (pkt_len_out)
		*pkt_len_out = 0U;

	if (!payload || !pkt_out || !pkt_len_out)
		return -EINVAL;

	if (payload_len == 0U || payload_len > MTK_CCCI_DEFAULT_NET_MTU)
		return -EINVAL;

	total_len = MTK_CCCI_HDR_SIZE + payload_len;
	if (pkt_cap < total_len)
		return -ENOSPC;

	write_ccci_hdr(pkt_out, 0U, (u32)total_len, tx_ch, tx_seq, assert_bit,
		       0U);
	memcpy((u8 *)pkt_out + MTK_CCCI_HDR_SIZE, payload, payload_len);
	*pkt_len_out = total_len;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_build_port_tx_pkt);

int mtk_ccci_parse_port_rx_pkt(const void *pkt, size_t pkt_len,
			       u16 *rx_ch_out, u16 *rx_seq_out,
			       bool *assert_out, const u8 **payload_out,
			       size_t *payload_len_out)
{
	u32 data0, data1, reserved;
	u16 ch, seq;
	bool assert_bit;

	if (payload_out)
		*payload_out = NULL;
	if (payload_len_out)
		*payload_len_out = 0U;

	if (!pkt || !rx_ch_out || !rx_seq_out || !assert_out ||
	    !payload_out || !payload_len_out)
		return -EINVAL;

	if (pkt_len < MTK_CCCI_HDR_SIZE || pkt_len > MTK_CCCI_Q5_MAX_PKT_SIZE)
		return -EPROTO;

	read_ccci_hdr(pkt, &data0, &data1, &ch, &seq, &assert_bit, &reserved);
	*rx_ch_out = ch;
	*rx_seq_out = seq;
	*assert_out = assert_bit;
	*payload_out = (const u8 *)pkt + MTK_CCCI_HDR_SIZE;
	*payload_len_out = pkt_len - MTK_CCCI_HDR_SIZE;
	return 0;
}
EXPORT_SYMBOL_GPL(mtk_ccci_parse_port_rx_pkt);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("Pure MT6855 Gen97 CCCI HS1-HS3 handshake helpers");
MODULE_LICENSE("GPL");
