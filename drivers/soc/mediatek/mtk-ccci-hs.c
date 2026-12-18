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
#include <linux/string.h>
#include <linux/types.h>
#include <linux/unaligned.h>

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
	cfg->ap_features[MTK_CCCI_FT_CCISM_SMEM].support_mask = MTK_CCCI_FEAT_NOT_SUPPORT;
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

	case MTK_CCCI_FT_CCIF_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_CCISM_MCU, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

	case MTK_CCCI_FT_CCISM_SMEM:
		encode_shm_payload(cfg, MTK_SMEM_USER_CCISM_SCP, 0, payload, announced_mask);
		return append_rt_tlv(smem_buf, smem_cap, pos, feat_id, mask, ver, payload, 8);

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

int mtk_ccci_ccism_ringbuf_init_gen97(void *smem_buf, size_t smem_cap,
				      bool is_exp, u32 *total_bytes_out)
{
	const u32 *rx_tbl = is_exp ? gen97_rx_exp_sizes : gen97_rx_q_sizes;
	const u32 *tx_tbl = is_exp ? gen97_tx_exp_sizes : gen97_tx_q_sizes;
	const u32 expected_total = is_exp ?
		MTK_CCIF_GEN97_EXP_SMEM_TOTAL_SIZE :
		MTK_CCIF_GEN97_SMEM_TOTAL_SIZE;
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

	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	put_le32_at(buf, 0x18, w);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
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

int mtk_ccci_fs_parse_req(const void *buf, size_t len,
			  struct mtk_ccci_fs_req *out)
{
	if (!out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	return parse_tlv_req_common(buf, len, MTK_CCCI_CH_FS_RX,
				    MTK_CCCI_FS_REQ_BUF_NUM - 1U,
				    MTK_CCCI_FS_MAX_ARG_NUM,
				    MTK_CCCI_FS_MAX_BUF_SIZE,
				    true, true, true,
				    &out->data0, &out->data1,
				    &out->channel, &out->seq_num,
				    &out->assert_bit, &out->reserved,
				    &out->op_id, &out->argc, out->args);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_parse_req);

int mtk_ccci_fs_build_reply(const struct mtk_ccci_fs_req *req,
			    u16 tx_seq, bool assert_bit,
			    const struct mtk_ccci_rpc_arg *out_args,
			    u32 out_argc,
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
				      MTK_CCCI_FS_MAX_PKT_SIZE,
				      reply_buf, reply_cap, reply_len_out);
}
EXPORT_SYMBOL_GPL(mtk_ccci_fs_build_reply);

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

		if (ch == 0U)
			break;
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
	/* Drive roots defined in ccci_fsd.h:33-60,333-335 and ccci_fsd.c:48-53 */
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
	default:
		return NULL;
	}
}

static enum mtk_ccci_fs_path_class
fs_classify_drive_prefix(const char *conv, size_t len, bool disk_only,
			 char *drv_out, const char **root_out,
			 const char **class_label_out, int *fs_err_out)
{
	const char *sens_lbl;
	char drv = '\0';

	if (fs_has_dot_traversal(conv, len)) {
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
			if (class_label_out)
				*class_label_out = sens_lbl;
			if (fs_err_out)
				*fs_err_out = MTK_CCCI_FS_ACCESS_DENIED;
			return MTK_CCCI_FS_PATH_SENSITIVE;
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
	 * ccci_fsd.h:36,59,333,335 and ccci_fsd.c:48,52.
	 */
	if (drv == 'T') {
		*root_out = "/vendor/etc/mdota";
		if (class_label_out)
			*class_label_out = "allowed-ro:mdota";
	} else if (drv == 'W') {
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

enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_ex(const u8 *utf16le, size_t byte_len,
			      char *host_path_out, size_t host_cap,
			      const char **class_label_out,
			      int *fs_err_out)
{
	char conv[MTK_CCCI_FS_PATH_MAX];
	const char *root = NULL;
	const char *sub;
	enum mtk_ccci_fs_path_class cls;
	size_t out_len = 0, root_len, sub_len;

	if (host_path_out && host_cap > 0)
		host_path_out[0] = '\0';
	if (class_label_out)
		*class_label_out = "invalid:syntax";
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;

	if (!fs_decode_utf16le_ascii(utf16le, byte_len, true, conv,
				     sizeof(conv), &out_len))
		return MTK_CCCI_FS_PATH_INVALID;

	cls = fs_classify_drive_prefix(conv, out_len, false, NULL, &root,
				       class_label_out, fs_err_out);
	if (cls != MTK_CCCI_FS_PATH_ALLOWED_RO)
		return cls;

	sub = conv + 2U;
	if (sub[0] == '/')
		sub++;
	if (sub[0] == '\0' || sub[0] == '/') {
		if (class_label_out)
			*class_label_out = "invalid:syntax";
		if (fs_err_out)
			*fs_err_out = MTK_CCCI_FS_INVALID_FILENAME;
		return MTK_CCCI_FS_PATH_INVALID;
	}

	root_len = strlen(root);
	sub_len = strlen(sub);
	if (host_path_out && host_cap > 0) {
		if (root_len + 1U + sub_len + 1U > host_cap) {
			if (class_label_out)
				*class_label_out = "invalid:overlen";
			if (fs_err_out)
				*fs_err_out = MTK_CCCI_FS_PATH_OVER_LEN;
			return MTK_CCCI_FS_PATH_INVALID;
		}
		memcpy(host_path_out, root, root_len);
		host_path_out[root_len] = '/';
		memcpy(host_path_out + root_len + 1U, sub, sub_len + 1U);
	}

	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_NO_ERROR;
	return MTK_CCCI_FS_PATH_ALLOWED_RO;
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
mtk_ccci_fs_classify_disk_name_ex(const u8 *raw, size_t byte_len,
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

	cls = fs_classify_drive_prefix(conv, out_len, true, &drv, &root,
				       class_label_out, fs_err_out);
	if (cls != MTK_CCCI_FS_PATH_ALLOWED_RO)
		return cls;

	if (drive_letter_out)
		*drive_letter_out = drv;
	if (host_root_out)
		*host_root_out = root;
	if (fs_err_out)
		*fs_err_out = MTK_CCCI_FS_NO_ERROR;
	return MTK_CCCI_FS_PATH_ALLOWED_RO;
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

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("Pure MT6855 Gen97 CCCI HS1-HS3 handshake helpers");
MODULE_LICENSE("GPL");
