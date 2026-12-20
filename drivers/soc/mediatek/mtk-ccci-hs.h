/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026 Omnipha
 *
 * Pure, hardware-free helpers for the MediaTek MT6855 / Gen97 CCCI boot
 * handshake (HS1 -> HS2 -> HS3) over SoC CCIF (#96).
 *
 * Protocol definitions and timeouts match MiCode/Xiaomi_Kernel_OpenSource
 * (branch beryl-u-oss, drivers/misc/mediatek/eccci/) and stock KingKong 11
 * ccci_ccif.ko / ccci_md_all.ko.
 */

#ifndef __MTK_CCCI_HS_H__
#define __MTK_CCCI_HS_H__

#include <linux/types.h>

/* Gen97 CCIF channels (eccci/hif/ccif_hif_reg.h) */
#define MTK_CCIF_CH_NUM			24U
#define MTK_CCIF_H2D_RINGQ0		0U
#define MTK_CCIF_D2H_RINGQ0		0U
#define MTK_CCIF_H2D_RINGQ1		1U
#define MTK_CCIF_D2H_RINGQ1		1U
#define MTK_CCIF_H2D_RINGQ4		4U
#define MTK_CCIF_D2H_RINGQ4		4U
#define MTK_CCIF_H2D_RINGQ5		5U
#define MTK_CCIF_D2H_RINGQ5		5U
#define MTK_CCIF_H2D_SRAM		15U
#define MTK_CCIF_D2H_SRAM		15U
#define MTK_CCIF_D2H_EX_INIT		16U
#define MTK_CCIF_D2H_EX_INIT_DONE	17U
#define MTK_CCIF_D2H_EX_CLEARQ_DONE	18U
#define MTK_CCIF_D2H_EX_ALLQ_RESET	19U
#define MTK_CCIF_AP_MD_PEER_WAKEUP	20U
#define MTK_CCIF_AP_MD_SEQ_ERROR	21U
#define MTK_CCIF_AP_MD_DATA_NOTIFY	23U

/* CCIF SRAM layout offsets (eccci/hif/ccif_hif_reg.h, ccci_hif_ccif.h) */
#define MTK_CCIF_SRAM_MMIO_OFF		0x100U
#define MTK_CCIF_SRAM_SIZE		0x200U
#define MTK_CCCI_HS1_SRAM_OFF		0x000U
#define MTK_CCCI_HS1_DATA_SRAM_OFF	0x010U
#define MTK_CCCI_HS2_SRAM_OFF		0x0f0U
#define MTK_CCCI_HS2_DATA_SRAM_OFF	0x100U
#define MTK_CCCI_NBRT_SRAM_OFF		0x1f4U

/* CCCI logical channels (eccci/inc/ccci_core.h) */
#define MTK_CCCI_CH_CONTROL_RX		0U
#define MTK_CCCI_CH_CONTROL_TX		1U
#define MTK_CCCI_CH_SYSTEM_RX		2U
#define MTK_CCCI_CH_SYSTEM_TX		3U
#define MTK_CCCI_CH_AUDIO_RX		4U
#define MTK_CCCI_CH_AUDIO_TX		5U
#define MTK_CCCI_CH_UART1_RX		6U
#define MTK_CCCI_CH_UART1_TX		8U
#define MTK_CCCI_CH_UART2_RX		10U
#define MTK_CCCI_CH_UART2_TX		12U
#define MTK_CCCI_CH_FS_RX		14U
#define MTK_CCCI_CH_FS_TX		15U
#define MTK_CCCI_CH_RPC_RX		32U
#define MTK_CCCI_CH_RPC_TX		33U
#define MTK_CCCI_CH_MD_LOG_RX		42U
#define MTK_CCCI_CH_MD_LOG_TX		43U
#define MTK_CCCI_CH_STATUS_RX		67U
#define MTK_CCCI_CH_STATUS_TX		68U
#define MTK_CCCI_CH_MIPC0_RX		214U
#define MTK_CCCI_CH_MIPC0_TX		215U
#define MTK_CCCI_CH_MIPC9_RX		232U
#define MTK_CCCI_CH_MIPC9_TX		233U

/* CCCI header word[2] bitfields (mtk_ccci_common.h, t7xx_port_proxy.h) */
#define MTK_CCCI_HDR_CH_MASK		0x0000ffffU
#define MTK_CCCI_HDR_SEQ_SHIFT		16U
#define MTK_CCCI_HDR_SEQ_MASK		0x7fff0000U
#define MTK_CCCI_HDR_ASSERT_BIT		0x80000000U

/* Control message IDs & magic constants (mtk_ccci_common.h, ccci_modem.h) */
#define MTK_CCCI_MSG_MD_INIT_START_BOOT	0x0U
#define MTK_CCCI_MSG_MD_NORMAL_BOOT	0x0U
#define MTK_CCCI_MSG_MD_EX		0x4U
#define MTK_CCCI_MSG_DRV_VER_ERROR	0x5U
#define MTK_CCCI_MSG_MD_EX_REC_OK	0x6U
#define MTK_CCCI_MSG_MD_EX_PASS		0x8U
#define MTK_CCCI_CHK_ID_HS1		0x5555ffffU
#define MTK_CCCI_CHK_ID_MD_EX		0x45584350U	/* "EXCP" */
#define MTK_CCCI_CHK_ID_MD_EX_REC_OK	0x45524543U	/* "EREC" */

#define MTK_CCCI_MD_FEATURE_PATTERN	0x49434343U	/* "ICCC" LE */
#define MTK_CCCI_AP_FEATURE_PATTERN	0x43434349U	/* "CCCI" LE */
#define MTK_CCCI_FEATURE_COUNT		64U
#define MTK_CCCI_MD_RT_RESERVED_SIZE	152U
#define MTK_CCCI_AP_RT_RESERVED_SIZE	120U

/* Share-memory constants (ccci_common_config.h, ccci_modem.h) */
#define MTK_CCCI_SMEM_RUNTIME_AP_SIZE	0x800U
#define MTK_CCCI_SMEM_RUNTIME_MD_SIZE	0x800U
#define MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ	0x1000U
#define MTK_CCCI_EE_SMEM_TOTAL_SIZE	0x10000U
#define MTK_CCCI_MD_BANK4_NC_BASE	0x40000000U
#define MTK_CCCI_MD_BANK4_C_OFF_GEN97	0x08000000U
#define MTK_CCCI_DEFAULT_NET_MTU	(3584U - 128U)

/* Feature support masks (eccci/inc/ccci_modem.h) */
#define MTK_CCCI_FEAT_NOT_EXIST		0U
#define MTK_CCCI_FEAT_NOT_SUPPORT	1U
#define MTK_CCCI_FEAT_MUST_SUPPORT	2U
#define MTK_CCCI_FEAT_OPTIONAL_SUPPORT	3U
#define MTK_CCCI_FEAT_BACKWARD_COMPAT	4U

/* Share memory support modes (eccci/inc/ccci_modem.h) */
#define MTK_CCCI_SHM_EXTERNAL_MODEM	0U
#define MTK_CCCI_SHM_INTERNAL_MODEM	1U
#define MTK_CCCI_SHM_MULTI_MD_MPU	2U

/* Handshake packet wire sizes */
#define MTK_CCCI_HDR_SIZE		16U
#define MTK_CCCI_MD_QUERY_SIZE		224U
#define MTK_CCCI_HS1_LEGACY_SIZE	16U
#define MTK_CCCI_HS1_FULL_SIZE		240U
#define MTK_CCCI_AP_QUERY_V2_SIZE	220U
#define MTK_CCCI_HS2_V2_PKT_SIZE	236U
#define MTK_CCCI_AP_QUERY_V2_1_SIZE	156U
#define MTK_CCCI_HS2_V2_1_PKT_SIZE	172U
#define MTK_CCCI_RT_FEAT_HDR_SIZE	8U

/* FSM timeouts in milliseconds (eccci/fsm/ccci_fsm_internal.h) */
#define MTK_CCCI_EVENT_POLL_MS		20U
#define MTK_CCCI_BOOT_TIMEOUT_MS	30000U
#define MTK_CCCI_EX_CCIF_TIMEOUT_MS	10000U
#define MTK_CCCI_EX_REC_OK_TIMEOUT_MS	10000U
#define MTK_CCCI_EX_PASS_TIMEOUT_MS	10000U
#define MTK_CCCI_EE_DONE_TIMEOUT_MS	30000U

/* Runtime feature IDs (eccci/inc/ccci_modem.h) */
enum mtk_ccci_rt_feature_id {
	MTK_CCCI_FT_BOOT_INFO = 0,
	MTK_CCCI_FT_EXCEPTION_SMEM = 1,
	MTK_CCCI_FT_CCIF_SMEM = 2,
	MTK_CCCI_FT_SMART_LOGGING_SMEM = 3,
	MTK_CCCI_FT_MD1MD3_SMEM = 4,
	MTK_CCCI_FT_MISC_HIF_DMA_REMAP = 5,
	MTK_CCCI_FT_MISC_RTC_32K_LESS = 6,
	MTK_CCCI_FT_MISC_RANDOM_SEED = 7,
	MTK_CCCI_FT_MISC_GPS_COCLOCK = 8,
	MTK_CCCI_FT_MISC_SBP_ID = 9,
	MTK_CCCI_FT_MISC_CCCI = 10,
	MTK_CCCI_FT_MISC_CLIB_TIME = 11,
	MTK_CCCI_FT_MISC_C2K = 12,
	MTK_CCCI_FT_MD_IMAGE_START_MEM = 13,
	MTK_CCCI_FT_CCISM_SMEM = 14,
	MTK_CCCI_FT_CCB_SMEM = 15,
	MTK_CCCI_FT_DHL_RAW_SMEM = 16,
	MTK_CCCI_FT_DT_NETD_SMEM = 17,
	MTK_CCCI_FT_DT_USB_SMEM = 18,
	MTK_CCCI_FT_EE_AFTER_EPOF = 19,
	MTK_CCCI_FT_AP_CCMNI_MTU = 20,
	MTK_CCCI_FT_MISC_CUSTOMER_VAL = 21,
	MTK_CCCI_FT_FAST_HEADER = 22,
	MTK_CCCI_FT_MISC_C2K_MEID = 24,
	MTK_CCCI_FT_LWA_SMEM = 25,
	MTK_CCCI_FT_AUDIO_RAW_SMEM = 26,
	MTK_CCCI_FT_MULTI_MD_MPU = 27,
	MTK_CCCI_FT_CCISM_SMEM_EXP = 28,
	MTK_CCCI_FT_MD_PHY_CAPTURE = 29,
	MTK_CCCI_FT_MD_CONSYS_SMEM = 30,
	MTK_CCCI_FT_MD_USIP_SMEM = 31,
	MTK_CCCI_FT_MD_MTEE_SMEM_EN = 32,
	MTK_CCCI_FT_MD_POS_SMEM = 33,
	MTK_CCCI_FT_UDC_RAW_SMEM = 34,
	MTK_CCCI_FT_MD_WIFI_PROXY_SMEM = 35,
	MTK_CCCI_FT_NVRAM_CACHE_SMEM = 36,
	MTK_CCCI_FT_SECURITY_SMEM = 37,
	MTK_CCCI_FT_MD_MEM_AP_VIEW_INF = 38,
	MTK_CCCI_FT_AMMS_DRDI_COPY = 45,
	MTK_CCCI_FT_MD_DATA_SMEM_INF = 49,
	MTK_CCCI_FT_MAX = 50,
};

/* SMEM user IDs (mtk_ccci_common.h, verified in stock ccci_md_all.ko) */
enum mtk_ccci_smem_user_id {
	MTK_SMEM_USER_RAW_DBM = 0,
	MTK_SMEM_USER_CCB_DHL = 1,
	MTK_SMEM_USER_CCB_MD_MONITOR = 2,
	MTK_SMEM_USER_CCB_META = 3,
	MTK_SMEM_USER_RAW_CCB_CTRL = 4,
	MTK_SMEM_USER_RAW_DHL = 5,
	MTK_SMEM_USER_RAW_MDM = 6,
	MTK_SMEM_USER_RAW_NETD = 7,
	MTK_SMEM_USER_RAW_USB = 8,
	MTK_SMEM_USER_RAW_AUDIO = 9,
	MTK_SMEM_USER_RAW_DFD = 10,
	MTK_SMEM_USER_RAW_LWA = 11,
	MTK_SMEM_USER_RAW_MDCCCI_DBG = 12,
	MTK_SMEM_USER_RAW_MDSS_DBG = 13,
	MTK_SMEM_USER_RAW_RUNTIME_DATA = 14,
	MTK_SMEM_USER_RAW_FORCE_ASSERT = 15,
	MTK_SMEM_USER_CCISM_SCP = 16,
	MTK_SMEM_USER_RAW_MD2MD = 17,
	MTK_SMEM_USER_RAW_RESERVED = 18,
	MTK_SMEM_USER_CCISM_MCU = 19,
	MTK_SMEM_USER_CCISM_MCU_EXP = 20,
	MTK_SMEM_USER_SMART_LOGGING = 21,
	MTK_SMEM_USER_RAW_MD_CONSYS = 22,
	MTK_SMEM_USER_RAW_PHY_CAP = 23,
	MTK_SMEM_USER_RAW_USIP = 24,
	MTK_SMEM_USER_RESV_0 = 25,
	MTK_SMEM_USER_ALIGN_PADDING = 26,
	MTK_SMEM_USER_RAW_UDC_DATA = 27,
	MTK_SMEM_USER_RAW_UDC_DESCTAB = 28,
	MTK_SMEM_USER_RAW_AMMS_POS = 29,
	MTK_SMEM_USER_RAW_ALIGN_PADDING = 30,
	MTK_SMEM_USER_MD_WIFI_PROXY = 31,
	MTK_SMEM_USER_MD_NVRAM_CACHE = 32,
	MTK_SMEM_USER_LOW_POWER = 33,
	MTK_SMEM_USER_SECURITY_SMEM = 34,
	MTK_SMEM_USER_SAP_EX_DBG = 35,
	MTK_SMEM_USER_SAP_DFD_DBG = 36,
	MTK_SMEM_USER_32K_LOW_POWER = 37,
	MTK_SMEM_USER_USB_DATA = 38,
	MTK_SMEM_USER_MD_CDMR = 39,
	MTK_SMEM_USER_RESERVED = 40,
	MTK_SMEM_USER_MD_DRDI = 41,
	MTK_SMEM_USER_MD_DATA = 42,
	MTK_SMEM_USER_MAX = 43,
};

struct mtk_ccci_feat_cap {
	u8 support_mask;
	u8 version;
};

struct mtk_ccci_hs1_info {
	u32 data0;
	u16 channel;
	u16 seq_num;
	bool assert_bit;
	bool has_feature_query;
	struct mtk_ccci_feat_cap features[MTK_CCCI_FEATURE_COUNT];
};

struct mtk_ccci_smem_desc {
	u32 md_view_phy;
	u32 size;
};

struct mtk_ccci_hs2_cfg {
	u32 md_gen;
	u32 booting_start_id;
	u32 boot_attributes;
	u32 ccmni_mtu;
	u32 sbp_code;
	u32 wm_id;
	u32 random_seed;
	u64 unix_sec;
	u32 tz_min;
	u32 dst_time;
	u32 c2k_flags;
	u32 mtee_enabled;
	u32 sib_size;
	u32 md_img_md_phy;
	u32 md_img_size;

	/* AP-view & MD-view memory ranges for MD_MEM_AP_VIEW_INF and SRAM */
	u64 bank0_ap_phy;
	u32 bank0_size;
	u64 bank4_nc_ap_phy;
	u32 bank4_nc_md_phy;
	u32 bank4_nc_size;
	u64 bank4_c_ap_phy;
	u32 bank4_c_md_phy;
	u32 bank4_c_size;

	struct mtk_ccci_feat_cap ap_features[MTK_CCCI_FEATURE_COUNT];
	struct mtk_ccci_smem_desc smem[MTK_SMEM_USER_MAX];
};

struct mtk_ccci_hs2_result {
	u32 sram_len;
	u32 smem_len;
	bool multi_md_mpu_support;
	u64 announced_smem_mask;
	u8 feature_count;
};

struct mtk_ccci_hs3_info {
	u32 data0;
	u16 channel;
	u16 seq_num;
	bool assert_bit;
	u32 boot_ready_id;
};

enum mtk_ccci_ctrl_msg_kind {
	MTK_CCCI_CTRL_INVALID = 0,
	MTK_CCCI_CTRL_HS1,
	MTK_CCCI_CTRL_HS3_READY,
	MTK_CCCI_CTRL_MD_EX,
	MTK_CCCI_CTRL_MD_EX_REC_OK,
	MTK_CCCI_CTRL_MD_EX_PASS,
	MTK_CCCI_CTRL_DRV_VER_ERROR,
	MTK_CCCI_CTRL_UNKNOWN,
};

enum mtk_ccci_hs_state {
	MTK_CCCI_HS_GATED = 0,
	MTK_CCCI_HS_WAIT_HS1,
	MTK_CCCI_HS_WAIT_HS2_TX,
	MTK_CCCI_HS_WAIT_HS3,
	MTK_CCCI_HS_READY,
	MTK_CCCI_HS_EXCEPTION,
	MTK_CCCI_HS_STOPPING,
};

enum mtk_ccci_hs_event {
	MTK_CCCI_FSM_EV_START = 1,
	MTK_CCCI_FSM_EV_HS1,
	MTK_CCCI_FSM_EV_HS2_SENT,
	MTK_CCCI_FSM_EV_FS_IN,
	MTK_CCCI_FSM_EV_FS_OUT,
	MTK_CCCI_FSM_EV_HS3,
	MTK_CCCI_FSM_EV_MD_EX,
	MTK_CCCI_FSM_EV_MD_EX_REC_OK,
	MTK_CCCI_FSM_EV_MD_EX_PASS,
	MTK_CCCI_FSM_EV_WDT,
	MTK_CCCI_FSM_EV_STOP,
};

enum mtk_ccci_hs_fail_reason {
	MTK_CCCI_FAIL_NONE = 0,
	MTK_CCCI_FAIL_HS1_TIMEOUT,
	MTK_CCCI_FAIL_HS2_TIMEOUT,
	MTK_CCCI_FAIL_WDT,
	MTK_CCCI_FAIL_EE,
	MTK_CCCI_FAIL_EX_REC_OK_TIMEOUT,
	MTK_CCCI_FAIL_EX_PASS_TIMEOUT,
	MTK_CCCI_FAIL_INVALID_TRANSITION,
};

struct mtk_ccci_hs_fsm {
	enum mtk_ccci_hs_state state;
	enum mtk_ccci_hs_fail_reason fail_reason;
	u64 boot_deadline_ms;
	u64 ex_deadline_ms;
	u32 boot_timeout_ms;
	u32 ex_rec_ok_timeout_ms;
	u32 ex_pass_timeout_ms;
	bool fs_ongoing;
	bool hs1_seen;
	bool hs2_sent;
	bool hs3_seen;
	bool ex_rec_ok_seen;
	bool ex_pass_seen;
};

/*
 * Gen97 CCIF Q0..Q15 ring buffers in SMEM_USER_CCISM_MCU (0x13, total 0xb4400)
 * and SMEM_USER_CCISM_MCU_EXP (0x14, total 0x1e400).
 * Verified in MiCode beryl-u-oss eccci/hif/ccci_hif_ccif.h:18 (QUEUE_NUM=16),
 * ccci_hif_ccif.c:186-207 (rx/tx_queue_buffer_size_up_95 & exp), 1653-1820,
 * and eccci/hif/ccci_ringbuf.{c,h}: Q0 starts at byte offset 0 with
 * rx_size = 0x14000, tx_size = 0x20000, total Q0 span = 0x34028; Q0..Q15
 * span 0xb4280 (normal) and 0x1e280 (exception).
 */
#define MTK_CCIF_QUEUE_NUM		16U
#define MTK_CCIF_GEN97_Q0_RX_SIZE	0x14000U
#define MTK_CCIF_GEN97_Q0_TX_SIZE	0x20000U
#define MTK_CCCI_RINGBUF_CTL_LEN	40U
#define MTK_CCCI_RB_HDR_SIZE		8U
#define MTK_CCCI_RB_FTR_SIZE		8U
#define MTK_CCCI_RB_CTRL_STRUCT_SIZE	24U
#define MTK_CCCI_RB_HDR_MAGIC		0xEE0000EEU
#define MTK_CCCI_RB_FTR_MAGIC		0xFF0000FFU
#define MTK_CCCI_RB_PKT_HDR_MAGIC	0xAABBAABBU
#define MTK_CCCI_RB_PKT_FTR_MAGIC	0xCCDDEEFFU
#define MTK_CCCI_RB_PKT_HDR_LEN		8U
#define MTK_CCCI_RB_PKT_FTR_LEN		8U
#define MTK_CCCI_RB_PKT_MIN_LEN		16U
#define MTK_CCCI_RB_CURSOR_INIT		0xFFFFFFFFU
#define MTK_CCIF_GEN97_Q0_TOTAL_SIZE					\
	(MTK_CCCI_RINGBUF_CTL_LEN + MTK_CCIF_GEN97_Q0_RX_SIZE +		\
	 MTK_CCIF_GEN97_Q0_TX_SIZE)
#define MTK_CCIF_GEN97_SMEM_TOTAL_SIZE	0xB4280U
#define MTK_CCIF_GEN97_EXP_SMEM_TOTAL_SIZE 0x1E280U
#define MTK_CCCI_CTRL_BUF_SIZE		2064U

/*
 * CCB SMEM_USER_RAW_CCB_CTRL (0x04) descriptor array, matching GPL
 * eccci/port/port_smem.h:36-53 (struct buffer_header, 64 B/entry),
 * port_smem.c:29-123 (ccb_configs[], 20 entries), stock ccci_md_all.ko
 * (.data+0x1165c, ccb_configs_len=20), and /vendor/lib64/libccci_util.so
 * ccci_ccb_init_users() (0x8228..0x83dc, called by ccci_mdinit at 0x2ac60
 * before HS3 / READY).
 */
#define MTK_CCCI_CCB_CFG_COUNT		20U
#define MTK_CCCI_CCB_CTRL_HDR_SIZE	64U
#define MTK_CCCI_CCB_CTRL_USED_SIZE	\
	(MTK_CCCI_CCB_CFG_COUNT * MTK_CCCI_CCB_CTRL_HDR_SIZE)
#define MTK_CCCI_CCB_GUARD_INIT		0xEEFF0011U

/* Exception SMEM offsets & Gen97 ex_overview_t v5 (ccci_common_config.h, mdee_dumper_v5.h) */
#define MTK_CCCI_SMEM_OFF_SEQERR	0x34U
#define MTK_CCCI_EE_OFF_CCIF_SRAM	0x3B8U
#define MTK_CCCI_EE_SZ_CCIF_SRAM	72U
#define MTK_CCCI_EX_OVERVIEW_VER_MASK	0xFFFF0000U
#define MTK_CCCI_EX_OVERVIEW_VER_TAG	0xAB000000U
#define MTK_CCCI_EX_OVERVIEW_VER_V5	5U
#define MTK_CCCI_EX_CORE_TOTAL_NUM	12U
#define MTK_CCCI_EX_OVERVIEW_MIN_SZ	0x1B4U

struct mtk_ccci_ringbuf_info {
	u32 rx_read;
	u32 rx_write;
	u32 rx_len;
	u32 tx_read;
	u32 tx_write;
	u32 tx_len;
	u32 total_bytes;
};

struct mtk_ccci_ee_dbg_info {
	u32 mdccci_seqerr;
	u32 mdccci_nonzero_words;
	u32 mdccci_head[4];
	u32 mdss_nonzero_words;
	u32 mdss_head[4];
	bool has_ex_overview_v5;
	u32 overview_verno;
	u32 core_num;
	u16 ex_type;
	u8 maincontent_type;
	u8 elm_status;
	u8 system_info1;
	u8 system_info2;
	char core_name[12];
	u32 code1;
	u32 code2;
	u32 code3;
	u32 error_pc;
	u32 error_lr;
	u32 error_addr;
	u32 line_num;
	char offender[9];
	char file_name[64];
};

int mtk_ccci_parse_hs1(const void *buf, size_t len, struct mtk_ccci_hs1_info *out);
void mtk_ccci_hs2_cfg_init_gen97(struct mtk_ccci_hs2_cfg *cfg);
int mtk_ccci_build_hs2(const struct mtk_ccci_hs1_info *hs1,
		       const struct mtk_ccci_hs2_cfg *cfg,
		       void *sram_buf, size_t sram_cap,
		       void *smem_buf, size_t smem_cap,
		       struct mtk_ccci_hs2_result *res);
int mtk_ccci_ringbuf_create(void *buf, size_t buf_cap, u32 rx_size, u32 tx_size,
			    u32 *used_out);
int mtk_ccci_ccism_queue_geom_gen97(u32 qno, bool is_exp, u32 *off_out,
				    u32 *rx_sz_out, u32 *tx_sz_out);
u32 mtk_ccci_ccism_ringbuf_total_size_gen97(bool is_exp);
int mtk_ccci_ccism_ringbuf_init_gen97(void *smem_buf, size_t smem_cap,
				      bool is_exp, u32 *total_bytes_out);
int mtk_ccci_ccb_ctrl_init(void *ctrl_buf, size_t ctrl_cap, u32 *used_out);
int mtk_ccci_q0_ringbuf_inspect(const void *buf, size_t len,
				struct mtk_ccci_ringbuf_info *info);
int mtk_ccci_ringbuf_inspect_q(const void *buf, size_t len,
			       struct mtk_ccci_ringbuf_info *info);
int mtk_ccci_q0_ringbuf_dequeue_ro(const void *buf, size_t buf_len,
				   u32 *rx_cursor_io, void *pkt_out,
				   size_t pkt_cap, size_t *pkt_len_out);
int mtk_ccci_ringbuf_dequeue_rx(void *buf, size_t buf_len, void *pkt_out,
				size_t pkt_cap, size_t *pkt_len_out);
int mtk_ccci_ringbuf_enqueue_tx(void *buf, size_t buf_len, const void *pkt,
				size_t pkt_len);
int mtk_ccci_parse_ee_smem(const void *mdccci_dbg, size_t mdccci_len,
			   const void *mdss_dbg, size_t mdss_len,
			   struct mtk_ccci_ee_dbg_info *out);
int mtk_ccci_check_hs3(const void *buf, size_t len, struct mtk_ccci_hs3_info *out);
enum mtk_ccci_ctrl_msg_kind mtk_ccci_classify_ctrl_msg(const void *buf, size_t len);

/*
 * CCCI_RPC wire protocol constants and helpers (eccci/port/port_rpc.h:11-227,
 * eccci/port/port_rpc.c:49-349,1198-1315; Q1 mapped via port_cfg.c:416-420).
 */
#define MTK_CCCI_RPC_Q_IDX		1U
#define MTK_CCCI_FS_Q_IDX		4U
#define MTK_CCCI_RPC_API_RESP_ID	0xFFFF0000U
#define MTK_CCCI_RPC_REQ_BUF_NUM	2U
#define MTK_CCCI_RPC_MAX_ARG_NUM	6U
#define MTK_CCCI_RPC_MAX_BUF_SIZE	2048U
#define MTK_CCCI_RPC_HDR_SIZE		24U
#define MTK_CCCI_RPC_DTSI_IN_SIZE	66U
#define MTK_CCCI_RPC_DTSI_OUT_SIZE	68U
#define MTK_CCCI_RPC_DTSI_REQ_PROP	1U
#define MTK_CCCI_RPC_TRNG_MAGIC		0x74726e67U

#define MTK_CCCI_RPC_OP_GET_TDD_EINT_NUM	0x4001U
#define MTK_CCCI_RPC_OP_GET_GPIO_NUM		0x4002U
#define MTK_CCCI_RPC_OP_GET_ADC_NUM		0x4003U
#define MTK_CCCI_RPC_OP_GET_EMI_CLK_TYPE	0x4004U
#define MTK_CCCI_RPC_OP_GET_EINT_ATTR		0x4005U
#define MTK_CCCI_RPC_OP_GET_GPIO_VAL		0x4006U
#define MTK_CCCI_RPC_OP_GET_ADC_VAL		0x4007U
#define MTK_CCCI_RPC_OP_GET_RF_CLK_BUF		0x4008U
#define MTK_CCCI_RPC_OP_GET_GPIO_ADC		0x4009U
#define MTK_CCCI_RPC_OP_USIM2NFC		0x400AU
#define MTK_CCCI_RPC_OP_DSP_EMI_MPU		0x400BU
#define MTK_CCCI_RPC_OP_CCCI_LHIF_MAP		0x400DU
#define MTK_CCCI_RPC_OP_DTSI_QUERY		0x400EU
#define MTK_CCCI_RPC_OP_QUERY_AP_SYS_PROP	0x400FU
#define MTK_CCCI_RPC_OP_SAR_TABLE_IDX		0x4010U
#define MTK_CCCI_RPC_OP_EFUSE_BLOWING		0x4011U
#define MTK_CCCI_RPC_OP_TRNG			0x4012U
#define MTK_CCCI_RPC_OP_QUERY_CARD_TYPE		0x4013U
#define MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL		0x4014U
#define MTK_CCCI_RPC_OP_SAVE_MD_CAPID		0x4015U
#define MTK_CCCI_RPC_OP_IT			0x4321U

#define MTK_CCCI_RPC_FS_NO_ERROR		0
#define MTK_CCCI_RPC_FS_NO_OP			(-1)
#define MTK_CCCI_RPC_FS_PARAM_ERROR		(-2)
#define MTK_CCCI_RPC_FS_NO_FEATURE		(-3)
#define MTK_CCCI_RPC_FS_NO_MATCH		(-4)
#define MTK_CCCI_RPC_FS_FUNC_FAIL		(-5)
#define MTK_CCCI_RPC_FS_ERROR_RESERVED		(-6)
#define MTK_CCCI_RPC_FS_MEM_OVERFLOW		(-7)

#define MTK_CCCI_SIM_EINT_NUM			0U
#define MTK_CCCI_SIM_EINT_DEBOUNCE		1U
#define MTK_CCCI_SIM_EINT_POLA			2U
#define MTK_CCCI_SIM_EINT_SENS			3U
#define MTK_CCCI_SIM_EINT_SOCKE			4U
#define MTK_CCCI_SIM_EINT_DEDICATEDEN		5U
#define MTK_CCCI_SIM_EINT_SRCPIN		6U
#define MTK_CCCI_SIM_EINT_MAX			7U

#define MTK_CCCI_ERR_SIM_EINT_NULL_PTR		(-13)
#define MTK_CCCI_ERR_SIM_EINT_QUERY_TYPE	(-12)
#define MTK_CCCI_ERR_SIM_EINT_QUERY_STRING	(-11)

/*
 * MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL (0x4014) request/reply layout derived from
 * beryl-u-oss port_rpc.c:1320-1378,1461 and stock ccci_rpcd disassembly
 * (ccci_rpc_amms_drdi_ctl / amms_cmd_init_handler / amms_cmd_drdi_copy_handler).
 */
#define MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE		188U
#define MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE	8U
#define MTK_CCCI_RPC_AMMS_DRDI_MAX_SETS		15U
#define MTK_CCCI_RPC_AMMS_DRDI_SMEM_SIZE	(64U * 1024U)
#define MTK_CCCI_RPC_AMMS_DRDI_CMD_INIT		1U
#define MTK_CCCI_RPC_AMMS_DRDI_CMD_COPY		2U
#define MTK_CCCI_RPC_AMMS_DRDI_INIT_VER		3U
#define MTK_CCCI_RPC_AMMS_DRDI_COPY_LAST	1U
#define MTK_CCCI_RPC_AMMS_DRDI_STAT_OK		0x00U
#define MTK_CCCI_RPC_AMMS_DRDI_STAT_RANGE_ERR	0xFEU
#define MTK_CCCI_RPC_AMMS_DRDI_STAT_FAIL	0xFFU

struct mtk_ccci_amms_drdi_state {
	bool ready;
	u32 drdi_img_size;
	u32 smem_size;
	u32 total_sets;
	int copy_state;
};

struct mtk_ccci_amms_drdi_copy_ops {
	void *priv;
	int (*copy_slice)(void *priv, u32 src_off, u32 dst_off, u32 len);
};

struct mtk_ccci_rpc_arg {
	u32 len;
	const u8 *data;
};

struct mtk_ccci_rpc_req {
	u32 data0;
	u32 data1;
	u16 channel;
	u16 seq_num;
	bool assert_bit;
	u32 reserved;
	u32 op_id;
	u32 para_num;
	struct mtk_ccci_rpc_arg args[MTK_CCCI_RPC_MAX_ARG_NUM];
};

struct mtk_ccci_rpc_sim_eint_attr {
	bool has_irq;
	u32 irq_num;
	u32 irq_flags;
	bool has_debounce;
	u32 debounce_us;
	bool has_sockettype;
	u32 sockettype;
	bool has_dedicated;
	u32 dedicated;
	bool has_src_pin;
	u32 src_pin;
};

int mtk_ccci_rpc_parse_req(const void *buf, size_t len,
			   struct mtk_ccci_rpc_req *out);
int mtk_ccci_rpc_build_reply(const struct mtk_ccci_rpc_req *req,
			     u16 tx_seq, bool assert_bit,
			     const struct mtk_ccci_rpc_arg *out_args,
			     u32 out_para_num,
			     void *reply_buf, size_t reply_cap,
			     size_t *reply_len_out);
const char *mtk_ccci_rpc_map_gpio_name(const char *md_name, size_t len);
int mtk_ccci_rpc_eint_attr_val(const struct mtk_ccci_rpc_sim_eint_attr *attr,
			       u32 query_type, int *val_out);
int mtk_ccci_rpc_handle_amms_drdi(const u8 *req_buf, size_t req_len,
				  struct mtk_ccci_amms_drdi_state *state,
				  const struct mtk_ccci_amms_drdi_copy_ops *ops,
				  u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE],
				  s32 *ret_val_out);

/*
 * CCCI_FS wire protocol constants and helpers (Q4 mapped via
 * eccci/port/port_cfg.c:22,111,368 and eccci/inc/ccci_core.h:324-325;
 * opcodes, flags, error codes, and FS_STREAMBUFFER LV layout from GPL
 * drivers/misc/mediatek/eemcs/eemcs_fs_ut.c:55-290,315-319,561-585,826-947
 * and external/ccci_fsd/ccci_fsd.h:33-60,71-286,330-339, ccci_fsd.c:48-53).
 */
#define MTK_CCCI_FS_API_RESP_ID		0xFFFF0000U
#define MTK_CCCI_FS_REQ_SEND_AGAIN	0x80000000U
#define MTK_CCCI_FS_AP_CCCI_WAKEUP	0x40000000U
#define MTK_CCCI_FS_REQ_BUF_NUM		5U
#define MTK_CCCI_FS_MAX_ARG_NUM		6U
#define MTK_CCCI_FS_HDR_SIZE		24U
#define MTK_CCCI_FS_MAX_BUF_SIZE	4096U
#define MTK_CCCI_FS_MAX_PKT_SIZE	(3584U - 128U)
#define MTK_CCCI_FS_MAX_READ_CHUNK	3072U
#define MTK_CCCI_FS_MAX_DATA_CHUNK	16384U
#define MTK_CCCI_FS_MAX_FULL_BUF_SIZE	\
	(16U + 4U + 4U + 4U * 12U + MTK_CCCI_FS_MAX_DATA_CHUNK + 128U)
#define MTK_CCCI_FS_PATH_MAX		256U

#define MTK_CCCI_FS_OP_OPEN		0x1001U
#define MTK_CCCI_FS_OP_SEEK		0x1002U
#define MTK_CCCI_FS_OP_READ		0x1003U
#define MTK_CCCI_FS_OP_WRITE		0x1004U
#define MTK_CCCI_FS_OP_CLOSE		0x1005U
#define MTK_CCCI_FS_OP_CLOSEALL		0x1006U
#define MTK_CCCI_FS_OP_CREATEDIR	0x1007U
#define MTK_CCCI_FS_OP_REMOVEDIR	0x1008U
#define MTK_CCCI_FS_OP_GETFILESIZE	0x1009U
#define MTK_CCCI_FS_OP_GETFOLDERSIZE	0x100AU
#define MTK_CCCI_FS_OP_RENAME		0x100BU
#define MTK_CCCI_FS_OP_MOVE		0x100CU
#define MTK_CCCI_FS_OP_COUNT		0x100DU
#define MTK_CCCI_FS_OP_GETDISKINFO	0x100EU
#define MTK_CCCI_FS_OP_DELETE		0x100FU
#define MTK_CCCI_FS_OP_GETATTRIBUTES	0x1010U
#define MTK_CCCI_FS_OP_OPENHINT		0x1011U
#define MTK_CCCI_FS_OP_FINDFIRST	0x1012U
#define MTK_CCCI_FS_OP_FINDNEXT		0x1013U
#define MTK_CCCI_FS_OP_FINDCLOSE	0x1014U
#define MTK_CCCI_FS_OP_LOCKFAT		0x1015U
#define MTK_CCCI_FS_OP_UNLOCKALL	0x1016U
#define MTK_CCCI_FS_OP_SHUTDOWN		0x1017U
#define MTK_CCCI_FS_OP_XDELETE		0x1018U
#define MTK_CCCI_FS_OP_CLEARDISKFLAG	0x1019U
#define MTK_CCCI_FS_OP_GETDRIVE		0x101AU
#define MTK_CCCI_FS_OP_GETCLUSTERSIZE	0x101BU
#define MTK_CCCI_FS_OP_SETDISKFLAG	0x101CU
#define MTK_CCCI_FS_OP_OTP_WRITE	0x101DU
#define MTK_CCCI_FS_OP_OTP_READ		0x101EU
#define MTK_CCCI_FS_OP_OTP_QUERYLEN	0x101FU
#define MTK_CCCI_FS_OP_OTP_LOCK		0x1020U
#define MTK_CCCI_FS_OP_RESTORE		0x1021U
#define MTK_CCCI_FS_OP_CMPT_READ	0x1022U
#define MTK_CCCI_FS_OP_BIN_REGION_ACCESS 0x1023U
#define MTK_CCCI_FS_OP_CMPT_WRITE	0x1024U
#define MTK_CCCI_FS_OP_GETFILEDETAIL	0x1025U

#define MTK_CCCI_FS_READ_ONLY		0x00000100U
#define MTK_CCCI_FS_OPEN_SHARED		0x00000200U
#define MTK_CCCI_FS_OPEN_NO_DIR		0x00000400U
#define MTK_CCCI_FS_OPEN_DIR		0x00000800U
#define MTK_CCCI_FS_CREATE		0x00010000U
#define MTK_CCCI_FS_CREATE_ALWAYS	0x00020000U
#define MTK_CCCI_FS_COMMITTED		0x01000000U
#define MTK_CCCI_FS_NONBLOCK_MODE	0x10000000U
#define MTK_CCCI_FS_PROTECTION_MODE	0x20000000U

#define MTK_CCCI_FS_SEEK_SET		0U
#define MTK_CCCI_FS_SEEK_CUR		1U
#define MTK_CCCI_FS_SEEK_END		2U

/* FS_AttrReconv attribute bits (ccci_fsd.h:156-162, ccci_fsd.c:160-177) */
#define MTK_CCCI_FS_ATTR_READ_ONLY	0x01
#define MTK_CCCI_FS_ATTR_HIDDEN		0x02
#define MTK_CCCI_FS_ATTR_SYSTEM		0x04
#define MTK_CCCI_FS_ATTR_VOLUME		0x08
#define MTK_CCCI_FS_ATTR_DIR		0x10
#define MTK_CCCI_FS_ATTR_ARCHIVE	0x20

/* FS_GetDiskInfo flags & wire layout (ccci_fsd.h:179-182,387-407) */
#define MTK_CCCI_FS_DI_BASIC_INFO	0x00000001U
#define MTK_CCCI_FS_DI_FREE_SPACE	0x00000002U
#define MTK_CCCI_FS_DI_FAT_STATISTICS	0x00000004U
#define MTK_CCCI_FS_DISKINFO_LABEL_LEN	24U
#define MTK_CCCI_FS_DISKINFO_SIZE	84U
#define MTK_CCCI_FS_DISK_SECTOR_BYTES	512U
#define MTK_CCCI_FS_DISK_CLASS_CLUSTERS	256U

/* FS_FileDetail wire layout (ccci_fsd.h:285,409-414) */
#define MTK_CCCI_FS_FILE_DETAIL_SIZE	24U

#define MTK_CCCI_FS_NO_ERROR		0
#define MTK_CCCI_FS_ERROR_RESERVED	(-1)
#define MTK_CCCI_FS_PARAM_ERROR		(-2)
#define MTK_CCCI_FS_INVALID_FILENAME	(-3)
#define MTK_CCCI_FS_DRIVE_NOT_FOUND	(-4)
#define MTK_CCCI_FS_TOO_MANY_FILES	(-5)
#define MTK_CCCI_FS_NO_MORE_FILES	(-6)
#define MTK_CCCI_FS_FILE_NOT_FOUND	(-9)
#define MTK_CCCI_FS_INVALID_FILE_HANDLE	(-10)
#define MTK_CCCI_FS_UNSUPPORTED_FUNC	(-12)
#define MTK_CCCI_FS_INVALID_FILE_POS	(-15)
#define MTK_CCCI_FS_ACCESS_DENIED	(-16)
#define MTK_CCCI_FS_GENERAL_FAILURE	(-18)
#define MTK_CCCI_FS_PATH_NOT_FOUND	(-19)
#define MTK_CCCI_FS_DISK_FULL		(-22)
#define MTK_CCCI_FS_FILE_EXISTS		(-36)
#define MTK_CCCI_FS_PATH_OVER_LEN	(-49)
#define MTK_CCCI_FS_READ_ONLY_ERROR	(-45)

/* FS_DOSDirEntry & scratch RAM-only tree constants (ccci_fsd.h:234-239,366-385) */
#define MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE	52U
#define MTK_CCCI_FS_FIND_NOT_MATCH	0
#define MTK_CCCI_FS_FIND_LFN_MATCH	1
#define MTK_CCCI_FS_DRIVE_I_SYSTEM	0x00000004U
#define MTK_CCCI_FS_NO_ALT_DRIVE	0x00000001U
#define MTK_CCCI_FS_ONLY_ALT_SERIAL	0x00000002U
#define MTK_CCCI_FS_MOVE_COPY		0x00000001U
#define MTK_CCCI_FS_MOVE_KILL		0x00000002U
#define MTK_CCCI_FS_FILE_TYPE		0x00000004U
#define MTK_CCCI_FS_DIR_TYPE		0x00000008U
#define MTK_CCCI_FS_RECURSIVE_TYPE	0x00000010U
#define MTK_CCCI_FS_MOVE_OVERWRITE	0x00010000U

#define MTK_CCCI_FS_HANDLE_SCRATCH_BASE	256U

/*
 * Compact FS operation bitmasks & ILP32 wire layouts (ccci_fsd.h:417-451,
 * ccci_fsd.c:2905-3154,3727-3795; verified 40 B / 44 B in stock ARM32 ccci_fsd).
 */
#define MTK_CCCI_FS_CMPT_OPEN		(1U << 0)
#define MTK_CCCI_FS_CMPT_GETFILESIZE	(1U << 1)
#define MTK_CCCI_FS_CMPT_SEEK		(1U << 2)
#define MTK_CCCI_FS_CMPT_READ		(1U << 3)
#define MTK_CCCI_FS_CMPT_CLOSE		(1U << 4)
#define MTK_CCCI_FS_CMPT_WRITE		(1U << 5)
#define MTK_CCCI_FS_CMPT_MAX_OPID_NUM	6U
#define MTK_CCCI_FS_CMPT_PARA_SIZE	40U
#define MTK_CCCI_FS_CMPTW_PARA_SIZE	44U

struct mtk_ccci_fs_rx_slot {
	bool wait;
	u32 offset;
	u8 buf[MTK_CCCI_FS_MAX_FULL_BUF_SIZE];
};

struct mtk_ccci_fs_rx_slots {
	struct mtk_ccci_fs_rx_slot slots[MTK_CCCI_FS_REQ_BUF_NUM];
};
#define MTK_CCCI_SCRATCH_NAME_MAX	128U
#define MTK_CCCI_SCRATCH_MAX_NODES	256U
#define MTK_CCCI_SCRATCH_MAX_FILE_BYTES	(256U * 1024U)
#define MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES (4U * 1024U * 1024U)
#define MTK_CCCI_SCRATCH_BLK_SIZE	4096U
#define MTK_CCCI_SCRATCH_MAX_HANDLES	32U

struct mtk_ccci_fs_req {
	u32 data0;
	u32 data1;
	u16 channel;
	u16 seq_num;
	bool assert_bit;
	u32 reserved;
	u32 op_id;
	u32 argc;
	struct mtk_ccci_rpc_arg args[MTK_CCCI_FS_MAX_ARG_NUM];
};

enum mtk_ccci_fs_path_class {
	MTK_CCCI_FS_PATH_INVALID = 0,
	MTK_CCCI_FS_PATH_ALLOWED_RO,
	MTK_CCCI_FS_PATH_SENSITIVE,
	MTK_CCCI_FS_PATH_UNKNOWN_DRIVE,
	MTK_CCCI_FS_PATH_SCRATCH,
	MTK_CCCI_FS_PATH_REAL_RW,
};

enum mtk_ccci_fs_root_mode {
	MTK_CCCI_FS_ROOT_DENY = 0,
	MTK_CCCI_FS_ROOT_SCRATCH,
	MTK_CCCI_FS_ROOT_REAL,
};

struct mtk_ccci_fs_disk_facts {
	char drive_letter;
	bool write_protect;
	u32 block_size;
	u64 total_blocks;
	u64 free_blocks;
};

struct mtk_ccci_fs_file_detail {
	u64 mtime;
	u64 atime;
	u64 ctime;
};

struct mtk_ccci_scratch_mem_ops {
	void *(*zalloc)(void *priv, size_t size);
	void (*free_mem)(void *priv, void *ptr);
	void *priv;
};

struct mtk_ccci_scratch_teardown_stats {
	u32 closed_handles;
	u32 freed_files;
	u32 freed_dirs;
	u32 freed_nodes;
	size_t freed_bytes;
	u32 remaining_handles;
	u32 remaining_nodes;
	size_t remaining_bytes;
	s64 alloc_balance;
	bool clean;
};

struct mtk_ccci_scratch_fs;

int mtk_ccci_fs_parse_req(const void *buf, size_t len,
			  struct mtk_ccci_fs_req *out);
int mtk_ccci_fs_parse_req_full(const void *buf, size_t len,
			       struct mtk_ccci_fs_req *out);
int mtk_ccci_fs_rx_feed(struct mtk_ccci_fs_rx_slots *slots,
			const void *pkt, size_t pkt_len,
			const u8 **full_buf_out, size_t *full_len_out);
int mtk_ccci_fs_build_reply(const struct mtk_ccci_fs_req *req,
			    u16 tx_seq, bool assert_bit,
			    const struct mtk_ccci_rpc_arg *out_args,
			    u32 out_argc,
			    void *reply_buf, size_t reply_cap,
			    size_t *reply_len_out);
int mtk_ccci_fs_build_reply_full(const struct mtk_ccci_fs_req *req,
				 u16 tx_seq, bool assert_bit,
				 const struct mtk_ccci_rpc_arg *out_args,
				 u32 out_argc,
				 void *reply_buf, size_t reply_cap,
				 size_t *reply_len_out);
int mtk_ccci_fs_next_tx_frag(const void *full_buf, size_t full_len,
			     u32 *offset_io, u16 *tx_seq_io,
			     void *frag_buf, size_t frag_cap,
			     size_t *frag_len_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath(const u8 *utf16le, size_t byte_len,
			   char *host_path_out, size_t host_cap,
			   int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_ex(const u8 *utf16le, size_t byte_len,
			      char *host_path_out, size_t host_cap,
			      const char **class_label_out,
			      int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_mode(const u8 *utf16le, size_t byte_len,
				bool allow_scratch, bool allow_root_only,
				char *drive_letter_out,
				char *host_path_out, size_t host_cap,
				const char **class_label_out,
				int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_wpath_root_mode(const u8 *utf16le, size_t byte_len,
				     enum mtk_ccci_fs_root_mode mode,
				     bool allow_root_only,
				     char *drive_letter_out,
				     char *host_path_out, size_t host_cap,
				     const char **class_label_out,
				     int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name(const u8 *raw, size_t byte_len,
			       char *drive_letter_out,
			       const char **host_root_out,
			       int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_ex(const u8 *raw, size_t byte_len,
				  char *drive_letter_out,
				  const char **host_root_out,
				  const char **class_label_out,
				  int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_mode(const u8 *raw, size_t byte_len,
				    bool allow_scratch,
				    char *drive_letter_out,
				    const char **host_root_out,
				    const char **class_label_out,
				    int *fs_err_out);
enum mtk_ccci_fs_path_class
mtk_ccci_fs_classify_disk_name_root_mode(const u8 *raw, size_t byte_len,
					 enum mtk_ccci_fs_root_mode mode,
					 char *drive_letter_out,
					 const char **host_root_out,
					 const char **class_label_out,
					 int *fs_err_out);
int mtk_ccci_fs_attr_from_mode(u32 mode);
int mtk_ccci_fs_encode_disk_info(const struct mtk_ccci_fs_disk_facts *facts,
				 void *out_buf, size_t out_cap);
int mtk_ccci_fs_encode_file_detail(
	const struct mtk_ccci_fs_file_detail *detail,
	void *out_buf, size_t out_cap);
bool mtk_ccci_fs_pat_match(const char *pat, const char *str);
void mtk_ccci_fs_encode_dos_entry_raw(u32 mode, u64 size, u8 lfn_match,
				      u8 *out_buf, size_t out_cap);
void mtk_ccci_fs_encode_wname(const char *name, u32 max_chars,
			      u8 *wname_out, size_t wname_cap,
			      size_t *wname_bytes_out, u8 *lfn_match_out);
const char *mtk_ccci_real_drive_label(char drv);

struct mtk_ccci_scratch_fs *
mtk_ccci_scratch_fs_create(const struct mtk_ccci_scratch_mem_ops *mem_ops);
int mtk_ccci_scratch_fs_destroy(struct mtk_ccci_scratch_fs *sfs,
				struct mtk_ccci_scratch_teardown_stats *stats_out);
int mtk_ccci_scratch_fs_stats(const struct mtk_ccci_scratch_fs *sfs,
			      u32 *files_out, u32 *dirs_out,
			      size_t *bytes_out, u32 *handles_out);
const char *mtk_ccci_scratch_drive_label(char drv);
const char *mtk_ccci_scratch_handle_class(const struct mtk_ccci_scratch_fs *sfs,
					  u32 handle);
int mtk_ccci_scratch_open(struct mtk_ccci_scratch_fs *sfs, char drv,
			  const char *rel_path, u32 flags, s32 *handle_out);
int mtk_ccci_scratch_get_size(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			      u32 *size_out);
int mtk_ccci_scratch_seek(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			  s32 offset, u32 whence, s32 *pos_out);
int mtk_ccci_scratch_read(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			  u8 *buf, u32 num_bytes, u32 *read_bytes_out);
int mtk_ccci_scratch_write(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			   const u8 *buf, u32 num_bytes, u32 *written_out);
int mtk_ccci_scratch_close(struct mtk_ccci_scratch_fs *sfs, u32 handle);
int mtk_ccci_scratch_close_all(struct mtk_ccci_scratch_fs *sfs);
int mtk_ccci_scratch_mkdir(struct mtk_ccci_scratch_fs *sfs, char drv,
			   const char *rel_path);
int mtk_ccci_scratch_rmdir(struct mtk_ccci_scratch_fs *sfs, char drv,
			   const char *rel_path);
int mtk_ccci_scratch_unlink(struct mtk_ccci_scratch_fs *sfs, char drv,
			    const char *rel_path);
int mtk_ccci_scratch_xdelete(struct mtk_ccci_scratch_fs *sfs, char drv,
			     const char *rel_path, u32 flags);
int mtk_ccci_scratch_rename(struct mtk_ccci_scratch_fs *sfs, char src_drv,
			    const char *src_rel, char dst_drv,
			    const char *dst_rel);
int mtk_ccci_scratch_move(struct mtk_ccci_scratch_fs *sfs, char src_drv,
			  const char *src_rel, char dst_drv,
			  const char *dst_rel, u32 flags);
int mtk_ccci_scratch_get_attr(struct mtk_ccci_scratch_fs *sfs, char drv,
			      const char *rel_path);
int mtk_ccci_scratch_get_file_detail(
	struct mtk_ccci_scratch_fs *sfs, char drv, const char *rel_path,
	struct mtk_ccci_fs_file_detail *detail_out);
int mtk_ccci_scratch_get_disk_info(struct mtk_ccci_scratch_fs *sfs, char drv,
				   struct mtk_ccci_fs_disk_facts *facts_out);
int mtk_ccci_scratch_find_first(struct mtk_ccci_scratch_fs *sfs, char drv,
				const char *rel_pattern, u8 attr, u8 attr_mask,
				u32 max_chars, u8 *dos_entry_out,
				size_t dos_entry_cap, u8 *wname_out,
				size_t wname_cap, size_t *wname_bytes_out,
				s32 *handle_out);
int mtk_ccci_scratch_find_next(struct mtk_ccci_scratch_fs *sfs, u32 handle,
			       u32 max_chars, u8 *dos_entry_out,
			       size_t dos_entry_cap, u8 *wname_out,
			       size_t wname_cap, size_t *wname_bytes_out);
int mtk_ccci_scratch_find_close(struct mtk_ccci_scratch_fs *sfs, u32 handle);

void mtk_ccci_hs_fsm_init(struct mtk_ccci_hs_fsm *fsm);
int mtk_ccci_hs_fsm_step(struct mtk_ccci_hs_fsm *fsm,
			 enum mtk_ccci_hs_event ev, u64 now_ms);
int mtk_ccci_hs_fsm_tick(struct mtk_ccci_hs_fsm *fsm, u64 now_ms);

/*
 * Gen97 CCIF Q5 WWAN control/data port bindings (beryl-u-oss
 * eccci/port/port_cfg.c:23,365-367,484-487; eccci/port/port_char.c:25,180-205).
 */
#define MTK_CCCI_Q5_IDX			5U
#define MTK_CCCI_Q5_MAX_PKT_SIZE	(MTK_CCCI_HDR_SIZE + MTK_CCCI_DEFAULT_NET_MTU)
#define MTK_CCCI_CHAR_MAX_QUEUE_LEN	32U

enum mtk_ccci_q5_port_id {
	MTK_CCCI_Q5_PORT_AT = 0,
	MTK_CCCI_Q5_PORT_MIPC0 = 1,
	MTK_CCCI_Q5_PORT_COUNT,
};

struct mtk_ccci_q5_port_cfg {
	enum mtk_ccci_q5_port_id id;
	u16 tx_ch;
	u16 rx_ch;
	u8 q_idx;
	bool allow_rx_when_closed;
	const char *stock_name;
};

const struct mtk_ccci_q5_port_cfg *mtk_ccci_q5_port_cfgs(size_t *count_out);
const struct mtk_ccci_q5_port_cfg *mtk_ccci_q5_port_by_rx_ch(u16 rx_ch);
int mtk_ccci_build_port_tx_pkt(u16 tx_ch, u16 tx_seq, bool assert_bit,
			       const void *payload, size_t payload_len,
			       void *pkt_out, size_t pkt_cap,
			       size_t *pkt_len_out);
int mtk_ccci_parse_port_rx_pkt(const void *pkt, size_t pkt_len,
			       u16 *rx_ch_out, u16 *rx_seq_out,
			       bool *assert_out, const u8 **payload_out,
			       size_t *payload_len_out);

#endif /* __MTK_CCCI_HS_H__ */
