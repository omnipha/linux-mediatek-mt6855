// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MT6855 MD1 modem power, clock/CCIF reset, and BL31 boot-slave release
 * bring-up driver (#94).
 *
 * Executes only the sequence missing after stock LK app_load_modem() handoff
 * (without reloading md1img, touching Bank0/1/4 remaps, or modifying EMI-MPU),
 * claims AP_CCIF0 IRQs before release, and verifies MD1 boot status + CCIF HS1.
 */

#include <linux/arm-smccc.h>
#include <linux/atomic.h>
#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/interrupt.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/random.h>
#include <linux/regulator/consumer.h>
#include <linux/sizes.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/statfs.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/workqueue.h>
#include <linux/wwan.h>

#include "mtk-ccci-hs.h"
#include "mtk-dpmaif-plat.h"
#include "mtk-dpmaif-net.h"
#include "mtk-dpmaif-data.h"

#define DRV_NAME			"mtk-md1-boot"

/*
 * Guarded after the interrupted 2026-12-17 #94 run, which ended in an
 * unexpected reboot at 16:55:49 (cause unproven). Probe refuses any register,
 * SMC, clock, regulator, or power operation unless explicitly opted in.
 */
static bool allow_md1_release;
module_param(allow_md1_release, bool, 0444);
MODULE_PARM_DESC(allow_md1_release,
		 "Allow MD1 power/clock/CCIF-reset/BL31-release sequence in probe (default 0: disabled)");

static bool allow_dpmaif_probe;
module_param(allow_dpmaif_probe, bool, 0444);
MODULE_PARM_DESC(allow_dpmaif_probe,
		 "Allow bounded DPMAIF v3 pre-release HW/ring/IRQ setup and post-HS3 WWAN netdev/data start (default 0: disabled)");

/*
 * Option (a) inert RAM-only scratch tree for sensitive modem FS roots
 * (Z:/X:/Y:/V:/U:/S:). Default 0 preserves strict denial (-16) for all
 * sensitive roots. When explicitly enabled with allow_md1_release=1, creates
 * one volatile kernfs-style in-memory RAM tree at load and discards it at
 * unload without touching any block device, mount, or partition.
 */
static bool fs_scratch_roots;
module_param(fs_scratch_roots, bool, 0444);
MODULE_PARM_DESC(fs_scratch_roots,
		 "Serve sensitive modem FS roots (Z:/X:/Y:/V:/U:/S:) from a fresh volatile RAM-only scratch tree (default 0: deny all)");

/*
 * Option (b) confined real-root serving for backed-up partitions
 * (Z:/nvdata, X:/protect_f, Y:/protect_s, V:/nvdata/md_cmn) mounted RW only
 * for the live cycle. Default 0 preserves strict denial (-16).
 */
static bool fs_real_roots;
module_param(fs_real_roots, bool, 0444);
MODULE_PARM_DESC(fs_real_roots,
		 "Serve real modem FS roots (Z:/nvdata, X:/protect_f, Y:/protect_s) read-write when mounted (default 0: deny all)");

/* Expected MT6855 / Gen97 DT identity and LK tag format */
#define MT6855_MD_GEN_97		0x1899
#define LK_TAG_VERSION_V3		3
#define LK_TAG_MAX_NUM			64
#define LK_TAG_NAME_LEN			64
#define LK_SMEM_USER_CCISM_RAW		0x0d
#define MD_BANK4_NC_BASE		0x40000000U

/* BL31 CCCI SiP SMC IDs (verified in stock BL31 tee_a.img) */
#define MTK_SIP_KERNEL_CCCI_CONTROL	0xc2000505U
#define CCCI_SMC_OP_MD1_CTRL		6U
#define CCCI_SMC_OP_FLIGHT_MODE		7U
#define CCCI_SUB_LET_MD_GO		0U
#define CCCI_SUB_GET_BROM_RAW		2U
#define CCCI_SUB_WAIT_BROM_PASS		3U
#define CCCI_SUB_GET_BOOT_STATUS	4U

#define MD_BOOT_STATUS_EXP_GEN93	0x54430007U
#define MD_BOOT_STATUS_EXP_GEN97	0x5443000cU
#define MD_BOOT_STATUS_EXP_GEN98P	0x5443000fU
#define MD_BOOT_STATUS_EXP_GEN99	0x54430012U
#define MD_BOOT_STATUS_S1_MIN		0x53310000U
#define MD_BOOT_STATUS_S1_MAX		0x533100ffU

/* TOPCKGEN (0x10000000) */
#define TOPCKGEN_CLK_MODE		0x000
#define TOPCKGEN_MD_CLK_MASK		GENMASK(9, 8)

/* INFRACFG_AO (0x10001000) */
#define IFRAO_CG1_CLR			0x08c
#define IFRAO_CG1_STA			0x094
#define IFRAO_CG3_CLR			0x0c4
#define IFRAO_CG3_STA			0x0c8
/* Bits matching clk-mt8192 / MT6855 clk-dbg-mt6855 order */
#define IFRAO_CG1_CCIF_MASK		(BIT(12) | BIT(13) | BIT(23) | BIT(26))
#define IFRAO_CG3_CCIF_MASK		(BIT(10) | BIT(29))
/* MT6855_POWER_DOMAIN_MD bus_prot_mask bp_table: INFRASYS1_MD (0), EMISYS0_MD (1) */
#define IFRAO_TOPAXI_PROT_SET2		0xc54
#define IFRAO_TOPAXI_PROT_CLR2		0xc58
#define IFRAO_TOPAXI_PROT_STA2		0xc5c
#define IFRAO_MD1_BUS_PROT_BIT		BIT(9)
#define IFRAO_TOPAXI_PROT_SET3		0xc64
#define IFRAO_TOPAXI_PROT_CLR3		0xc68
#define IFRAO_TOPAXI_PROT_STA3		0xc6c
#define IFRAO_MD1_EMI_PROT_BITS		(BIT(16) | BIT(17))

/* INFRACFG (0x1020e000) */
#define INFRACFG_CCIF_RST_SET		0xf50
#define INFRACFG_CCIF_RST_CLR		0xf54
#define INFRACFG_CCIF0_RST_BIT		BIT(26)

/* SCPSYS / md_power_o1 (0x1c001000) */
#define SPM_POWERON_CONFIG_EN		0x000
#define SPM_PROJECT_CODE		0x0b160001U
#define SPM_SRCLKEN_O1_CON		0x008
#define SPM_MD1_PWR_CON			0xe00
#define SPM_MD1_SRAM_ISO		0xf2c
#define SPM_PWR_STATUS			0xf34
#define SPM_MD1_PWR_RST_B		BIT(0)
#define SPM_MD1_PWR_ON			BIT(2)
#define SPM_MD1_PWR_ACK			BIT(30)
#define SPM_PWR_STA_MD1_BIT		BIT(0)

/*
 * Stock ccci_md_all.ko md_cd_power_on() target voltages for Gen97 MD1 boot
 * (md_reg_table: md_vmodem=825000 uV, md_vsram=825000 uV). MD1 firmware DVFS
 * lowers md_vmodem (mt6363_vbuck6) down to 575000 uV while running, so cold
 * re-entry on the same AP boot must restore 825000 uV before MTCMOS ON.
 */
#define MD1_BOOT_VMODEM_UV		825000
#define MD1_BOOT_VSRAM_UV		825000

/* Gen97 AP_CCIF0 (0x10209000) / MD_CCIF0 (0x1020a000) */
#define CCIF_CON			0x000
#define CCIF_BUSY			0x004
#define CCIF_START			0x008
#define CCIF_TCHNUM			0x00c
#define CCIF_RCHNUM			0x010
#define CCIF_ACK			0x014
#define CCIF_IRQ0_MASK			0x020
#define CCIF_IRQ1_MASK			0x024
#define CCIF_SRAM_BASE			0x100
#define CCIF_SRAM_SIZE_DEF		0x200
#define CCIF_SRAM_NBRT_OFF		0x1f4
#define CCIF_SRAM_SMEM_ADDR_OFF		0x1f8
#define CCIF_SRAM_SMEM_SIZE_OFF		0x1fc
#define CCIF_NBRT_MAGIC			0x7274626eU /* "nbrt" */
#define CCIF_HS1_CH_BIT			BIT(15)
#define CCIF_EX_CH_MASK			(BIT(16) | BIT(21))
#define CCIF_HS1_RESERVED		0x5555ffffU
#define CCIF_HS1_MAX_WORDS		(MTK_CCCI_HS1_FULL_SIZE / 4U)
#define CCIF_HS1_LOG_WORDS		16U

/* BEGIN_HOST_TESTABLE_HS_INTEGRATION */
#define MD1_LK_TAG_HDR_BYTES		76U
#define MD1_LK_SMEM_ENTRY_BYTES		40U
#define MD1_LK_CSMEM_ITEM_BYTES		24U
#define MD1_LK_MODEM_INFO_BYTES		24U
#define MD1_LK_CHK_HDR_MIN_BYTES	184U
#define MD1_LK_TAG_MAX_BYTES		(1024U * 1024U)
#define MD1_LK_TAG_MAX_ENTRIES		64U
#define MD1_LK_TAG_NAME_MAX		64U
#define MD1_LK_SMEM_USER_CCISM_RAW	0x0dU
#define MD1_CCB_CACHE_MIN_SIZE		0x200000U
/*
 * Sequential 4 KiB-aligned CCB slice sizes matching GPL port_smem.c:29-123,
 * collect_ccb_info() (:135-209), and stock ccci_md_all.ko ccb_configs
 * (.data+0x1165c, len=20) / port_smem_init (0x20a74..0x20f44).
 */
#define MD1_CCB_DHL_SIZE		0x72000U
#define MD1_CCB_MD_MONITOR_SIZE		0x8000U
#define MD1_CCB_META_SIZE		0x104000U
#define MD1_CCB_SPLIT_TOTAL_SIZE	(MD1_CCB_DHL_SIZE + \
					 MD1_CCB_MD_MONITOR_SIZE + \
					 MD1_CCB_META_SIZE)
#define MD1_ATAG_BOOT_MAGIC		0x41000802U
#define MD1_BOOTING_NORMAL_BOOT_ID	0U
#define MD1_BOOTING_META_BOOT_ID	1U
#define MD1_BOOTING_FACTORY_BOOT_ID	4U
#define MD1_BOOT_ATTR_PHONE		(1U << 1)
#define MD1_HS_MAX_CTRL_MSGS		4096U
#define MD1_RPC_MAX_POLL_PKTS		32U
#define MD1_FS_MAX_POLL_PKTS		16U
#define MD1_FS_MAX_DENIED_PKTS		64U
#define MD1_FS_MAX_HANDLES		64U
#define MD1_RPC_TRNG_SMC_ID		0xc200026aU
#define MD1_Q5_RX_BUDGET		64U
#define MD1_Q5_TX_RETRY_MAX		500U
#define MD1_Q5_CH_SEEN_MAX		4U

#define MTK_CCCI_IOC_MAGIC		'C'
#define MTK_CCCI_IOC_GET_MD_STATE	_IOR(MTK_CCCI_IOC_MAGIC, 1, unsigned int)
#define MTK_CCCI_IOC_GET_RAW_AUD_SIZE	_IOR(MTK_CCCI_IOC_MAGIC, 2, unsigned int)
#define MTK_CCCI_AUD_MAX_PKT		3456U
#define MTK_CCCI_AUD_RING_SLOTS		64U
#define MTK_CCCI_AUD_SHM_MIN_SIZE	0xd000U

struct mtk_ccci_aud_pkt {
	u32 len;
	u8 data[MTK_CCCI_AUD_MAX_PKT];
};

struct mtk_md1_smem_entry_info {
	u64 ap_phy;
	u32 md_view_phy;
	u32 size;
	bool valid;
};

enum mtk_md1_smem_clear_action {
	MTK_MD1_SMEM_SKIP_INVALID = 0,
	MTK_MD1_SMEM_SKIP_NCLR_FIRST,
	MTK_MD1_SMEM_SKIP_MD3_RELATED,
	MTK_MD1_SMEM_SKIP_UNKNOWN_USER,
	MTK_MD1_SMEM_CLEAR,
};

struct mtk_md1_smem_clear_item {
	u64 ap_phy;
	u32 size;
	u32 uid;
	bool is_cacheable;
};

struct mtk_md1_smem_clear_plan {
	struct mtk_md1_smem_clear_item items[MTK_SMEM_USER_MAX * 2U];
	u32 count;
	u32 nc_clear_cnt;
	u32 c_clear_cnt;
	u32 nclr_first_skip_cnt;
	u64 total_clear_bytes;
};

struct mtk_md1_lk_layout {
	struct mtk_md1_smem_entry_info nc_smem[MTK_SMEM_USER_MAX];
	struct mtk_md1_smem_entry_info c_smem[MTK_SMEM_USER_MAX];
	u64 nc_ap_base;
	u32 nc_md_base;
	u32 nc_total_size;
	bool has_nc_layout;

	bool has_md_bank0_base;
	u64 md_bank0_base;
	bool has_c_cache_offset;
	u32 c_cache_offset;
	bool has_c_layout;
	bool has_bank4_c;
	u64 bank4_c_ap_phy;
	u32 bank4_c_md_phy;
	u32 bank4_c_size;

	bool has_md_chk;
	u32 md_image_type;
	u32 md_img_capability;

	/* Runtime/SMEM fields left false unless explicitly derived/cited */
	bool has_booting_start_id;
	u32 booting_start_id;
	u32 boot_attributes;
	bool has_sbp_code;
	u32 sbp_code;
	u32 wm_id;
	bool has_sib_tag;
	bool has_sib_size;
	u32 sib_size;
	bool has_phy_cap_tag;
	u32 phy_cap_size;
	bool has_md_img_info;
	u32 md_img_md_phy;
	u32 md_img_size;
	bool has_bank0_size;
	u32 bank0_size;
	bool has_c2k_flags;
	u32 c2k_flags;
	bool has_mtee_enabled;
	u32 mtee_enabled;
	bool has_unix_time;
	u64 unix_sec;
	u32 tz_min;
	u32 dst_time;
	bool has_random_seed;
	u32 random_seed;
};

struct mtk_md1_hs2_unknowns {
	bool missing_hs1_feature_query;
	bool missing_runtime_smem_0e;
	bool missing_nc_span;
	bool ccism_q0_ring_unknown;
	u64 missing_feature_mask;
	u64 missing_smem_user_mask;
	bool missing_booting_start_id;
	bool missing_sbp_code;
	bool missing_sib_size;
	bool missing_md_img_info;
	bool missing_bank0_size;
	bool missing_c_smem_range;
	bool missing_c2k_flags;
	bool missing_mtee_enabled;
};

#define MTK_MD1_MAX_UNHANDLED_RPC_OPS	16U

struct mtk_md1_hs_ctx {
	struct mtk_ccci_hs_fsm fsm;
	struct mtk_ccci_hs1_info hs1;
	struct mtk_ccci_hs2_cfg hs2_cfg;
	struct mtk_ccci_hs2_result hs2_res;
	struct mtk_ccci_hs3_info hs3;
	struct mtk_md1_hs2_unknowns unknowns;
	enum mtk_ccci_ctrl_msg_kind last_ctrl_kind;
	u8 hs1_buf[MTK_CCCI_HS1_FULL_SIZE];
	size_t hs1_len;
	u8 hs2_sram_pkt[MTK_CCCI_HS2_V2_PKT_SIZE];
	u8 hs2_smem_buf[MTK_CCCI_SMEM_RUNTIME_AP_SIZE];
	u8 ctrl_buf[MTK_CCCI_CTRL_BUF_SIZE];
	bool hs1_parsed;
	bool hs2_built;
	bool hs2_sent;
	bool hs3_verified;
	u32 rpc_handled_cnt;
	u32 last_rpc_op;
	u32 rpc_unhandled_ops[MTK_MD1_MAX_UNHANDLED_RPC_OPS];
	u32 rpc_unhandled_op_cnt;
	bool fs_req_observed;
	bool rpc_unhandled;
	u32 fs_handled_cnt;
	u32 fs_denied_cnt;
	u32 last_fs_op;
	int last_fs_status;
	bool fs_unhandled;
	bool fs_policy_stopped;
};

struct mtk_md1_fs_env {
	void *priv;
	struct mtk_ccci_scratch_fs *scratch;
	bool allow_real_roots;
	int (*open_ro)(void *priv, const char *host_path, u32 flags,
		       s32 *handle_out);
	int (*open_file)(void *priv, char drv_letter, const char *host_path,
			 u32 flags, bool writable_root,
			 const char *class_label, s32 *handle_out);
	const char *(*handle_class)(void *priv, u32 handle);
	int (*get_size)(void *priv, u32 handle, u32 *size_out);
	int (*seek)(void *priv, u32 handle, s32 offset, u32 whence,
		    s32 *pos_out);
	int (*read)(void *priv, u32 handle, u8 *buf, u32 num_bytes,
		    u32 *read_bytes_out);
	int (*write)(void *priv, u32 handle, const u8 *buf, u32 num_bytes,
		     u32 *written_out);
	int (*close)(void *priv, u32 handle);
	int (*close_all)(void *priv);
	int (*get_attributes)(void *priv, const char *host_path);
	int (*get_file_detail)(void *priv, const char *host_path,
			       struct mtk_ccci_fs_file_detail *detail_out);
	int (*get_disk_info)(void *priv, const char *host_root,
			     char drive_letter, u32 flags,
			     struct mtk_ccci_fs_disk_facts *facts_out);
	int (*get_cluster_size)(void *priv, char drv_letter,
				const char *host_root);
	int (*mkdir)(void *priv, char drv_letter, const char *host_path);
	int (*rmdir)(void *priv, char drv_letter, const char *host_path);
	int (*unlink)(void *priv, char drv_letter, const char *host_path);
	int (*xdelete)(void *priv, char drv_letter, const char *host_path,
		       u32 flags);
	int (*rename)(void *priv, char src_drv, const char *src_path,
		      char dst_drv, const char *dst_path);
	int (*move)(void *priv, char src_drv, const char *src_path,
		    char dst_drv, const char *dst_path, u32 flags);
	int (*find_first)(void *priv, char drv_letter, const char *host_pattern,
			  u8 attr, u8 attr_mask, u32 max_chars,
			  u8 *dos_entry_out, size_t dos_entry_cap,
			  u8 *wname_out, size_t wname_cap,
			  size_t *wname_bytes_out, const char *class_label,
			  s32 *handle_out);
	int (*find_next)(void *priv, u32 handle, u32 max_chars,
			 u8 *dos_entry_out, size_t dos_entry_cap,
			 u8 *wname_out, size_t wname_cap,
			 size_t *wname_bytes_out);
	int (*find_close)(void *priv, u32 handle);
	int (*restore_file)(void *priv, char drv_letter,
			    const char *host_path);
};

struct mtk_md1_rpc_env {
	void *priv;
	int (*lookup_gpio_num)(void *priv, const char *name, size_t len,
			       u32 *md_val);
	int (*get_gpio_val)(void *priv, u32 gpio_num, int *val_out);
	int (*lookup_eint_attr)(void *priv, const char *name, size_t len,
				u32 type, int *val_out);
	int (*query_dtsi_u32)(void *priv, const char *name, u32 *val_out);
	int (*get_trng_u32)(void *priv, u32 *rnd_out);
	int (*handle_amms_drdi)(void *priv, const u8 *req_buf, size_t req_len,
				u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE],
				s32 *ret_val_out);
};

struct mtk_md1_ccif_ops {
	void *priv;
	u32 boot_timeout_ms;
	u64 (*now_ms)(void *priv);
	int (*init_ccism)(void *priv, const struct mtk_md1_lk_layout *layout);
	int (*wait_hs1)(void *priv, void *buf, size_t cap, size_t *out_len,
			u32 timeout_ms);
	int (*send_hs2)(void *priv, const struct mtk_md1_lk_layout *layout,
			const void *sram_pkt, size_t sram_len,
			const void *smem_tlv, size_t smem_len);
	int (*poll_rpc)(void *priv, u32 *handled_out, bool *fs_seen_out,
			u32 *unhandled_op_out);
	int (*poll_fs)(void *priv, u32 *handled_out, bool *policy_stop_out);
	int (*wait_ctrl_msg)(void *priv, void *buf, size_t cap, size_t *out_len,
			     u32 timeout_ms);
};

enum mtk_md1_q4_fs_err_stage {
	MTK_MD1_Q4_ERR_NONE = 0,
	MTK_MD1_Q4_ERR_DEQUEUE,
	MTK_MD1_Q4_ERR_REASSEMBLE,
	MTK_MD1_Q4_ERR_PARSE,
	MTK_MD1_Q4_ERR_DISPATCH,
	MTK_MD1_Q4_ERR_TX_FRAG,
	MTK_MD1_Q4_ERR_TX_ENQUEUE,
	MTK_MD1_Q4_ERR_CCIF_SEND,
};

struct mtk_md1_q4_fs_io {
	void *priv;
	void *q4_rb;
	u32 q4_span;
	const struct mtk_md1_fs_env *fs_env;
	struct mtk_ccci_fs_rx_slots *rx_slots;
	u8 *rx_pkt_buf;
	size_t rx_pkt_cap;
	u8 *read_buf;
	size_t read_cap;
	u8 *reply_buf;
	size_t reply_cap;
	u8 *tx_frag_buf;
	size_t tx_frag_cap;
	u16 *tx_seq_io;
	bool assert_bit;
	u32 *handled_cnt_io;
	u32 *denied_cnt_io;
	u32 max_poll_pkts;
	u32 max_denied_pkts;
	int (*send_q4)(void *priv);
	void (*on_fs_done)(void *priv, u32 handled_idx, size_t full_len,
			   const struct mtk_ccci_fs_req *req, int fs_status,
			   size_t reply_len, const char *path_class,
			   bool denied, u32 tx_frags, u16 first_tx_seq,
			   u16 last_tx_seq);
	bool fs_observed;
	u32 last_fs_op;
	int last_fs_status;
	enum mtk_md1_q4_fs_err_stage err_stage;
	size_t err_len;
};

enum mtk_md1_q5_err_stage {
	MTK_MD1_Q5_ERR_NONE = 0,
	MTK_MD1_Q5_ERR_DEQUEUE,
	MTK_MD1_Q5_ERR_PARSE,
	MTK_MD1_Q5_ERR_BUILD_TX,
	MTK_MD1_Q5_ERR_TX_ENQUEUE,
	MTK_MD1_Q5_ERR_CCIF_SEND,
	MTK_MD1_Q5_ERR_DELIVER,
};

struct mtk_md1_q5_port_io_state {
	const struct mtk_ccci_q5_port_cfg *cfg;
	bool open;
	u16 tx_seq;
	u32 preopen_rx_cnt;
	u64 rx_pkts;
	u64 rx_bytes;
	u64 tx_pkts;
	u64 tx_bytes;
	u64 rx_drop_cnt;
};

struct mtk_md1_q5_io {
	void *priv;
	void *q5_rb;
	u32 q5_span;
	u8 *rx_pkt_buf;
	size_t rx_pkt_cap;
	u8 *tx_pkt_buf;
	size_t tx_pkt_cap;
	u32 max_rx_pkts;
	u32 unhandled_ch_cnt;
	u16 ch_seen[MD1_Q5_CH_SEEN_MAX];
	struct mtk_md1_q5_port_io_state *ports;
	size_t port_cnt;
	bool (*is_port_open)(void *priv, size_t port_idx);
	int (*deliver_rx)(void *priv, size_t port_idx, const u8 *payload,
			  size_t payload_len, bool is_open);
	int (*send_q5)(void *priv);
	enum mtk_md1_q5_err_stage err_stage;
	u16 err_ch;
};
/* END_HOST_TESTABLE_HS_INTEGRATION */

struct lk_modem_info_v2 {
	__le64 tag_mem_addr;
	__le64 tag_mem_size;
	__le32 version;
	__le32 tag_num;
	__le32 md_enable_bitmap;
} __packed;

enum mtk_md1_real_mnt_idx {
	MD1_REAL_MNT_NVDATA = 0,
	MD1_REAL_MNT_PROTECT_F,
	MD1_REAL_MNT_PROTECT_S,
	MD1_REAL_MNT_NVCFG,
	MD1_REAL_MNT_COUNT,
};

struct mtk_md1_fs_handle {
	struct file *filp;
	loff_t pos;
	bool in_use;
	bool writable;
	bool committed;
	bool is_dir;
	bool is_search;
	char drv_letter;
	const char *class_label;
	char search_pattern[MTK_CCCI_SCRATCH_NAME_MAX];
	u8 attr_req;
	u8 attr_mask;
};

struct mtk_md1_q5_port {
	struct mtk_md1_boot *ctx;
	const struct mtk_ccci_q5_port_cfg *cfg;
	enum wwan_port_type wwan_type;
	struct wwan_port *wwan_port;
	atomic_t usage_cnt;
	u16 tx_seq;
	u32 preopen_rx_cnt;
	u64 rx_pkts;
	u64 rx_bytes;
	u64 tx_pkts;
	u64 tx_bytes;
	u64 rx_drop_cnt;
};

#define MD1_FS_MAX_STAT_BUCKETS	96U

struct mtk_md1_fs_stat_bucket {
	u16 op_id;
	bool post_hs3;
	bool denied;
	s32 status;
	const char *path_class;
	u32 count;
};

struct mtk_md1_boot {
	struct device *dev;
	void __iomem *scpsys;
	void __iomem *topckgen;
	void __iomem *infracfg_ao;
	void __iomem *infracfg;
	void __iomem *ap_ccif;
	void __iomem *md_ccif;
	struct regulator *reg_vmodem;
	struct regulator *reg_vsram;
	int irq0;
	int irq1;
	int wdt_irq;
	bool wdt_irq_requested;
	u32 sram_size;
	u32 md_gen;
	u32 md_sub_ver;
	u32 power_flow_cfg;
	u32 srclken_o1;
	struct mtk_md1_lk_layout lk_layout;
	struct mtk_md1_hs_ctx hs_ctx;

	spinlock_t lock;
	wait_queue_head_t hs1_wq;
	u32 irq0_cnt;
	u32 irq1_cnt;
	u32 wdt_irq_cnt;
	u32 last_rchnum;
	u32 ccism_q0_rx_cursor;
	u16 rpc_tx_seq;
	u32 rpc_handled_cnt;
	u16 fs_tx_seq;
	u32 fs_handled_cnt;
	u32 fs_denied_cnt;
	u32 fs_ok_cnt;
	u32 fs_err_cnt;
	u32 fs_unknown_drv_cnt;
	u32 fs_stat_cnt;
	u32 fs_stat_overflow;
	struct mtk_md1_fs_stat_bucket fs_stat_buckets[MD1_FS_MAX_STAT_BUCKETS];
	bool fs_observed;
	bool fs_logged;
	bool fs_summary_logged;
	u8 rpc_req_buf[MTK_CCCI_RPC_MAX_BUF_SIZE];
	u8 rpc_reply_buf[MTK_CCCI_RPC_MAX_BUF_SIZE];
	u8 fs_rx_pkt_buf[MTK_CCCI_FS_MAX_BUF_SIZE];
	u8 fs_reply_buf[MTK_CCCI_FS_MAX_FULL_BUF_SIZE];
	u8 fs_tx_frag_buf[20U + MTK_CCCI_FS_MAX_PKT_SIZE];
	u8 fs_read_buf[MTK_CCCI_FS_MAX_DATA_CHUNK];
	struct mtk_ccci_fs_rx_slots *fs_rx_slots;
	struct mtk_md1_fs_handle fs_handles[MD1_FS_MAX_HANDLES];
	struct mtk_ccci_scratch_fs *scratch_fs;
	struct vfsmount *real_mnts[MD1_REAL_MNT_COUNT];
	bool real_roots_active;
	struct path fs_root;
	bool has_fs_root;
	u8 hs1_buf[MTK_CCCI_HS1_FULL_SIZE];
	bool hs1_captured;

	struct mtk_ccci_amms_drdi_state amms_drdi_state;
	struct file *amms_drdi_filp;
	u64 amms_drdi_img_off;

	struct device_node *dpmaif_np;
	struct platform_device *dpmaif_pdev;
	void __iomem *dpmaif_wins[MTK_DPMAIF_REG_WIN_COUNT];
	struct clk *dpmaif_clks[MTK_DPMAIF_NUM_CLKS];
	int dpmaif_irq;
	int dpmaif_irq_aux;
	struct mtk_dpmaif_plat_state dpmaif;
	bool dpmaif_active;
	struct mtk_dpmaif_data_state dpmaif_data;
	bool dpmaif_data_active;
	struct mtk_dpmaif_net_ops dpmaif_net_ops;
	struct mtk_dpmaif_net_state dpmaif_net;
	bool dpmaif_net_active;
	struct workqueue_struct *dpmaif_wq;
	struct work_struct dpmaif_rx_refill_work;
	struct work_struct dpmaif_tx_work[MTK_DPMAIF_V3_TXQ_NUM];

	struct mutex ccif_send_lock;
	struct mutex q5_tx_lock;
	struct mtk_md1_q5_port q5_ports[MTK_CCCI_Q5_PORT_COUNT];
	struct workqueue_struct *q5_wq;
	struct work_struct q5_rx_work;
	struct workqueue_struct *post_hs3_wq;
	struct work_struct post_hs3_work;
	struct work_struct post_hs3_ee_work;
	atomic_t post_hs3_ee_seen;
	void *ccism_va;
	u32 ccism_size;
	u32 q5_off;
	u32 q5_span;
	bool q5_active;
	bool q5_tearing_down;
	bool post_hs3_active;
	u8 q5_rx_pkt_buf[MTK_CCCI_Q5_MAX_PKT_SIZE];
	u8 q5_tx_pkt_buf[MTK_CCCI_Q5_MAX_PKT_SIZE];
	u8 post_hs3_q0_buf[MTK_CCCI_AUD_MAX_PKT];

	struct mutex aud_lock;
	struct mutex q0_tx_lock;
	wait_queue_head_t aud_wq;
	struct miscdevice aud_misc;
	struct miscdevice raw_aud_misc;
	bool aud_misc_reg;
	bool raw_aud_misc_reg;
	bool aud_tearing_down;
	u16 q0_tx_seq;
	u32 aud_rx_head;
	u32 aud_rx_tail;
	u32 aud_rx_count;
	u64 aud_rx_pkts;
	u64 aud_rx_drops;
	u64 aud_tx_pkts;
	struct mtk_ccci_aud_pkt *aud_rx_ring;
	u64 raw_aud_phy;
	u32 raw_aud_size;
	u8 aud_tx_buf[MTK_CCCI_AUD_MAX_PKT];
};

static struct platform_device *mtk_md1_boot_pdev;

enum mtk_md1_boot_status_class {
	MD1_STATUS_EXPECTED_POST_BROM = 0,
	MD1_STATUS_S1_PROGRESS,
	MD1_STATUS_ZERO_WITH_SRAM,
	MD1_STATUS_POWERON_FAIL,
	MD1_STATUS_BROM_FAIL,
};

/*
 * Mirrors get_expected_boot_status_val() in MiCode beryl-u-oss
 * md_sys1_platform.c (MT6855 DT mediatek,md_generation = 0x1899 == 6297).
 */
static u32 mtk_md1_expected_boot_status(u32 md_gen, u32 md_sub_ver)
{
	if (md_gen <= 6295)
		return md_sub_ver ? MD_BOOT_STATUS_EXP_GEN97 : MD_BOOT_STATUS_EXP_GEN93;
	if (md_gen == 6297)
		return MD_BOOT_STATUS_EXP_GEN97;
	if (md_gen == 6298)
		return md_sub_ver ? MD_BOOT_STATUS_EXP_GEN98P : MD_BOOT_STATUS_EXP_GEN97;

	return MD_BOOT_STATUS_EXP_GEN99;
}

/*
 * Mirrors md_cd_dump_debug_register() and mdee_dumper_v5.c md_HS1_Fail_dump():
 * boot0 == expected or 0x53310000..0x533100ff (or 0 with non-zero SRAM) means
 * MD passed BROM / reached HS1 stage, whereas (boot0 == 0 && sram0 == 0) is
 * power-on fail and any other value is BROM fail.
 */
static enum mtk_md1_boot_status_class
mtk_md1_classify_boot_status(u32 boot0, u32 sram0, u32 expected)
{
	if (boot0 == expected)
		return MD1_STATUS_EXPECTED_POST_BROM;
	if (boot0 >= MD_BOOT_STATUS_S1_MIN && boot0 <= MD_BOOT_STATUS_S1_MAX)
		return MD1_STATUS_S1_PROGRESS;
	if (boot0 == 0)
		return sram0 == 0 ? MD1_STATUS_POWERON_FAIL : MD1_STATUS_ZERO_WITH_SRAM;

	return MD1_STATUS_BROM_FAIL;
}

static const char *mtk_md1_boot_status_desc(enum mtk_md1_boot_status_class cls)
{
	switch (cls) {
	case MD1_STATUS_EXPECTED_POST_BROM:
		return "expected post-BROM status (HS1 stage)";
	case MD1_STATUS_S1_PROGRESS:
		return "S1 post-BROM progress (HS1 stage)";
	case MD1_STATUS_ZERO_WITH_SRAM:
		return "boot0 zero with non-zero CCIF SRAM (HS1 stage)";
	case MD1_STATUS_POWERON_FAIL:
		return "HS0 power-on fail (boot0=0, sram0=0)";
	default:
		return "HS0 bootrom fail";
	}
}

/* BEGIN_HOST_TESTABLE_HS_INTEGRATION_FUNCS */
static void mtk_md1_record_smem_span(u64 ap_phy, u32 sz, u64 *min_ap,
				     u64 *max_ap_end, bool *have_span)
{
	u64 ap_end;

	if (!ap_phy || !sz || ap_phy > ~(u64)0 - (u64)sz)
		return;

	ap_end = ap_phy + (u64)sz;
	if (!*have_span || ap_phy < *min_ap)
		*min_ap = ap_phy;
	if (!*have_span || ap_end > *max_ap_end)
		*max_ap_end = ap_end;
	*have_span = true;
}

/*
 * Capability bitmap indexed by MD CHECK_HEADER image_type (0..14), matching
 * md_img_capability_map in stock ccci_util_lib.ko (.rodata+0x4808) and
 * MiCode ccci_util_md_rat.c (e.g. type 14 = NLWCG -> 0x7d).
 */
static u32 mtk_md1_capability_for_image_type(u32 image_type)
{
	static const u32 cap_map[] = {
		0x00U, 0x01U, 0x08U, 0x09U, 0x03U,
		0x39U, 0x33U, 0x33U, 0x33U, 0x39U,
		0x3bU, 0x3dU, 0x3fU, 0x7bU, 0x7dU,
	};

	if (image_type >= 15U)
		return 0U;

	return cap_map[image_type];
}

static void mtk_md1_populate_ccb_split(struct mtk_md1_lk_layout *out,
					 u64 ccb_ap, u32 ccb_sz)
{
	static const u32 ccb_sizes[3] = {
		MD1_CCB_DHL_SIZE,
		MD1_CCB_MD_MONITOR_SIZE,
		MD1_CCB_META_SIZE,
	};
	u64 ccb_delta, cur_ap;
	u32 ccb_md, cur_md;
	u32 i, uid;

	if (!out || !out->has_bank4_c || ccb_sz <= MD1_CCB_CACHE_MIN_SIZE ||
	    ccb_ap < out->bank4_c_ap_phy || (ccb_ap & 0xfffULL) != 0ULL)
		return;

	if (MD1_CCB_SPLIT_TOTAL_SIZE > MD1_CCB_CACHE_MIN_SIZE)
		return;

	if (ccb_ap > ~(u64)0 - (u64)ccb_sz ||
	    out->bank4_c_ap_phy > ~(u64)0 - (u64)out->bank4_c_size ||
	    ccb_ap + (u64)ccb_sz > out->bank4_c_ap_phy + (u64)out->bank4_c_size)
		return;

	ccb_delta = ccb_ap - out->bank4_c_ap_phy;
	if (ccb_delta > 0xffffffffULL - out->bank4_c_md_phy ||
	    ccb_delta + (u64)ccb_sz > 0xffffffffULL - out->bank4_c_md_phy)
		return;
	ccb_md = out->bank4_c_md_phy + (u32)ccb_delta;

	cur_ap = ccb_ap;
	cur_md = ccb_md;
	for (i = 0; i < (u32)ARRAY_SIZE(ccb_sizes); i++) {
		uid = MTK_SMEM_USER_CCB_DHL + i;
		out->c_smem[uid].ap_phy = cur_ap;
		out->c_smem[uid].md_view_phy = cur_md;
		out->c_smem[uid].size = ccb_sizes[i];
		out->c_smem[uid].valid = true;
		cur_ap += ccb_sizes[i];
		cur_md += ccb_sizes[i];
	}

	for (uid = MTK_SMEM_USER_RAW_DHL; uid <= MTK_SMEM_USER_RAW_MDM; uid++) {
		out->c_smem[uid].ap_phy = ccb_ap + MD1_CCB_CACHE_MIN_SIZE;
		out->c_smem[uid].md_view_phy = ccb_md + MD1_CCB_CACHE_MIN_SIZE;
		out->c_smem[uid].size = ccb_sz - MD1_CCB_CACHE_MIN_SIZE;
		out->c_smem[uid].valid = true;
	}
}

/*
 * Gen97 per-region first-boot clearing rules matching GPL
 * ccci_modem.c:51-101,289-319,1113-1126 and stock ccci_md_all.ko
 * md1_6297_noncacheable_fat (.data+0x4b8) / md1_6297_cacheable (.data+0x828).
 * Any SMF_NCLR_FIRST, SMF_MD3_RELATED, or unknown user ID is left untouched.
 */
static enum mtk_md1_smem_clear_action
mtk_md1_smem_clear_policy(bool is_cacheable, u32 uid)
{
	if (!is_cacheable) {
		switch (uid) {
		case MTK_SMEM_USER_RAW_DBM:
		case MTK_SMEM_USER_RAW_NETD:
		case MTK_SMEM_USER_RAW_USB:
		case MTK_SMEM_USER_RAW_DFD:
		case MTK_SMEM_USER_RAW_LWA:
		case MTK_SMEM_USER_RAW_MDCCCI_DBG:
		case MTK_SMEM_USER_RAW_MDSS_DBG:
		case MTK_SMEM_USER_RAW_RUNTIME_DATA:
		case MTK_SMEM_USER_RAW_FORCE_ASSERT:
		case MTK_SMEM_USER_CCISM_SCP:
		case MTK_SMEM_USER_RAW_RESERVED:
		case MTK_SMEM_USER_SMART_LOGGING:
		case MTK_SMEM_USER_RAW_UDC_DATA:
		case MTK_SMEM_USER_MD_WIFI_PROXY:
		case MTK_SMEM_USER_LOW_POWER:
		case MTK_SMEM_USER_RESERVED:
			return MTK_MD1_SMEM_CLEAR;
		case MTK_SMEM_USER_RAW_CCB_CTRL:
		case MTK_SMEM_USER_RAW_AUDIO:
		case MTK_SMEM_USER_CCISM_MCU:
		case MTK_SMEM_USER_CCISM_MCU_EXP:
		case MTK_SMEM_USER_RAW_PHY_CAP:
		case MTK_SMEM_USER_RAW_AMMS_POS:
		case MTK_SMEM_USER_RAW_ALIGN_PADDING:
		case MTK_SMEM_USER_SECURITY_SMEM:
		case MTK_SMEM_USER_MD_DRDI:
		case MTK_SMEM_USER_MD_DATA:
			return MTK_MD1_SMEM_SKIP_NCLR_FIRST;
		case MTK_SMEM_USER_RAW_MD2MD:
			return MTK_MD1_SMEM_SKIP_MD3_RELATED;
		default:
			return MTK_MD1_SMEM_SKIP_UNKNOWN_USER;
		}
	}

	switch (uid) {
	case MTK_SMEM_USER_CCB_DHL:
	case MTK_SMEM_USER_CCB_MD_MONITOR:
	case MTK_SMEM_USER_CCB_META:
	case MTK_SMEM_USER_RAW_DHL:
	case MTK_SMEM_USER_RAW_MDM:
	case MTK_SMEM_USER_RAW_UDC_DESCTAB:
	case MTK_SMEM_USER_MD_NVRAM_CACHE:
		return MTK_MD1_SMEM_CLEAR;
	case MTK_SMEM_USER_RAW_MD_CONSYS:
	case MTK_SMEM_USER_RAW_USIP:
		return MTK_MD1_SMEM_SKIP_NCLR_FIRST;
	default:
		return MTK_MD1_SMEM_SKIP_UNKNOWN_USER;
	}
}

static bool mtk_md1_smem_ranges_overlap(u64 a_start, u64 a_size,
					u64 b_start, u64 b_size)
{
	u64 a_end, b_end;

	if (!a_size || !b_size)
		return false;
	if (a_start > ~(u64)0 - a_size || b_start > ~(u64)0 - b_size)
		return true;
	a_end = a_start + a_size;
	b_end = b_start + b_size;
	return a_start < b_end && b_start < a_end;
}

static void mtk_md1_smem_slot(const struct mtk_md1_lk_layout *layout, u32 idx,
			      const struct mtk_md1_smem_entry_info **ent_out,
			      u32 *uid_out, bool *is_cacheable_out)
{
	if (idx < MTK_SMEM_USER_MAX) {
		*ent_out = &layout->nc_smem[idx];
		*uid_out = idx;
		*is_cacheable_out = false;
	} else {
		*ent_out = &layout->c_smem[idx - MTK_SMEM_USER_MAX];
		*uid_out = idx - MTK_SMEM_USER_MAX;
		*is_cacheable_out = true;
	}
}

static bool mtk_md1_smem_is_allowed_raw_alias(bool a_c, u32 a_uid, u64 a_phy,
					      u32 a_sz, bool b_c, u32 b_uid,
					      u64 b_phy, u32 b_sz)
{
	if (!a_c || !b_c || a_phy != b_phy || a_sz != b_sz)
		return false;
	return (a_uid == MTK_SMEM_USER_RAW_DHL &&
		b_uid == MTK_SMEM_USER_RAW_MDM) ||
	       (a_uid == MTK_SMEM_USER_RAW_MDM &&
		b_uid == MTK_SMEM_USER_RAW_DHL);
}

static int mtk_md1_build_smem_clear_plan(const struct mtk_md1_lk_layout *layout,
					 u64 nc_resv_base, u64 nc_resv_size,
					 bool nc_resv_nomap,
					 u64 c_resv_base, u64 c_resv_size,
					 bool c_resv_nomap,
					 struct mtk_md1_smem_clear_plan *plan)
{
	u64 nc_resv_end, c_resv_end = 0;
	bool need_c_resv;
	u32 uid, i, j;

	if (!layout || !plan)
		return -EINVAL;

	memset(plan, 0, sizeof(*plan));

	if (!nc_resv_nomap || !nc_resv_base || !nc_resv_size ||
	    nc_resv_base > ~(u64)0 - nc_resv_size)
		return -ENODEV;
	nc_resv_end = nc_resv_base + nc_resv_size;

	need_c_resv = layout->has_bank4_c;
	for (uid = 0; uid < MTK_SMEM_USER_MAX; uid++) {
		if (layout->c_smem[uid].valid && layout->c_smem[uid].size)
			need_c_resv = true;
	}

	if (need_c_resv) {
		if (!c_resv_nomap || !c_resv_base || !c_resv_size ||
		    c_resv_base > ~(u64)0 - c_resv_size)
			return -ENODEV;
		c_resv_end = c_resv_base + c_resv_size;
		if (mtk_md1_smem_ranges_overlap(nc_resv_base, nc_resv_size,
						c_resv_base, c_resv_size))
			return -EFAULT;
	}

	for (i = 0; i < MTK_SMEM_USER_MAX * 2U; i++) {
		const struct mtk_md1_smem_entry_info *ent;
		bool is_c;
		u64 resv_base, resv_end, end;

		mtk_md1_smem_slot(layout, i, &ent, &uid, &is_c);
		if (!ent->valid || !ent->size)
			continue;
		if (is_c && !need_c_resv)
			return -ENODEV;
		if (!ent->ap_phy || ent->ap_phy > ~(u64)0 - (u64)ent->size)
			return -EFAULT;
		resv_base = is_c ? c_resv_base : nc_resv_base;
		resv_end = is_c ? c_resv_end : nc_resv_end;
		end = ent->ap_phy + (u64)ent->size;
		if (ent->ap_phy < resv_base || end > resv_end)
			return -ERANGE;
	}

	for (i = 0; i < MTK_SMEM_USER_MAX * 2U; i++) {
		const struct mtk_md1_smem_entry_info *a_ent;
		bool a_c;
		u32 a_uid;

		mtk_md1_smem_slot(layout, i, &a_ent, &a_uid, &a_c);
		if (!a_ent->valid || !a_ent->size)
			continue;
		for (j = i + 1U; j < MTK_SMEM_USER_MAX * 2U; j++) {
			const struct mtk_md1_smem_entry_info *b_ent;
			bool b_c;
			u32 b_uid;

			mtk_md1_smem_slot(layout, j, &b_ent, &b_uid, &b_c);
			if (!b_ent->valid || !b_ent->size)
				continue;
			if (!mtk_md1_smem_ranges_overlap(a_ent->ap_phy,
							 a_ent->size,
							 b_ent->ap_phy,
							 b_ent->size))
				continue;
			if (!mtk_md1_smem_is_allowed_raw_alias(a_c, a_uid,
							       a_ent->ap_phy,
							       a_ent->size,
							       b_c, b_uid,
							       b_ent->ap_phy,
							       b_ent->size))
				return -EFAULT;
		}
	}

	for (i = 0; i < MTK_SMEM_USER_MAX * 2U; i++) {
		const struct mtk_md1_smem_entry_info *ent;
		enum mtk_md1_smem_clear_action act;
		bool is_c, dup = false;

		mtk_md1_smem_slot(layout, i, &ent, &uid, &is_c);
		if (!ent->valid || !ent->size)
			continue;

		act = mtk_md1_smem_clear_policy(is_c, uid);
		if (act == MTK_MD1_SMEM_SKIP_NCLR_FIRST) {
			plan->nclr_first_skip_cnt++;
			continue;
		}
		if (act != MTK_MD1_SMEM_CLEAR)
			continue;

		for (j = 0; j < plan->count; j++) {
			if (plan->items[j].ap_phy == ent->ap_phy &&
			    plan->items[j].size == ent->size) {
				dup = true;
				break;
			}
		}
		if (dup)
			continue;

		if (plan->count >= (u32)ARRAY_SIZE(plan->items))
			return -ENOSPC;

		plan->items[plan->count].ap_phy = ent->ap_phy;
		plan->items[plan->count].size = ent->size;
		plan->items[plan->count].uid = uid;
		plan->items[plan->count].is_cacheable = is_c;
		plan->count++;
		if (is_c)
			plan->c_clear_cnt++;
		else
			plan->nc_clear_cnt++;
		plan->total_clear_bytes += ent->size;
	}

	return 0;
}

static int mtk_md1_parse_lk_layout_buf(const void *buf, size_t mem_size,
				       u32 tag_num,
				       struct mtk_md1_lk_layout *out)
{
	const u8 *p = buf;
	u64 min_ap = 0, max_ap_end = 0;
	u64 c_min_ap = 0, c_max_ap_end = 0;
	u64 ccb_ap = 0, raw_ccb_ap = 0;
	u32 ccb_sz = 0, raw_ccb_sz = 0;
	u32 hdr_tbl_off = 0, hdr_tbl_sz = 0, hdr_count = 0;
	u32 chk_img_sz = 0, fallback_img_sz = 0;
	bool have_ap_span = false, have_c_span = false;
	bool has_ccb_info = false, has_hdr_tbl = false, has_hdr_count = false;
	u32 pos = 0;
	u32 i;

	if (!buf || !out || tag_num == 0 || tag_num > MD1_LK_TAG_MAX_ENTRIES ||
	    mem_size < MD1_LK_TAG_HDR_BYTES || mem_size > MD1_LK_TAG_MAX_BYTES)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	out->nc_md_base = MTK_CCCI_MD_BANK4_NC_BASE;

	for (i = 0; i < tag_num; i++) {
		const u8 *hdr;
		u32 doff, dsz, noff;

		if (pos > mem_size || mem_size - pos < MD1_LK_TAG_HDR_BYTES)
			return -EFAULT;

		hdr = p + pos;
		doff = get_unaligned_le32(hdr + MD1_LK_TAG_NAME_MAX);
		dsz = get_unaligned_le32(hdr + MD1_LK_TAG_NAME_MAX + 4U);
		noff = get_unaligned_le32(hdr + MD1_LK_TAG_NAME_MAX + 8U);

		if (doff > mem_size || dsz > mem_size - doff || noff > mem_size)
			return -EFAULT;

		if (strncmp((const char *)hdr, "nc_smem_layout",
			    MD1_LK_TAG_NAME_MAX) == 0) {
			u32 nent = dsz / MD1_LK_SMEM_ENTRY_BYTES;
			const u8 *ent = p + doff;
			u32 j;

			for (j = 0; j < nent; j++) {
				const u8 *e = ent + (size_t)j * MD1_LK_SMEM_ENTRY_BYTES;
				u64 ap_phy = get_unaligned_le64(e + 0x00);
				u32 uid = get_unaligned_le32(e + 0x10);
				u32 sz = get_unaligned_le32(e + 0x18);
				u32 valid = get_unaligned_le32(e + 0x20);
				u32 md_off = get_unaligned_le32(e + 0x24);

				if (!valid)
					continue;
				if (ap_phy > ~(u64)0 - (u64)sz ||
				    md_off > 0xffffffffU - MTK_CCCI_MD_BANK4_NC_BASE ||
				    sz > 0xffffffffU - (MTK_CCCI_MD_BANK4_NC_BASE + md_off))
					return -EFAULT;
				if (!ap_phy || !sz)
					continue;

				out->has_nc_layout = true;
				mtk_md1_record_smem_span(ap_phy, sz, &min_ap,
							 &max_ap_end,
							 &have_ap_span);
				if (uid < MTK_SMEM_USER_MAX) {
					out->nc_smem[uid].ap_phy = ap_phy;
					out->nc_smem[uid].md_view_phy =
						MTK_CCCI_MD_BANK4_NC_BASE + md_off;
					out->nc_smem[uid].size = sz;
					out->nc_smem[uid].valid = true;
				}
			}
		} else if (strncmp((const char *)hdr, "c_smem_layout",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			u32 nent = dsz / MD1_LK_SMEM_ENTRY_BYTES;
			const u8 *ent = p + doff;
			u32 j;

			out->has_c_layout = true;
			for (j = 0; j < nent; j++) {
				const u8 *e = ent + (size_t)j * MD1_LK_SMEM_ENTRY_BYTES;
				u64 ap_phy = get_unaligned_le64(e + 0x00);
				u32 uid = get_unaligned_le32(e + 0x10);
				u32 sz = get_unaligned_le32(e + 0x18);
				u32 valid = get_unaligned_le32(e + 0x20);
				u32 md_off = get_unaligned_le32(e + 0x24);

				if (!valid)
					continue;
				mtk_md1_record_smem_span(ap_phy, sz, &c_min_ap,
							 &c_max_ap_end,
							 &have_c_span);
				if (uid == MTK_SMEM_USER_CCB_DHL) {
					if (sz > raw_ccb_sz) {
						raw_ccb_ap = ap_phy;
						raw_ccb_sz = sz;
					}
				} else if (uid < MTK_SMEM_USER_MAX) {
					out->c_smem[uid].ap_phy = ap_phy;
					out->c_smem[uid].md_view_phy = md_off;
					out->c_smem[uid].size = sz;
					out->c_smem[uid].valid = true;
				}
			}
		} else if (strncmp((const char *)hdr, "md1_bank4_cache_layout",
				   MD1_LK_TAG_NAME_MAX) == 0 && !have_c_span) {
			u32 nent = dsz / MD1_LK_CSMEM_ITEM_BYTES;
			const u8 *ent = p + doff;
			u32 j;

			out->has_c_layout = true;
			for (j = 0; j < nent; j++) {
				const u8 *e = ent + (size_t)j * MD1_LK_CSMEM_ITEM_BYTES;
				u64 ap_phy = get_unaligned_le64(e + 0x00);
				u32 md_off = get_unaligned_le32(e + 0x08);
				u32 sz = get_unaligned_le32(e + 0x0c);
				u32 uid = get_unaligned_le32(e + 0x10);

				if (!sz)
					continue;
				mtk_md1_record_smem_span(ap_phy, sz, &c_min_ap,
							 &c_max_ap_end,
							 &have_c_span);
				if (uid == MTK_SMEM_USER_CCB_DHL) {
					if (sz > raw_ccb_sz) {
						raw_ccb_ap = ap_phy;
						raw_ccb_sz = sz;
					}
				} else if (uid < MTK_SMEM_USER_MAX) {
					out->c_smem[uid].ap_phy = ap_phy;
					out->c_smem[uid].md_view_phy = md_off;
					out->c_smem[uid].size = sz;
					out->c_smem[uid].valid = true;
				}
			}
		} else if (strncmp((const char *)hdr, "ccb_info",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= 12U) {
				ccb_ap = get_unaligned_le64(p + doff);
				ccb_sz = get_unaligned_le32(p + doff + 8U);
				has_ccb_info = (ccb_ap != 0 && ccb_sz != 0);
			}
		} else if (strncmp((const char *)hdr, "md_bank0_base",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz == 8U) {
				out->md_bank0_base = get_unaligned_le64(p + doff);
				out->has_md_bank0_base = true;
			} else if (dsz == 4U) {
				out->md_bank0_base = get_unaligned_le32(p + doff);
				out->has_md_bank0_base = true;
			}
		} else if (strncmp((const char *)hdr, "md1_smem_cache_offset",
				   MD1_LK_TAG_NAME_MAX) == 0 ||
			   strncmp((const char *)hdr, "md1_smem_cahce_offset",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= 4U) {
				out->c_cache_offset = get_unaligned_le32(p + doff);
				out->has_c_cache_offset = true;
			}
		} else if (strncmp((const char *)hdr, "hdr_count",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= 4U) {
				hdr_count = get_unaligned_le32(p + doff);
				has_hdr_count = true;
			}
		} else if (strncmp((const char *)hdr, "hdr_tbl_inf",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			hdr_tbl_off = doff;
			hdr_tbl_sz = dsz;
			has_hdr_tbl = true;
		} else if (strncmp((const char *)hdr, "md1_chk",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= MD1_LK_CHK_HDR_MIN_BYTES &&
			    memcmp(p + doff, "CHECK_HEADER", 12U) == 0 &&
			    get_unaligned_le32(p + doff + 0x0c) >= 5U) {
				out->md_image_type =
					get_unaligned_le32(p + doff + 0x14);
				out->md_img_capability =
					mtk_md1_capability_for_image_type(
						out->md_image_type);
				out->has_md_chk = true;
				chk_img_sz = get_unaligned_le32(p + doff + 0xb0);
			}
		} else if (strncmp((const char *)hdr, "md1img",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= 12U)
				fallback_img_sz = get_unaligned_le32(p + doff + 8U);
		} else if (strncmp((const char *)hdr, "mtee_support",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			if (dsz >= 4U) {
				out->mtee_enabled = get_unaligned_le32(p + doff);
				out->has_mtee_enabled = true;
			}
		} else if (strncmp((const char *)hdr, "md1_sib_info",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			out->has_sib_tag = true;
			if (dsz >= 12U) {
				u32 sib_sz = get_unaligned_le32(p + doff + 8U);

				out->sib_size = sib_sz;
				if (sib_sz)
					out->has_sib_size = true;
			}
		} else if (strncmp((const char *)hdr, "md1_phy_cap",
				   MD1_LK_TAG_NAME_MAX) == 0) {
			out->has_phy_cap_tag = true;
			if (dsz >= 4U)
				out->phy_cap_size = get_unaligned_le32(p + doff);
		}

		if (noff <= pos)
			break;
		pos = noff;
	}

	if (have_ap_span && max_ap_end > min_ap &&
	    max_ap_end - min_ap <= 0xffffffffULL) {
		out->nc_ap_base = min_ap;
		out->nc_total_size = (u32)(max_ap_end - min_ap);
	}

	if (has_hdr_tbl && hdr_tbl_sz >= MD1_LK_MODEM_INFO_BYTES) {
		u32 nent = hdr_tbl_sz / MD1_LK_MODEM_INFO_BYTES;
		const u8 *ent = p + hdr_tbl_off;
		u32 j;

		if (has_hdr_count && hdr_count < nent)
			nent = hdr_count;

		for (j = 0; j < nent; j++) {
			const u8 *e = ent + (size_t)j * MD1_LK_MODEM_INFO_BYTES;
			u64 base_addr = get_unaligned_le64(e + 0x00);
			u32 sz = get_unaligned_le32(e + 0x08);
			u8 md_id = e[0x0c];

			if (md_id == 0U && sz != 0U) {
				out->bank0_size = sz;
				out->has_bank0_size = true;
				if (!out->has_md_bank0_base && base_addr != 0U) {
					out->md_bank0_base = base_addr;
					out->has_md_bank0_base = true;
				}
				break;
			}
		}
	}

	if (out->has_md_bank0_base) {
		u32 img_sz = chk_img_sz ? chk_img_sz : fallback_img_sz;

		if (img_sz != 0U &&
		    (!out->has_bank0_size || img_sz <= out->bank0_size)) {
			out->md_img_md_phy = (u32)out->md_bank0_base;
			out->md_img_size = img_sz;
			out->has_md_img_info = true;
		}
	}

	if (have_c_span && c_max_ap_end > c_min_ap &&
	    c_max_ap_end - c_min_ap <= 0xffffffffULL) {
		u32 cache_off = out->has_c_cache_offset ?
			out->c_cache_offset : MTK_CCCI_MD_BANK4_C_OFF_GEN97;
		u32 uid;

		if (cache_off <= 0xffffffffU - MTK_CCCI_MD_BANK4_NC_BASE) {
			out->bank4_c_ap_phy = c_min_ap;
			out->bank4_c_size = (u32)(c_max_ap_end - c_min_ap);
			out->bank4_c_md_phy = MTK_CCCI_MD_BANK4_NC_BASE + cache_off;
			out->has_bank4_c = true;

			for (uid = 0; uid < MTK_SMEM_USER_MAX; uid++) {
				u64 delta;
				u32 raw_off;

				if (!out->c_smem[uid].valid)
					continue;
				delta = out->c_smem[uid].ap_phy - c_min_ap;
				raw_off = out->c_smem[uid].md_view_phy;
				if (raw_off >= cache_off &&
				    raw_off - cache_off < out->bank4_c_size)
					out->c_smem[uid].md_view_phy =
						MTK_CCCI_MD_BANK4_NC_BASE + raw_off;
				else if (delta <= 0xffffffffULL - out->bank4_c_md_phy)
					out->c_smem[uid].md_view_phy =
						out->bank4_c_md_phy + (u32)delta;
				else
					out->c_smem[uid].valid = false;
			}

			if (has_ccb_info)
				mtk_md1_populate_ccb_split(out, ccb_ap, ccb_sz);
			else if (raw_ccb_sz > MD1_CCB_CACHE_MIN_SIZE)
				mtk_md1_populate_ccb_split(out, raw_ccb_ap,
							   raw_ccb_sz);
		}
	}

	if (!out->nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].valid ||
	    out->nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].size == 0)
		return -ENOENT;

	return 0;
}

/*
 * Populates runtime fields from /chosen/atag,boot and documented Gen97
 * defaults when LK tags omit optional runtime/userspace inputs:
 * - boot_id from atag,boot (ccci_modem.c:1294-1371) + [inferred] mdlg/wait=0
 * - [inferred] boot_attributes = BIT(1) (Phone, ccci_modem.c:1810-1814)
 * - [inferred] sbp_code = 0, wm_id = md1_chk capability (ccci_util_lib.ko),
 *   c2k_flags = BIT(2) if CDMA2000 bit present (ccci_modem.c:2019-2020)
 * - [inferred] mtee_enabled = 0 when mtee_support tag absent (ccci_util_lib_fo.c:651)
 */
static void mtk_md1_apply_dt_and_gen97_defaults(const void *atag_boot,
						size_t atag_boot_len,
						struct mtk_md1_lk_layout *layout)
{
	if (!layout)
		return;

	if (!layout->has_booting_start_id && atag_boot && atag_boot_len >= 16U) {
		const u8 *b = atag_boot;
		u32 sz = get_unaligned_le32(b + 0U);
		u32 tag = get_unaligned_le32(b + 4U);
		u32 bootmode = get_unaligned_le32(b + 8U);
		u32 boot_id;

		if (sz >= 16U && tag == MD1_ATAG_BOOT_MAGIC) {
			if (bootmode == 1U || bootmode == 5U)
				boot_id = MD1_BOOTING_META_BOOT_ID;
			else if (bootmode == 4U || bootmode == 6U)
				boot_id = MD1_BOOTING_FACTORY_BOOT_ID;
			else
				boot_id = MD1_BOOTING_NORMAL_BOOT_ID;

			layout->booting_start_id = boot_id;
			layout->boot_attributes = MD1_BOOT_ATTR_PHONE;
			layout->has_booting_start_id = true;
		}
	}

	if (!layout->has_mtee_enabled && layout->has_nc_layout) {
		layout->mtee_enabled = 0U;
		layout->has_mtee_enabled = true;
	}

	if (!layout->has_sbp_code && layout->has_md_chk &&
	    layout->md_img_capability != 0U) {
		layout->sbp_code = 0U;
		layout->wm_id = layout->md_img_capability;
		layout->has_sbp_code = true;
	}

	if (!layout->has_c2k_flags && layout->has_md_chk &&
	    layout->md_img_capability != 0U) {
		layout->c2k_flags =
			(layout->md_img_capability & (1U << 2)) ? (1U << 2) : 0U;
		layout->has_c2k_flags = true;
	}
}

static int mtk_md1_parse_hs1_sram(const void *buf, size_t len,
				  struct mtk_ccci_hs1_info *hs1_out,
				  enum mtk_ccci_ctrl_msg_kind *kind_out)
{
	const u8 *p = buf;
	enum mtk_ccci_ctrl_msg_kind kind;
	size_t i;
	bool query_zero = true;

	if (!buf || !hs1_out || len < MTK_CCCI_HS1_LEGACY_SIZE)
		return -EINVAL;

	kind = mtk_ccci_classify_ctrl_msg(buf, len);
	if (kind_out)
		*kind_out = kind;
	if (kind != MTK_CCCI_CTRL_HS1)
		return -EPROTO;

	if (len == MTK_CCCI_HS1_LEGACY_SIZE)
		return mtk_ccci_parse_hs1(buf, MTK_CCCI_HS1_LEGACY_SIZE, hs1_out);

	if (len < MTK_CCCI_HS1_FULL_SIZE)
		return -EINVAL;

	for (i = MTK_CCCI_HS1_LEGACY_SIZE; i < MTK_CCCI_HS1_FULL_SIZE; i++) {
		if (p[i] != 0) {
			query_zero = false;
			break;
		}
	}

	if (query_zero)
		return mtk_ccci_parse_hs1(buf, MTK_CCCI_HS1_LEGACY_SIZE, hs1_out);

	return mtk_ccci_parse_hs1(buf, MTK_CCCI_HS1_FULL_SIZE, hs1_out);
}

static u8 mtk_md1_negotiate_feat_mask(const struct mtk_ccci_feat_cap *md,
				      const struct mtk_ccci_feat_cap *ap,
				      int *err)
{
	*err = 0;
	if (md->support_mask == MTK_CCCI_FEAT_MUST_SUPPORT &&
	    ap->support_mask < MTK_CCCI_FEAT_MUST_SUPPORT) {
		*err = -EOPNOTSUPP;
		return MTK_CCCI_FEAT_NOT_SUPPORT;
	}

	switch (md->support_mask) {
	case MTK_CCCI_FEAT_NOT_EXIST:
	case MTK_CCCI_FEAT_MUST_SUPPORT:
		return md->support_mask;
	case MTK_CCCI_FEAT_OPTIONAL_SUPPORT:
		if (md->version == ap->version &&
		    ap->support_mask >= MTK_CCCI_FEAT_MUST_SUPPORT)
			return MTK_CCCI_FEAT_MUST_SUPPORT;
		return MTK_CCCI_FEAT_NOT_SUPPORT;
	case MTK_CCCI_FEAT_BACKWARD_COMPAT:
		if (md->version >= ap->version &&
		    ap->support_mask >= MTK_CCCI_FEAT_MUST_SUPPORT)
			return MTK_CCCI_FEAT_MUST_SUPPORT;
		return MTK_CCCI_FEAT_NOT_SUPPORT;
	default:
		return MTK_CCCI_FEAT_NOT_SUPPORT;
	}
}

static void mtk_md1_flag_missing_smem(struct mtk_md1_hs2_unknowns *unk,
				      u32 fid, enum mtk_ccci_smem_user_id uid)
{
	if (fid < 64U)
		unk->missing_feature_mask |= (1ULL << fid);
	if ((u32)uid < 64U)
		unk->missing_smem_user_mask |= (1ULL << (u32)uid);
}

static bool mtk_md1_nc_smem_entry_valid(const struct mtk_md1_lk_layout *layout,
					enum mtk_ccci_smem_user_id uid)
{
	const struct mtk_md1_smem_entry_info *ent;
	u64 nc_ap_end, ent_ap_end;

	if (!layout || (u32)uid >= MTK_SMEM_USER_MAX)
		return false;

	ent = &layout->nc_smem[uid];
	if (!ent->valid || !ent->ap_phy || !ent->md_view_phy || !ent->size)
		return false;
	if (ent->ap_phy > ~(u64)0 - (u64)ent->size ||
	    layout->nc_ap_base > ~(u64)0 - (u64)layout->nc_total_size)
		return false;

	nc_ap_end = layout->nc_ap_base + (u64)layout->nc_total_size;
	ent_ap_end = ent->ap_phy + (u64)ent->size;
	if (ent->ap_phy < layout->nc_ap_base || ent_ap_end > nc_ap_end)
		return false;
	if (ent->md_view_phy < layout->nc_md_base ||
	    ent->md_view_phy > ~(u32)0 - ent->size)
		return false;
	if ((u64)(ent->md_view_phy - layout->nc_md_base) + (u64)ent->size >
	    MTK_CCCI_MD_BANK4_C_OFF_GEN97)
		return false;

	return true;
}

static int mtk_md1_prepare_hs2_cfg(const struct mtk_ccci_hs1_info *hs1,
				   const struct mtk_md1_lk_layout *layout,
				   struct mtk_ccci_hs2_cfg *cfg,
				   struct mtk_md1_hs2_unknowns *unk)
{
	u32 fid;

	if (!hs1 || !layout || !cfg || !unk)
		return -EINVAL;

	memset(unk, 0, sizeof(*unk));
	mtk_ccci_hs2_cfg_init_gen97(cfg);

	for (fid = 0; fid < MTK_SMEM_USER_MAX; fid++) {
		if (layout->nc_smem[fid].valid) {
			cfg->smem[fid].md_view_phy = layout->nc_smem[fid].md_view_phy;
			cfg->smem[fid].size = layout->nc_smem[fid].size;
		} else if (layout->c_smem[fid].valid) {
			cfg->smem[fid].md_view_phy = layout->c_smem[fid].md_view_phy;
			cfg->smem[fid].size = layout->c_smem[fid].size;
		}
	}

	cfg->bank4_nc_ap_phy = layout->nc_ap_base;
	cfg->bank4_nc_md_phy = layout->nc_md_base;
	cfg->bank4_nc_size = layout->nc_total_size;

	if (layout->has_bank4_c) {
		cfg->bank4_c_ap_phy = layout->bank4_c_ap_phy;
		cfg->bank4_c_md_phy = layout->bank4_c_md_phy;
		cfg->bank4_c_size = layout->bank4_c_size;
	}
	if (layout->has_md_bank0_base)
		cfg->bank0_ap_phy = layout->md_bank0_base;
	if (layout->has_bank0_size)
		cfg->bank0_size = layout->bank0_size;
	if (layout->has_booting_start_id) {
		cfg->booting_start_id = layout->booting_start_id;
		cfg->boot_attributes = layout->boot_attributes;
	}
	if (layout->has_sbp_code) {
		cfg->sbp_code = layout->sbp_code;
		cfg->wm_id = layout->wm_id;
	}
	if (layout->has_sib_size)
		cfg->sib_size = layout->sib_size;
	if (layout->has_md_img_info) {
		cfg->md_img_md_phy = layout->md_img_md_phy;
		cfg->md_img_size = layout->md_img_size;
	}
	if (layout->has_c2k_flags)
		cfg->c2k_flags = layout->c2k_flags;
	if (layout->has_mtee_enabled)
		cfg->mtee_enabled = layout->mtee_enabled;
	if (layout->has_unix_time) {
		cfg->unix_sec = layout->unix_sec;
		cfg->tz_min = layout->tz_min;
		cfg->dst_time = layout->dst_time;
	}
	if (layout->has_random_seed)
		cfg->random_seed = layout->random_seed;

	if (!hs1->has_feature_query) {
		unk->missing_hs1_feature_query = true;
		return -EINVAL;
	}

	if (!layout->nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].valid ||
	    layout->nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].ap_phy == 0 ||
	    layout->nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].md_view_phy == 0 ||
	    layout->nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA].size <
	    MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ) {
		unk->missing_runtime_smem_0e = true;
		unk->missing_smem_user_mask |=
			(1ULL << MTK_SMEM_USER_RAW_RUNTIME_DATA);
	}

	if (cfg->bank4_nc_md_phy == 0 || cfg->bank4_nc_size == 0)
		unk->missing_nc_span = true;

	for (fid = 0; fid < MTK_CCCI_FEATURE_COUNT; fid++) {
		int err = 0;
		u8 mask = mtk_md1_negotiate_feat_mask(&hs1->features[fid],
						      &cfg->ap_features[fid],
						      &err);

		if (err)
			return err;
		if (mask != MTK_CCCI_FEAT_MUST_SUPPORT)
			continue;

		switch (fid) {
		case MTK_CCCI_FT_BOOT_INFO:
			if (!layout->has_booting_start_id) {
				unk->missing_booting_start_id = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_EXCEPTION_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_MDCCCI_DBG].md_view_phy)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_MDCCCI_DBG);
			break;
		case MTK_CCCI_FT_CCIF_SMEM:
			if (!mtk_md1_nc_smem_entry_valid(layout,
							 MTK_SMEM_USER_CCISM_MCU) ||
			    cfg->smem[MTK_SMEM_USER_CCISM_MCU].size <
			    mtk_ccci_ccism_ringbuf_total_size_gen97(false))
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_CCISM_MCU);
			break;
		case MTK_CCCI_FT_CCISM_SMEM:
			if (!mtk_md1_nc_smem_entry_valid(layout,
							 MTK_SMEM_USER_CCISM_SCP) ||
			    !cfg->smem[MTK_SMEM_USER_CCISM_SCP].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_CCISM_SCP);
			break;
		case MTK_CCCI_FT_CCB_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_CCB_CTRL].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_CCB_CTRL);
			if (cfg->smem[MTK_SMEM_USER_CCB_DHL].size == 0 &&
			    cfg->smem[MTK_SMEM_USER_CCB_MD_MONITOR].size == 0 &&
			    cfg->smem[MTK_SMEM_USER_CCB_META].size == 0) {
				unk->missing_c_smem_range = true;
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_CCB_DHL);
			}
			break;
		case MTK_CCCI_FT_DHL_RAW_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_DHL].size) {
				unk->missing_c_smem_range = true;
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_DHL);
			}
			break;
		case MTK_CCCI_FT_DT_NETD_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_NETD].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_NETD);
			break;
		case MTK_CCCI_FT_DT_USB_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_USB].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_USB);
			break;
		case MTK_CCCI_FT_LWA_SMEM:
			/*
			 * GPL ccci_modem.c:1455,1891-1896 and stock
			 * ccci_md_all.ko (0x7698, 0x8048->0x825c) negotiate
			 * MUST_SUPPORT and pass {0, 0} (8 B) when 0x0b is
			 * unmapped; validate bounds only when non-empty.
			 */
			if ((cfg->smem[MTK_SMEM_USER_RAW_LWA].size ||
			     cfg->smem[MTK_SMEM_USER_RAW_LWA].md_view_phy) &&
			    !mtk_md1_nc_smem_entry_valid(layout,
							  MTK_SMEM_USER_RAW_LWA))
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_LWA);
			break;
		case MTK_CCCI_FT_AUDIO_RAW_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_AUDIO].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_AUDIO);
			break;
		case MTK_CCCI_FT_MULTI_MD_MPU:
			if (!cfg->bank4_c_size) {
				unk->missing_c_smem_range = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_CCISM_SMEM_EXP:
			if (!cfg->smem[MTK_SMEM_USER_CCISM_MCU_EXP].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_CCISM_MCU_EXP);
			break;
		case MTK_CCCI_FT_MD_CONSYS_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_MD_CONSYS].size) {
				unk->missing_c_smem_range = true;
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_MD_CONSYS);
			}
			break;
		case MTK_CCCI_FT_MD_USIP_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_RAW_USIP].size) {
				unk->missing_c_smem_range = true;
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_RAW_USIP);
			}
			break;
		case MTK_CCCI_FT_MD_WIFI_PROXY_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_MD_WIFI_PROXY].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_MD_WIFI_PROXY);
			break;
		case MTK_CCCI_FT_NVRAM_CACHE_SMEM:
			if (!cfg->smem[MTK_SMEM_USER_MD_NVRAM_CACHE].size) {
				unk->missing_c_smem_range = true;
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_MD_NVRAM_CACHE);
			}
			break;
		case MTK_CCCI_FT_AMMS_DRDI_COPY:
			if (!cfg->smem[MTK_SMEM_USER_MD_DRDI].size)
				mtk_md1_flag_missing_smem(unk, fid,
							  MTK_SMEM_USER_MD_DRDI);
			break;
		case MTK_CCCI_FT_MISC_SBP_ID:
			if (!layout->has_sbp_code) {
				unk->missing_sbp_code = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MD_PHY_CAPTURE:
			if (cfg->md_gen >= 6297U && !layout->has_sib_size) {
				unk->missing_sib_size = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MD_IMAGE_START_MEM:
			if (!layout->has_md_img_info) {
				unk->missing_md_img_info = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MD_MEM_AP_VIEW_INF:
			if (!layout->has_md_bank0_base || !layout->has_bank0_size ||
			    !cfg->bank4_nc_size || !cfg->bank4_c_size) {
				if (!layout->has_bank0_size)
					unk->missing_bank0_size = true;
				if (!cfg->bank4_c_size)
					unk->missing_c_smem_range = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MISC_C2K:
			if (!layout->has_c2k_flags) {
				unk->missing_c2k_flags = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MD_MTEE_SMEM_EN:
			if (!layout->has_mtee_enabled) {
				unk->missing_mtee_enabled = true;
				unk->missing_feature_mask |= (1ULL << fid);
			}
			break;
		case MTK_CCCI_FT_MISC_RANDOM_SEED:
			if (!layout->has_random_seed)
				unk->missing_feature_mask |= (1ULL << fid);
			break;
		case MTK_CCCI_FT_MISC_CLIB_TIME:
			if (!layout->has_unix_time)
				unk->missing_feature_mask |= (1ULL << fid);
			break;
		default:
			break;
		}
	}

	if (unk->missing_runtime_smem_0e || unk->missing_nc_span ||
	    unk->missing_feature_mask != 0 || unk->missing_smem_user_mask != 0)
		return -ENODATA;

	return 0;
}

static int mtk_md1_handle_ctrl_msg(struct mtk_md1_hs_ctx *hs,
				   const void *buf, size_t len, u64 now_ms)
{
	enum mtk_ccci_ctrl_msg_kind kind;
	int ret;

	if (!hs || !buf)
		return -EINVAL;

	ret = mtk_ccci_hs_fsm_tick(&hs->fsm, now_ms);
	if (ret)
		return ret;

	kind = mtk_ccci_classify_ctrl_msg(buf, len);
	hs->last_ctrl_kind = kind;

	switch (kind) {
	case MTK_CCCI_CTRL_HS3_READY:
		ret = mtk_ccci_check_hs3(buf, len, &hs->hs3);
		if (ret)
			return ret;
		ret = mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_HS3, now_ms);
		if (!ret)
			hs->hs3_verified = true;
		return ret;
	case MTK_CCCI_CTRL_MD_EX:
		return mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_MD_EX,
					    now_ms);
	case MTK_CCCI_CTRL_MD_EX_REC_OK:
		return mtk_ccci_hs_fsm_step(&hs->fsm,
					    MTK_CCCI_FSM_EV_MD_EX_REC_OK,
					    now_ms);
	case MTK_CCCI_CTRL_MD_EX_PASS:
		return mtk_ccci_hs_fsm_step(&hs->fsm,
					    MTK_CCCI_FSM_EV_MD_EX_PASS, now_ms);
	case MTK_CCCI_CTRL_DRV_VER_ERROR:
		mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_MD_EX, now_ms);
		return -EPROTO;
	default:
		return -EPROTO;
	}
}

static void mtk_md1_record_unhandled_rpc_op(struct mtk_md1_hs_ctx *hs,
					    u32 op_id)
{
	u32 i;

	if (!hs)
		return;

	hs->rpc_unhandled = true;
	if (!op_id)
		return;

	hs->last_rpc_op = op_id;
	for (i = 0; i < hs->rpc_unhandled_op_cnt; i++) {
		if (hs->rpc_unhandled_ops[i] == op_id)
			return;
	}
	if (hs->rpc_unhandled_op_cnt < MTK_MD1_MAX_UNHANDLED_RPC_OPS)
		hs->rpc_unhandled_ops[hs->rpc_unhandled_op_cnt++] = op_id;
}

static int mtk_md1_run_hs_sequence(struct mtk_md1_hs_ctx *hs,
				   const struct mtk_md1_lk_layout *layout,
				   const struct mtk_md1_ccif_ops *ops,
				   bool authorized)
{
	u64 now_ms;
	u32 msg_idx;
	int ret, tick_ret;

	if (!authorized)
		return -EPERM;

	if (!hs || !layout || !ops || !ops->now_ms ||
	    !ops->wait_hs1 || !ops->send_hs2)
		return -EINVAL;

	memset(hs, 0, sizeof(*hs));
	mtk_ccci_hs_fsm_init(&hs->fsm);
	if (ops->boot_timeout_ms > 0)
		hs->fsm.boot_timeout_ms = ops->boot_timeout_ms;

	now_ms = ops->now_ms(ops->priv);
	ret = mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_START, now_ms);
	if (ret)
		return ret;

	if (ops->init_ccism) {
		ret = ops->init_ccism(ops->priv, layout);
		if (ret)
			return ret;
	}

	ret = ops->wait_hs1(ops->priv, hs->hs1_buf, sizeof(hs->hs1_buf),
			    &hs->hs1_len, hs->fsm.boot_timeout_ms);
	now_ms = ops->now_ms(ops->priv);
	tick_ret = mtk_ccci_hs_fsm_tick(&hs->fsm, now_ms);
	if (tick_ret)
		return tick_ret;
	if (ret)
		return ret;

	ret = mtk_md1_parse_hs1_sram(hs->hs1_buf, hs->hs1_len, &hs->hs1,
				     &hs->last_ctrl_kind);
	if (ret) {
		if (hs->last_ctrl_kind == MTK_CCCI_CTRL_MD_EX ||
		    hs->last_ctrl_kind == MTK_CCCI_CTRL_DRV_VER_ERROR)
			mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_MD_EX,
					     now_ms);
		return ret;
	}
	hs->hs1_parsed = true;

	ret = mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_HS1, now_ms);
	if (ret)
		return ret;

	ret = mtk_md1_prepare_hs2_cfg(&hs->hs1, layout, &hs->hs2_cfg,
				      &hs->unknowns);
	if (ret)
		return ret;

	ret = mtk_ccci_build_hs2(&hs->hs1, &hs->hs2_cfg,
				 hs->hs2_sram_pkt, sizeof(hs->hs2_sram_pkt),
				 hs->hs2_smem_buf, sizeof(hs->hs2_smem_buf),
				 &hs->hs2_res);
	if (ret)
		return ret;
	hs->hs2_built = true;

	ret = ops->send_hs2(ops->priv, layout,
			    hs->hs2_sram_pkt, hs->hs2_res.sram_len,
			    hs->hs2_smem_buf, hs->hs2_res.smem_len);
	if (ret)
		return ret;
	hs->hs2_sent = true;

	now_ms = ops->now_ms(ops->priv);
	ret = mtk_ccci_hs_fsm_step(&hs->fsm, MTK_CCCI_FSM_EV_HS2_SENT, now_ms);
	if (ret)
		return ret;

	if (!ops->wait_ctrl_msg) {
		hs->unknowns.ccism_q0_ring_unknown = true;
		return -EOPNOTSUPP;
	}

	for (msg_idx = 0; msg_idx < MD1_HS_MAX_CTRL_MSGS; msg_idx++) {
		size_t ctrl_len = 0;
		u64 deadline;
		u32 rem_ms;

		if (ops->poll_rpc) {
			u32 rpc_cnt = 0;
			u32 unhandled_op = 0;
			bool fs_seen = false;

			ret = ops->poll_rpc(ops->priv, &rpc_cnt, &fs_seen,
					    &unhandled_op);
			hs->rpc_handled_cnt += rpc_cnt;
			if (fs_seen)
				hs->fs_req_observed = true;
			if (ret) {
				if (ret == -EOPNOTSUPP)
					mtk_md1_record_unhandled_rpc_op(
						hs, unhandled_op);
				return ret;
			}
		}

		if (ops->poll_fs) {
			u32 fs_cnt = 0;
			bool policy_stop = false;

			ret = ops->poll_fs(ops->priv, &fs_cnt, &policy_stop);
			hs->fs_handled_cnt += fs_cnt;
			if (fs_cnt > 0)
				hs->fs_req_observed = true;
			if (ret) {
				if (ret == -EOPNOTSUPP)
					hs->fs_unhandled = true;
				return ret;
			}
			if (policy_stop) {
				hs->fs_policy_stopped = true;
				return -EACCES;
			}
			if (fs_cnt > 0) {
				now_ms = ops->now_ms(ops->priv);
				tick_ret = mtk_ccci_hs_fsm_step(
					&hs->fsm, MTK_CCCI_FSM_EV_FS_IN,
					now_ms);
				if (tick_ret)
					return tick_ret;
				tick_ret = mtk_ccci_hs_fsm_step(
					&hs->fsm, MTK_CCCI_FSM_EV_FS_OUT,
					now_ms);
				if (tick_ret)
					return tick_ret;
			}
		}

		now_ms = ops->now_ms(ops->priv);
		tick_ret = mtk_ccci_hs_fsm_tick(&hs->fsm, now_ms);
		if (tick_ret)
			return tick_ret;

		if (hs->fsm.state == MTK_CCCI_HS_WAIT_HS3)
			deadline = hs->fsm.boot_deadline_ms;
		else if (hs->fsm.state == MTK_CCCI_HS_EXCEPTION)
			deadline = hs->fsm.ex_deadline_ms;
		else
			break;

		rem_ms = (hs->fsm.fs_ongoing &&
			  hs->fsm.state == MTK_CCCI_HS_WAIT_HS3) ?
			hs->fsm.boot_timeout_ms :
			(deadline > now_ms ? (u32)(deadline - now_ms) : 0U);

		ret = ops->wait_ctrl_msg(ops->priv, hs->ctrl_buf,
					 sizeof(hs->ctrl_buf), &ctrl_len,
					 rem_ms);
		now_ms = ops->now_ms(ops->priv);
		if (ret == -EAGAIN)
			continue;
		if (ret == -ETIMEDOUT) {
			tick_ret = mtk_ccci_hs_fsm_tick(&hs->fsm, now_ms);
			return tick_ret ? tick_ret : -ETIMEDOUT;
		}
		if (ret)
			return ret;

		ret = mtk_md1_handle_ctrl_msg(hs, hs->ctrl_buf, ctrl_len, now_ms);
		if (ret)
			return ret;
		if (hs->fsm.state == MTK_CCCI_HS_READY)
			return 0;
		if (hs->fsm.state == MTK_CCCI_HS_EXCEPTION &&
		    hs->fsm.ex_pass_seen)
			return -EPROTO;
	}

	return -ETIMEDOUT;
}

static int mtk_md1_dispatch_rpc_req(const struct mtk_ccci_rpc_req *req,
				    const struct mtk_md1_rpc_env *env,
				    u16 *tx_seq_io, bool assert_bit,
				    void *reply_buf, size_t reply_cap,
				    size_t *reply_len_out,
				    bool *redact_val_out)
{
	struct mtk_ccci_rpc_arg out_args[MTK_CCCI_RPC_MAX_ARG_NUM];
	u8 words[3][4];
	u8 dtsi_out[MTK_CCCI_RPC_DTSI_OUT_SIZE];
	u8 drdi_resp[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE];
	u32 out_n = 0;
	int ret;

	if (redact_val_out)
		*redact_val_out = false;

	if (!req || !tx_seq_io || !reply_buf || !reply_len_out)
		return -EINVAL;

	memset(out_args, 0, sizeof(out_args));
	memset(words, 0, sizeof(words));

	/*
	 * Bounded kernel-space CCCI_RPC responder derived strictly from
	 * eccci/port/port_rpc.c:602-1191 and eccci/port/port_rpc.h:11-227.
	 * Unimplemented/userspace opcodes return -EOPNOTSUPP rather than guessing.
	 */
	switch (req->op_id) {
	case MTK_CCCI_RPC_OP_GET_TDD_EINT_NUM:
	case MTK_CCCI_RPC_OP_GET_GPIO_NUM: {
		u32 res_val = (u32)MTK_CCCI_RPC_FS_FUNC_FAIL;

		if (req->para_num < 2U ||
		    req->para_num > MTK_CCCI_RPC_MAX_ARG_NUM ||
		    req->args[0].len < 1U) {
			res_val = (u32)MTK_CCCI_RPC_FS_PARAM_ERROR;
		} else if (req->op_id == MTK_CCCI_RPC_OP_GET_GPIO_NUM &&
			   env && env->lookup_gpio_num) {
			u32 gpio_md_val = 0;

			if (env->lookup_gpio_num(env->priv,
						 (const char *)req->args[0].data,
						 req->args[0].len,
						 &gpio_md_val) == 0)
				res_val = gpio_md_val;
		}
		put_unaligned_le32(res_val, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_GET_EMI_CLK_TYPE: {
		u32 res_val = (req->para_num == 0U) ?
			(u32)MTK_CCCI_RPC_FS_FUNC_FAIL :
			(u32)MTK_CCCI_RPC_FS_PARAM_ERROR;

		put_unaligned_le32(res_val, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_args[2].len = 4U;
		out_args[2].data = words[0];
		out_n = 3U;
		break;
	}
	case MTK_CCCI_RPC_OP_GET_EINT_ATTR: {
		int rc = MTK_CCCI_RPC_FS_PARAM_ERROR;
		int attr_val = 0;

		if (req->para_num >= 3U &&
		    req->para_num <= MTK_CCCI_RPC_MAX_ARG_NUM &&
		    req->args[0].len >= 1U && req->args[2].len >= 4U) {
			u32 qtype = get_unaligned_le32(req->args[2].data);

			if (env && env->lookup_eint_attr)
				rc = env->lookup_eint_attr(
					env->priv,
					(const char *)req->args[0].data,
					req->args[0].len, qtype, &attr_val);
			else
				rc = MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
		}
		if (rc == 0) {
			put_unaligned_le32(0U, words[0]);
			put_unaligned_le32((u32)attr_val, words[1]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = 4U;
			out_args[1].data = words[1];
		} else {
			put_unaligned_le32((u32)rc, words[0]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = 4U;
			out_args[1].data = words[0];
		}
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_GET_GPIO_VAL: {
		int gpio_val = MTK_CCCI_RPC_FS_PARAM_ERROR;

		if (req->para_num == 1U && req->args[0].len >= 4U) {
			u32 gpio_num = get_unaligned_le32(req->args[0].data);

			if (env && env->get_gpio_val) {
				int val = 0;

				if (env->get_gpio_val(env->priv, gpio_num,
						      &val) == 0)
					gpio_val = val;
				else
					gpio_val = MTK_CCCI_RPC_FS_FUNC_FAIL;
			} else {
				gpio_val = MTK_CCCI_RPC_FS_FUNC_FAIL;
			}
		}
		put_unaligned_le32((u32)gpio_val, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_CCCI_LHIF_MAP: {
		u32 status = (req->para_num == 1U) ? 0U :
			(u32)MTK_CCCI_RPC_FS_PARAM_ERROR;

		put_unaligned_le32(status, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_DTSI_QUERY: {
		if (req->para_num != 1U ||
		    req->args[0].len != MTK_CCCI_RPC_DTSI_IN_SIZE) {
			put_unaligned_le32((u32)MTK_CCCI_RPC_FS_PARAM_ERROR,
					   words[0]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = 4U;
			out_args[1].data = words[0];
		} else {
			u8 req_type = req->args[0].data[0];
			char prop_name[65];

			memset(dtsi_out, 0x0f, sizeof(dtsi_out));
			memcpy(prop_name, req->args[0].data + 2U, 64U);
			prop_name[64] = '\0';
			if (req_type == MTK_CCCI_RPC_DTSI_REQ_PROP &&
			    env && env->query_dtsi_u32) {
				u32 val = 0;

				if (env->query_dtsi_u32(env->priv, prop_name,
							&val) == 0)
					put_unaligned_le32(val, dtsi_out);
			}
			put_unaligned_le32(0U, words[0]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = MTK_CCCI_RPC_DTSI_OUT_SIZE;
			out_args[1].data = dtsi_out;
		}
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_TRNG: {
		if (req->para_num != 1U) {
			put_unaligned_le32((u32)MTK_CCCI_RPC_FS_PARAM_ERROR,
					   words[0]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = 4U;
			out_args[1].data = words[0];
		} else {
			u32 rnd = 0;

			if (!env || !env->get_trng_u32 ||
			    env->get_trng_u32(env->priv, &rnd) != 0)
				return -EIO;
			if (redact_val_out)
				*redact_val_out = true;
			put_unaligned_le32(0U, words[0]);
			put_unaligned_le32(rnd, words[1]);
			out_args[0].len = 4U;
			out_args[0].data = words[0];
			out_args[1].len = 4U;
			out_args[1].data = words[1];
		}
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_QUERY_CARD_TYPE: {
		u32 i;

		out_n = req->para_num;
		for (i = 0; i < out_n && i < MTK_CCCI_RPC_MAX_ARG_NUM; i++)
			out_args[i] = req->args[i];
		break;
	}
	case MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL: {
		s32 drdi_ret = -1;

		memset(drdi_resp, 0, sizeof(drdi_resp));
		if (!env || !env->handle_amms_drdi)
			return -EOPNOTSUPP;
		if (req->para_num == 1U &&
		    req->args[0].len == MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE &&
		    req->args[0].data) {
			ret = env->handle_amms_drdi(env->priv,
						    req->args[0].data,
						    req->args[0].len,
						    drdi_resp, &drdi_ret);
			if (ret)
				return ret;
		}
		put_unaligned_le32((u32)drdi_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = sizeof(drdi_resp);
		out_args[1].data = drdi_resp;
		out_n = 2U;
		break;
	}
	case MTK_CCCI_RPC_OP_IT:
		put_unaligned_le32(1U, words[0]);
		put_unaligned_le32(0xA5A5U, words[1]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[1];
		out_n = 2U;
		break;
	default:
		return -EOPNOTSUPP;
	}

	ret = mtk_ccci_rpc_build_reply(req, *tx_seq_io, assert_bit,
				       out_args, out_n,
				       reply_buf, reply_cap, reply_len_out);
	if (ret == 0)
		*tx_seq_io = (u16)((*tx_seq_io + 1U) & 0x7fffU);
	return ret;
}

static int mtk_md1_fs_dispatch_open(const struct mtk_ccci_fs_req *req,
				    const struct mtk_md1_fs_env *env,
				    enum mtk_ccci_fs_root_mode root_mode,
				    const char **pclass_label_io,
				    bool *denied_io)
{
	char host_path[MTK_CCCI_FS_PATH_MAX];
	enum mtk_ccci_fs_path_class pcls;
	int path_err = MTK_CCCI_FS_PARAM_ERROR;
	char drv_letter = '\0';
	bool allow_root = (root_mode != MTK_CCCI_FS_ROOT_DENY);
	u32 flags;

	if (req->argc < 2U || req->args[1].len < 4U) {
		*pclass_label_io = "invalid:param";
		return MTK_CCCI_FS_PARAM_ERROR;
	}

	flags = get_unaligned_le32(req->args[1].data);
	pcls = mtk_ccci_fs_classify_wpath_root_mode(
		req->args[0].data, req->args[0].len,
		root_mode, allow_root, &drv_letter,
		host_path, sizeof(host_path), pclass_label_io, &path_err);
	if (pcls == MTK_CCCI_FS_PATH_SCRATCH) {
		s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

		if (!env || !env->scratch) {
			*denied_io = true;
			return MTK_CCCI_FS_ACCESS_DENIED;
		}
		mtk_ccci_scratch_open(env->scratch, drv_letter, host_path,
				      flags, &hval);
		return hval;
	}
	if (pcls == MTK_CCCI_FS_PATH_REAL_RW) {
		s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

		if (env && env->open_file) {
			env->open_file(env->priv, drv_letter, host_path, flags,
				       true, *pclass_label_io, &hval);
			return hval;
		}
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	}
	if (pcls != MTK_CCCI_FS_PATH_ALLOWED_RO) {
		*denied_io = true;
		return path_err;
	}
	if (!(flags & MTK_CCCI_FS_READ_ONLY) ||
	    (flags & (MTK_CCCI_FS_CREATE | MTK_CCCI_FS_CREATE_ALWAYS |
		      MTK_CCCI_FS_OPEN_DIR))) {
		*denied_io = true;
		*pclass_label_io = "allowed-ro:write-flag";
		return MTK_CCCI_FS_ACCESS_DENIED;
	}
	if (req->op_id == MTK_CCCI_FS_OP_OPENHINT)
		return MTK_CCCI_FS_UNSUPPORTED_FUNC;
	if (env && env->open_file) {
		s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

		env->open_file(env->priv, drv_letter, host_path, flags, false,
			       *pclass_label_io, &hval);
		return hval;
	}
	if (env && env->open_ro) {
		s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

		env->open_ro(env->priv, host_path, flags, &hval);
		return hval;
	}
	return MTK_CCCI_FS_FILE_NOT_FOUND;
}

static int mtk_md1_fs_dispatch_mut(const struct mtk_ccci_fs_req *req,
				   const struct mtk_md1_fs_env *env,
				   enum mtk_ccci_fs_root_mode root_mode,
				   const char **pclass_label_io,
				   bool *denied_io)
{
	char rel_a[MTK_CCCI_FS_PATH_MAX], rel_b[MTK_CCCI_FS_PATH_MAX];
	enum mtk_ccci_fs_path_class cls_a, cls_b;
	int err_a = MTK_CCCI_FS_PARAM_ERROR, err_b = MTK_CCCI_FS_PARAM_ERROR;
	char drv_a = '\0', drv_b = '\0';

	if (req->op_id == MTK_CCCI_FS_OP_RENAME ||
	    req->op_id == MTK_CCCI_FS_OP_MOVE) {
		u32 min_argc = (req->op_id == MTK_CCCI_FS_OP_MOVE) ? 3U : 2U;

		if (req->argc < min_argc || req->args[0].len < 2U ||
		    req->args[1].len < 2U ||
		    (req->op_id == MTK_CCCI_FS_OP_MOVE &&
		     req->args[2].len < 4U)) {
			*pclass_label_io = "invalid:param";
			*denied_io = true;
			return MTK_CCCI_FS_PARAM_ERROR;
		}
		cls_a = mtk_ccci_fs_classify_wpath_root_mode(
			req->args[0].data, req->args[0].len, root_mode, false,
			&drv_a, rel_a, sizeof(rel_a), pclass_label_io, &err_a);
		if (cls_a != MTK_CCCI_FS_PATH_SCRATCH &&
		    cls_a != MTK_CCCI_FS_PATH_REAL_RW) {
			*denied_io = true;
			if (cls_a == MTK_CCCI_FS_PATH_ALLOWED_RO) {
				*pclass_label_io = "allowed-ro:write-op";
				return MTK_CCCI_FS_READ_ONLY_ERROR;
			}
			return err_a;
		}
		cls_b = mtk_ccci_fs_classify_wpath_root_mode(
			req->args[1].data, req->args[1].len, root_mode, false,
			&drv_b, rel_b, sizeof(rel_b), pclass_label_io, &err_b);
		if (cls_b != MTK_CCCI_FS_PATH_SCRATCH &&
		    cls_b != MTK_CCCI_FS_PATH_REAL_RW) {
			*denied_io = true;
			if (cls_b == MTK_CCCI_FS_PATH_ALLOWED_RO) {
				*pclass_label_io = "allowed-ro:write-op";
				return MTK_CCCI_FS_READ_ONLY_ERROR;
			}
			return err_b;
		}
		if (cls_a != cls_b) {
			*denied_io = true;
			*pclass_label_io = "cross-root:write-op";
			return MTK_CCCI_FS_ACCESS_DENIED;
		}
		if (cls_a == MTK_CCCI_FS_PATH_SCRATCH) {
			if (!env || !env->scratch) {
				*denied_io = true;
				return MTK_CCCI_FS_ACCESS_DENIED;
			}
			if (req->op_id == MTK_CCCI_FS_OP_RENAME)
				return mtk_ccci_scratch_rename(
					env->scratch, drv_a, rel_a,
					drv_b, rel_b);
			return mtk_ccci_scratch_move(
				env->scratch, drv_a, rel_a, drv_b, rel_b,
				get_unaligned_le32(req->args[2].data));
		}
		if (req->op_id == MTK_CCCI_FS_OP_RENAME)
			return (env && env->rename) ?
				env->rename(env->priv, drv_a, rel_a,
					    drv_b, rel_b) :
				MTK_CCCI_FS_GENERAL_FAILURE;
		return (env && env->move) ?
			env->move(env->priv, drv_a, rel_a, drv_b, rel_b,
				  get_unaligned_le32(req->args[2].data)) :
			MTK_CCCI_FS_GENERAL_FAILURE;
	}

	if (req->argc < 1U || req->args[0].len < 2U ||
	    (req->op_id == MTK_CCCI_FS_OP_XDELETE &&
	     (req->argc < 2U || req->args[1].len < 4U))) {
		*pclass_label_io = "invalid:param";
		*denied_io = true;
		return MTK_CCCI_FS_PARAM_ERROR;
	}

	cls_a = mtk_ccci_fs_classify_wpath_root_mode(
		req->args[0].data, req->args[0].len, root_mode,
		req->op_id == MTK_CCCI_FS_OP_XDELETE,
		&drv_a, rel_a, sizeof(rel_a), pclass_label_io, &err_a);
	if (cls_a != MTK_CCCI_FS_PATH_SCRATCH &&
	    cls_a != MTK_CCCI_FS_PATH_REAL_RW) {
		*denied_io = true;
		if (cls_a == MTK_CCCI_FS_PATH_ALLOWED_RO) {
			*pclass_label_io = "allowed-ro:write-op";
			return MTK_CCCI_FS_READ_ONLY_ERROR;
		}
		return err_a;
	}

	if (cls_a == MTK_CCCI_FS_PATH_SCRATCH) {
		if (!env || !env->scratch) {
			*denied_io = true;
			return MTK_CCCI_FS_ACCESS_DENIED;
		}
		if (req->op_id == MTK_CCCI_FS_OP_CREATEDIR)
			return mtk_ccci_scratch_mkdir(env->scratch, drv_a,
						      rel_a);
		if (req->op_id == MTK_CCCI_FS_OP_REMOVEDIR)
			return mtk_ccci_scratch_rmdir(env->scratch, drv_a,
						      rel_a);
		if (req->op_id == MTK_CCCI_FS_OP_DELETE)
			return mtk_ccci_scratch_unlink(env->scratch, drv_a,
						       rel_a);
		return mtk_ccci_scratch_xdelete(
			env->scratch, drv_a, rel_a,
			get_unaligned_le32(req->args[1].data));
	}

	if (req->op_id == MTK_CCCI_FS_OP_CREATEDIR)
		return (env && env->mkdir) ?
			env->mkdir(env->priv, drv_a, rel_a) :
			MTK_CCCI_FS_GENERAL_FAILURE;
	if (req->op_id == MTK_CCCI_FS_OP_REMOVEDIR)
		return (env && env->rmdir) ?
			env->rmdir(env->priv, drv_a, rel_a) :
			MTK_CCCI_FS_GENERAL_FAILURE;
	if (req->op_id == MTK_CCCI_FS_OP_DELETE)
		return (env && env->unlink) ?
			env->unlink(env->priv, drv_a, rel_a) :
			MTK_CCCI_FS_GENERAL_FAILURE;
	return (env && env->xdelete) ?
		env->xdelete(env->priv, drv_a, rel_a,
			     get_unaligned_le32(req->args[1].data)) :
		MTK_CCCI_FS_GENERAL_FAILURE;
}

/*
 * Compact read/write (0x1022 / 0x1024) matching ccci_fsd.h:417-451 and
 * ccci_fsd.c:2905-3154,3727-3795, strictly confined to Z:/X:/Y:/V: (real RW)
 * and Q: (volatile scratch) when fs_real_roots=1; all other path classes and
 * modes stay denied/RO.
 */
static int mtk_md1_fs_dispatch_cmpt_read(const struct mtk_ccci_fs_req *req,
					 const struct mtk_md1_fs_env *env,
					 bool allow_real, u8 *read_scratch,
					 size_t read_scratch_cap,
					 u8 *cmpt_ret_out, u32 *file_size_out,
					 u32 *act_read_out,
					 const char **pclass_label_io,
					 bool *denied_io)
{
	char host_path[MTK_CCCI_FS_PATH_MAX];
	enum mtk_ccci_fs_path_class pcls = MTK_CCCI_FS_PATH_INVALID;
	const u8 *para;
	u32 opid_map, flag, whence, req_len, ret_bitmap = 0U;
	s32 offset, handle = -1, pos_ret;
	int path_err = MTK_CCCI_FS_PARAM_ERROR;
	bool use_scratch = false, use_allowed_ro = false;
	int fs_ret, rc;
	char drv_letter = '\0';

	*file_size_out = 0U;
	*act_read_out = 0U;

	if (!allow_real) {
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		*pclass_label_io = "cmpt-op";
		if (req->argc >= 1U && req->args[0].len >= 2U)
			mtk_ccci_fs_classify_wpath_ex(req->args[0].data,
						      req->args[0].len,
						      NULL, 0U,
						      pclass_label_io, NULL);
		*denied_io = true;
		goto out_ret;
	}

	if (req->argc < 1U || req->args[0].len < 2U) {
		*pclass_label_io = "invalid:param";
		*denied_io = true;
		fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		goto out_ret;
	}

	pcls = mtk_ccci_fs_classify_wpath_root_mode(
		req->args[0].data, req->args[0].len, MTK_CCCI_FS_ROOT_REAL,
		false, &drv_letter, host_path, sizeof(host_path),
		pclass_label_io, &path_err);
	use_scratch = (pcls == MTK_CCCI_FS_PATH_SCRATCH);
	use_allowed_ro = (pcls == MTK_CCCI_FS_PATH_ALLOWED_RO);
	if (pcls != MTK_CCCI_FS_PATH_REAL_RW && !use_scratch &&
	    !use_allowed_ro) {
		*denied_io = true;
		fs_ret = path_err;
		goto out_ret;
	}
	if (use_scratch && (!env || !env->scratch)) {
		*denied_io = true;
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		goto out_ret;
	}

	if (req->argc < 2U || req->args[1].len < MTK_CCCI_FS_CMPT_PARA_SIZE) {
		if (use_allowed_ro) {
			*denied_io = true;
			fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		} else {
			*pclass_label_io = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		}
		goto out_ret;
	}

	para = req->args[1].data;
	opid_map = get_unaligned_le32(para + 0x00U);
	flag = get_unaligned_le32(para + 0x0cU);
	offset = (s32)get_unaligned_le32(para + 0x14U);
	whence = get_unaligned_le32(para + 0x18U);
	req_len = get_unaligned_le32(para + 0x20U);

	if (use_allowed_ro &&
	    (!(flag & MTK_CCCI_FS_READ_ONLY) ||
	     (flag & (MTK_CCCI_FS_CREATE | MTK_CCCI_FS_CREATE_ALWAYS |
		      MTK_CCCI_FS_OPEN_DIR)))) {
		*denied_io = true;
		*pclass_label_io = "allowed-ro:write-flag";
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		goto out_ret;
	}

	if (!(opid_map & MTK_CCCI_FS_CMPT_OPEN)) {
		fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
		goto out_ret;
	}
	if (use_scratch) {
		rc = mtk_ccci_scratch_open(env->scratch, drv_letter, host_path,
					   flag, &handle);
	} else if (use_allowed_ro && (!env || !env->open_file)) {
		if (!env || !env->open_ro) {
			fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
			goto out_ret;
		}
		rc = env->open_ro(env->priv, host_path, flag, &handle);
	} else {
		if (!env || !env->open_file) {
			fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
			goto out_ret;
		}
		rc = env->open_file(env->priv, drv_letter, host_path, flag,
				    !use_allowed_ro, *pclass_label_io, &handle);
	}
	if (rc != 0 || handle < 0) {
		fs_ret = (handle < 0) ? handle : MTK_CCCI_FS_GENERAL_FAILURE;
		goto out_ret;
	}
	ret_bitmap |= MTK_CCCI_FS_CMPT_OPEN;

	if (opid_map & MTK_CCCI_FS_CMPT_GETFILESIZE) {
		if (use_scratch)
			rc = mtk_ccci_scratch_get_size(env->scratch, (u32)handle,
						       file_size_out);
		else
			rc = env->get_size ?
				env->get_size(env->priv, (u32)handle,
					      file_size_out) :
				MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (rc < 0) {
			fs_ret = rc;
			goto out_close;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_GETFILESIZE;
	}

	if (opid_map & MTK_CCCI_FS_CMPT_SEEK) {
		pos_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (use_scratch)
			mtk_ccci_scratch_seek(env->scratch, (u32)handle, offset,
					      whence, &pos_ret);
		else if (env->seek)
			env->seek(env->priv, (u32)handle, offset, whence,
				  &pos_ret);
		if (pos_ret < 0) {
			fs_ret = pos_ret;
			goto out_close;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_SEEK;
	}

	if (opid_map & MTK_CCCI_FS_CMPT_READ) {
		if (req_len > MTK_CCCI_FS_MAX_DATA_CHUNK ||
		    req_len > read_scratch_cap) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			goto out_close;
		}
		if (req_len > 0U && !read_scratch) {
			fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
			goto out_close;
		}
		if (use_scratch)
			rc = mtk_ccci_scratch_read(env->scratch, (u32)handle,
						   read_scratch, req_len,
						   act_read_out);
		else
			rc = env->read ?
				env->read(env->priv, (u32)handle, read_scratch,
					  req_len, act_read_out) :
				MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (rc < 0 || *act_read_out > req_len) {
			*act_read_out = 0U;
			fs_ret = (rc < 0) ? rc : MTK_CCCI_FS_GENERAL_FAILURE;
			goto out_close;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_READ;
	}

	if (!(opid_map & MTK_CCCI_FS_CMPT_CLOSE)) {
		fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		goto out_close;
	}

	if (use_scratch)
		rc = mtk_ccci_scratch_close(env->scratch, (u32)handle);
	else
		rc = env->close ?
			env->close(env->priv, (u32)handle) :
			MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (rc < 0) {
		fs_ret = rc;
		goto out_ret;
	}
	ret_bitmap |= MTK_CCCI_FS_CMPT_CLOSE;
	fs_ret = MTK_CCCI_FS_NO_ERROR;
	goto out_ret;

out_close:
	if (use_scratch)
		mtk_ccci_scratch_close(env->scratch, (u32)handle);
	else if (env->close)
		env->close(env->priv, (u32)handle);
out_ret:
	put_unaligned_le32(ret_bitmap, cmpt_ret_out);
	put_unaligned_le32((u32)fs_ret, cmpt_ret_out + 4U);
	return fs_ret;
}

static int mtk_md1_fs_dispatch_cmpt_write(const struct mtk_ccci_fs_req *req,
					  const struct mtk_md1_fs_env *env,
					  bool allow_real, u8 *cmpt_ret_out,
					  s32 *handle_ptr_out,
					  u32 *act_write_out,
					  const char **pclass_label_io,
					  bool *denied_io)
{
	char host_path[MTK_CCCI_FS_PATH_MAX];
	enum mtk_ccci_fs_path_class pcls = MTK_CCCI_FS_PATH_INVALID;
	const u8 *para, *wdata = NULL;
	u32 opid_map, flag, whence, req_len, ret_bitmap = 0U;
	s32 offset, in_handle, handle = -1, pos_ret;
	int path_err = MTK_CCCI_FS_PARAM_ERROR;
	bool use_scratch = false;
	int fs_ret, rc;
	char drv_letter = '\0';

	*handle_ptr_out = -1;
	*act_write_out = 0U;

	if (!allow_real) {
		*pclass_label_io = "write-op";
		*denied_io = true;
		fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
		goto out_ret;
	}

	if (req->argc < 1U || req->args[0].len < 2U) {
		*pclass_label_io = "invalid:param";
		*denied_io = true;
		fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		goto out_ret;
	}

	pcls = mtk_ccci_fs_classify_wpath_root_mode(
		req->args[0].data, req->args[0].len, MTK_CCCI_FS_ROOT_REAL,
		false, &drv_letter, host_path, sizeof(host_path),
		pclass_label_io, &path_err);
	use_scratch = (pcls == MTK_CCCI_FS_PATH_SCRATCH);
	if (pcls != MTK_CCCI_FS_PATH_REAL_RW && !use_scratch) {
		*denied_io = true;
		fs_ret = (pcls == MTK_CCCI_FS_PATH_ALLOWED_RO) ?
			 MTK_CCCI_FS_READ_ONLY_ERROR : path_err;
		goto out_ret;
	}
	if (use_scratch && (!env || !env->scratch)) {
		*denied_io = true;
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		goto out_ret;
	}

	if (req->argc < 2U || req->args[1].len < MTK_CCCI_FS_CMPTW_PARA_SIZE) {
		*pclass_label_io = "invalid:param";
		fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		goto out_ret;
	}

	para = req->args[1].data;
	opid_map = get_unaligned_le32(para + 0x00U);
	flag = get_unaligned_le32(para + 0x0cU);
	offset = (s32)get_unaligned_le32(para + 0x10U);
	whence = get_unaligned_le32(para + 0x14U);
	req_len = get_unaligned_le32(para + 0x1cU);
	in_handle = (s32)get_unaligned_le32(para + 0x20U);

	if (opid_map & MTK_CCCI_FS_CMPT_WRITE) {
		if (req_len > MTK_CCCI_FS_MAX_DATA_CHUNK ||
		    (req_len > 0U &&
		     (req->argc < 3U || req_len > req->args[2].len))) {
			*pclass_label_io = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			goto out_ret;
		}
		if (req_len > 0U)
			wdata = req->args[2].data;
	}

	if (in_handle < 0) {
		if (!(opid_map & MTK_CCCI_FS_CMPT_OPEN)) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			goto out_ret;
		}
		if (use_scratch) {
			rc = mtk_ccci_scratch_open(env->scratch, drv_letter,
						   host_path, flag, &handle);
		} else {
			if (!env || !env->open_file) {
				fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
				goto out_ret;
			}
			rc = env->open_file(env->priv, drv_letter, host_path,
					    flag, true, *pclass_label_io,
					    &handle);
		}
		if (rc != 0 || handle < 0) {
			fs_ret = (handle < 0) ? handle :
						MTK_CCCI_FS_GENERAL_FAILURE;
			goto out_ret;
		}
		*handle_ptr_out = handle;
		ret_bitmap |= MTK_CCCI_FS_CMPT_OPEN;
	} else {
		if (use_scratch !=
		    ((u32)in_handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE)) {
			fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			goto out_ret;
		}
		handle = in_handle;
		*handle_ptr_out = handle;
	}

	if (opid_map & MTK_CCCI_FS_CMPT_SEEK) {
		pos_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (use_scratch)
			mtk_ccci_scratch_seek(env->scratch, (u32)handle, offset,
					      whence, &pos_ret);
		else if (env && env->seek)
			env->seek(env->priv, (u32)handle, offset, whence,
				  &pos_ret);
		if (pos_ret < 0) {
			fs_ret = pos_ret;
			goto out_close;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_SEEK;
	}

	if (opid_map & MTK_CCCI_FS_CMPT_WRITE) {
		if (use_scratch)
			rc = mtk_ccci_scratch_write(env->scratch, (u32)handle,
						    wdata, req_len,
						    act_write_out);
		else
			rc = (env && env->write) ?
				env->write(env->priv, (u32)handle, wdata,
					   req_len, act_write_out) :
				MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (rc < 0 || *act_write_out > req_len) {
			*act_write_out = 0U;
			fs_ret = (rc < 0) ? rc : MTK_CCCI_FS_GENERAL_FAILURE;
			goto out_close;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_WRITE;
	}

	if (opid_map & MTK_CCCI_FS_CMPT_CLOSE) {
		if (use_scratch)
			rc = mtk_ccci_scratch_close(env->scratch, (u32)handle);
		else
			rc = (env && env->close) ?
				env->close(env->priv, (u32)handle) :
				MTK_CCCI_FS_INVALID_FILE_HANDLE;
		if (rc < 0) {
			fs_ret = rc;
			goto out_ret;
		}
		ret_bitmap |= MTK_CCCI_FS_CMPT_CLOSE;
	}

	fs_ret = MTK_CCCI_FS_NO_ERROR;
	goto out_ret;

out_close:
	if (use_scratch)
		mtk_ccci_scratch_close(env->scratch, (u32)handle);
	else if (env && env->close)
		env->close(env->priv, (u32)handle);
out_ret:
	put_unaligned_le32(ret_bitmap, cmpt_ret_out);
	put_unaligned_le32((u32)fs_ret, cmpt_ret_out + 4U);
	return fs_ret;
}

static int mtk_md1_fs_dispatch_path_query(
	const struct mtk_ccci_fs_req *req,
	enum mtk_ccci_fs_root_mode root_mode,
	enum mtk_ccci_fs_path_class *pcls_out, char *drv_out,
	char *host_path_out, size_t host_cap,
	const char **pclass_label_io, bool *denied_io)
{
	int path_err = MTK_CCCI_FS_PARAM_ERROR;
	enum mtk_ccci_fs_path_class pcls;

	if (req->argc < 1U || req->args[0].len < 2U) {
		*pclass_label_io = "invalid:param";
		*denied_io = true;
		*pcls_out = MTK_CCCI_FS_PATH_INVALID;
		return MTK_CCCI_FS_PARAM_ERROR;
	}

	pcls = mtk_ccci_fs_classify_wpath_root_mode(
		req->args[0].data, req->args[0].len,
		root_mode, root_mode != MTK_CCCI_FS_ROOT_DENY,
		drv_out, host_path_out, host_cap,
		pclass_label_io, &path_err);
	*pcls_out = pcls;
	if (pcls != MTK_CCCI_FS_PATH_SCRATCH &&
	    pcls != MTK_CCCI_FS_PATH_ALLOWED_RO &&
	    pcls != MTK_CCCI_FS_PATH_REAL_RW) {
		*denied_io = true;
		return path_err;
	}
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_dispatch_fs_req(const struct mtk_ccci_fs_req *req,
				   const struct mtk_md1_fs_env *env,
				   u16 tx_seq, bool assert_bit,
				   u8 *read_scratch, size_t read_scratch_cap,
				   void *reply_buf, size_t reply_cap,
				   size_t *reply_len_out,
				   int *fs_status_out,
				   bool *policy_denied_out,
				   const char **path_class_out)
{
	struct mtk_ccci_rpc_arg out_args[MTK_CCCI_FS_MAX_ARG_NUM];
	u8 words[4][4];
	u8 zero_cmpt_ret[8];
	u8 dos_entry[MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE];
	u8 wname_buf[MTK_CCCI_FS_PATH_MAX * 2U];
	const char *pclass_label = "none";
	enum mtk_ccci_fs_root_mode root_mode;
	bool allow_scratch, allow_real;
	u32 out_n = 0;
	int fs_ret = MTK_CCCI_FS_PARAM_ERROR;
	bool denied = false;

	if (fs_status_out)
		*fs_status_out = fs_ret;
	if (policy_denied_out)
		*policy_denied_out = false;
	if (path_class_out)
		*path_class_out = "none";

	if (!req || !reply_buf || !reply_len_out)
		return -EINVAL;

	allow_scratch = (env && env->scratch);
	allow_real = (env && env->allow_real_roots);
	root_mode = allow_real ? MTK_CCCI_FS_ROOT_REAL :
		    (allow_scratch ? MTK_CCCI_FS_ROOT_SCRATCH :
				     MTK_CCCI_FS_ROOT_DENY);
	memset(out_args, 0, sizeof(out_args));
	memset(words, 0, sizeof(words));
	memset(zero_cmpt_ret, 0, sizeof(zero_cmpt_ret));
	memset(dos_entry, 0, sizeof(dos_entry));
	memset(wname_buf, 0, sizeof(wname_buf));

	/*
	 * Bounded CCCI_FS responder derived from GPL
	 * drivers/misc/mediatek/eemcs/eemcs_fs_ut.c:94-290,1149-1389 and
	 * external/ccci_fsd/ccci_fsd.h:71-286,366-407, ccci_fsd.c:3724-4187.
	 * Default (deny) denies all sensitive roots and mutating ops.
	 * Scratch (fs_scratch_roots=1) serves Z:/X:/Y:/V:/U:/S:/Q: in RAM.
	 * Real (fs_real_roots=1) serves confined Z:/X:/Y:/V: on mounted
	 * /mnt/vendor/{nvdata,protect_f,protect_s} RW + RESTORE and serves Q:
	 * (stock /data/vendor_de/md) in volatile RAM scratch; U:/S:/OTP/
	 * BIN_REGION_ACCESS remain denied.
	 */
	switch (req->op_id) {
	case MTK_CCCI_FS_OP_OPEN:
	case MTK_CCCI_FS_OP_OPENHINT:
		fs_ret = mtk_md1_fs_dispatch_open(req, env, root_mode,
						  &pclass_label, &denied);
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		if (req->op_id == MTK_CCCI_FS_OP_OPENHINT) {
			if (req->argc >= 3U && req->args[2].len >= 8U) {
				out_args[1].len = 8U;
				out_args[1].data = req->args[2].data;
			} else {
				out_args[1].len = 8U;
				out_args[1].data = zero_cmpt_ret;
			}
			out_n = 2U;
		}
		break;
	case MTK_CCCI_FS_OP_GETATTRIBUTES: {
		char host_path[MTK_CCCI_FS_PATH_MAX];
		enum mtk_ccci_fs_path_class pcls = MTK_CCCI_FS_PATH_INVALID;
		char drv_letter = '\0';

		/*
		 * ccci_fsd.c:2021-2064,3964-3972: request passes [FileName],
		 * reply carries [RetVal (4 B)] containing FS_AttrReconv() bits
		 * or a negative FS error code. Path policy matches OPEN.
		 */
		fs_ret = mtk_md1_fs_dispatch_path_query(
			req, root_mode, &pcls, &drv_letter,
			host_path, sizeof(host_path), &pclass_label, &denied);
		if (fs_ret == MTK_CCCI_FS_NO_ERROR) {
			if (pcls == MTK_CCCI_FS_PATH_SCRATCH) {
				if (allow_scratch) {
					fs_ret = mtk_ccci_scratch_get_attr(
						env->scratch, drv_letter,
						host_path);
				} else {
					fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
					denied = true;
				}
			} else if (env && env->get_attributes) {
				fs_ret = env->get_attributes(env->priv,
							     host_path);
			} else {
				fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
			}
		}

		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	}
	case MTK_CCCI_FS_OP_GETFILEDETAIL: {
		char host_path[MTK_CCCI_FS_PATH_MAX];
		u8 file_detail_wire[MTK_CCCI_FS_FILE_DETAIL_SIZE];
		struct mtk_ccci_fs_file_detail detail;
		enum mtk_ccci_fs_path_class pcls = MTK_CCCI_FS_PATH_INVALID;
		char drv_letter = '\0';

		memset(file_detail_wire, 0, sizeof(file_detail_wire));
		memset(&detail, 0, sizeof(detail));

		/*
		 * ccci_fsd.h:285,409-414 and ccci_fsd.c:179-198,2066-2109,
		 * 4170-4179: request passes [FileName], reply carries
		 * [RetVal (4 B), FS_FileDetail (24 B)] with {mtime, atime,
		 * ctime} in LE64 seconds, confined read-only to allowed roots.
		 */
		fs_ret = mtk_md1_fs_dispatch_path_query(
			req, root_mode, &pcls, &drv_letter,
			host_path, sizeof(host_path), &pclass_label, &denied);
		if (fs_ret == MTK_CCCI_FS_NO_ERROR) {
			if (pcls == MTK_CCCI_FS_PATH_SCRATCH) {
				if (allow_scratch) {
					fs_ret = mtk_ccci_scratch_get_file_detail(
						env->scratch, drv_letter,
						host_path, &detail);
				} else {
					fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
					denied = true;
				}
			} else if (env && env->get_file_detail) {
				fs_ret = env->get_file_detail(
					env->priv, host_path, &detail);
			} else {
				fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
			}
			if (fs_ret == MTK_CCCI_FS_NO_ERROR &&
			    mtk_ccci_fs_encode_file_detail(
				    &detail, file_detail_wire,
				    sizeof(file_detail_wire)) != 0) {
				fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
				memset(file_detail_wire, 0,
				       sizeof(file_detail_wire));
			}
		}

		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = MTK_CCCI_FS_FILE_DETAIL_SIZE;
		out_args[1].data = file_detail_wire;
		out_n = 2U;
		break;
	}
	case MTK_CCCI_FS_OP_GETFILESIZE: {
		u32 file_sz = 0U;

		pclass_label = "handle";
		if (req->argc < 1U || req->args[0].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);

			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_get_size(
						env->scratch, handle, &file_sz);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else {
				if (env && env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				if (env && env->get_size)
					fs_ret = env->get_size(env->priv,
							       handle, &file_sz);
				else
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		put_unaligned_le32(file_sz, words[1]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[1];
		out_n = 2U;
		break;
	}
	case MTK_CCCI_FS_OP_SEEK: {
		s32 pos_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;

		pclass_label = "handle";
		if (req->argc < 3U || req->args[0].len < 4U ||
		    req->args[1].len < 4U || req->args[2].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);
			s32 offset = (s32)get_unaligned_le32(req->args[1].data);
			u32 whence = get_unaligned_le32(req->args[2].data);

			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					mtk_ccci_scratch_seek(
						env->scratch, handle, offset,
						whence, &pos_ret);
					fs_ret = pos_ret;
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else {
				if (env && env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				if (env && env->seek) {
					env->seek(env->priv, handle, offset,
						  whence, &pos_ret);
					fs_ret = pos_ret;
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	}
	case MTK_CCCI_FS_OP_READ: {
		u32 read_bytes = 0U;

		pclass_label = "handle";
		if (req->argc < 2U || req->args[0].len < 4U ||
		    req->args[1].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else if (!read_scratch || read_scratch_cap == 0U) {
			fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);
			u32 req_bytes = get_unaligned_le32(req->args[1].data);
			u32 cap_bytes = req_bytes;

			if (cap_bytes > MTK_CCCI_FS_MAX_READ_CHUNK)
				cap_bytes = MTK_CCCI_FS_MAX_READ_CHUNK;
			if (cap_bytes > read_scratch_cap)
				cap_bytes = (u32)read_scratch_cap;

			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_read(
						env->scratch, handle,
						read_scratch, cap_bytes,
						&read_bytes);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else {
				if (env && env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				if (env && env->read)
					fs_ret = env->read(env->priv, handle,
							   read_scratch,
							   cap_bytes,
							   &read_bytes);
				else
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			}
			if (fs_ret < 0 || read_bytes > cap_bytes)
				read_bytes = 0U;
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		put_unaligned_le32(read_bytes, words[1]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[1];
		out_args[2].len = read_bytes;
		out_args[2].data = read_bytes > 0U ? read_scratch : NULL;
		out_n = 3U;
		break;
	}
	case MTK_CCCI_FS_OP_CLOSE: {
		pclass_label = "handle";
		if (req->argc < 1U || req->args[0].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);

			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_close(
						env->scratch, handle);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else {
				if (env && env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				if (env && env->close)
					fs_ret = env->close(env->priv, handle);
				else
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	}
	case MTK_CCCI_FS_OP_CLOSEALL:
		pclass_label = "handle";
		fs_ret = (env && env->close_all) ?
			env->close_all(env->priv) : MTK_CCCI_FS_NO_ERROR;
		if (allow_scratch)
			mtk_ccci_scratch_close_all(env->scratch);
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_GETDISKINFO: {
		u8 disk_info_wire[MTK_CCCI_FS_DISKINFO_SIZE];
		struct mtk_ccci_fs_disk_facts facts;
		const char *host_root = NULL;
		enum mtk_ccci_fs_path_class pcls;
		int path_err = MTK_CCCI_FS_PARAM_ERROR;
		char drv_letter = '\0';

		memset(disk_info_wire, 0, sizeof(disk_info_wire));
		memset(&facts, 0, sizeof(facts));

		/*
		 * ccci_fsd.c:3943-3954: request passes [DriverName, Flag] and
		 * reply always carries [RetVal (4 B), FS_DiskInfo (84 B)].
		 */
		if (req->argc < 2U || req->args[1].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			denied = true;
			pclass_label = "invalid:param";
		} else {
			u32 di_flags = get_unaligned_le32(req->args[1].data);

			pcls = mtk_ccci_fs_classify_disk_name_root_mode(
				req->args[0].data, req->args[0].len,
				root_mode, &drv_letter, &host_root,
				&pclass_label, &path_err);
			if (pcls == MTK_CCCI_FS_PATH_SCRATCH) {
				if (!allow_scratch) {
					fs_ret = MTK_CCCI_FS_DRIVE_NOT_FOUND;
					denied = true;
				} else {
					fs_ret = mtk_ccci_scratch_get_disk_info(
						env->scratch, drv_letter,
						&facts);
					if (fs_ret == MTK_CCCI_FS_NO_ERROR &&
					    mtk_ccci_fs_encode_disk_info(
						    &facts, disk_info_wire,
						    sizeof(disk_info_wire)) != 0) {
						fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
						memset(disk_info_wire, 0,
						       sizeof(disk_info_wire));
					}
				}
			} else if (pcls != MTK_CCCI_FS_PATH_ALLOWED_RO &&
				   pcls != MTK_CCCI_FS_PATH_REAL_RW) {
				fs_ret = path_err;
				denied = true;
			} else {
				if (env && env->get_disk_info) {
					fs_ret = env->get_disk_info(
						env->priv, host_root,
						drv_letter, di_flags, &facts);
					if (fs_ret == MTK_CCCI_FS_NO_ERROR &&
					    mtk_ccci_fs_encode_disk_info(
						    &facts, disk_info_wire,
						    sizeof(disk_info_wire)) != 0) {
						fs_ret = MTK_CCCI_FS_GENERAL_FAILURE;
						memset(disk_info_wire, 0,
						       sizeof(disk_info_wire));
					}
				} else {
					fs_ret = MTK_CCCI_FS_DRIVE_NOT_FOUND;
				}
			}
		}

		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = MTK_CCCI_FS_DISKINFO_SIZE;
		out_args[1].data = disk_info_wire;
		out_n = 2U;
		break;
	}
	case MTK_CCCI_FS_OP_WRITE: {
		u32 written = 0U;

		if (!allow_scratch && !allow_real) {
			denied = true;
			pclass_label = "write-op";
			fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
		} else if (req->argc < 3U || req->args[0].len < 4U ||
			   req->args[2].len < 4U) {
			pclass_label = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);
			u32 num_bytes = get_unaligned_le32(req->args[2].data);

			if (num_bytes > req->args[1].len ||
			    num_bytes > MTK_CCCI_FS_MAX_DATA_CHUNK) {
				pclass_label = "invalid:param";
				fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			} else if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_write(
						env->scratch, handle,
						req->args[1].data,
						num_bytes, &written);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else if (allow_real && env && env->write) {
				if (env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				fs_ret = env->write(env->priv, handle,
						    req->args[1].data,
						    num_bytes, &written);
				if (fs_ret == MTK_CCCI_FS_READ_ONLY_ERROR)
					denied = true;
			} else {
				denied = true;
				pclass_label = "allowed-ro:write-op";
				fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		put_unaligned_le32(written, words[1]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[1];
		out_n = 2U;
		break;
	}
	case MTK_CCCI_FS_OP_CREATEDIR:
	case MTK_CCCI_FS_OP_REMOVEDIR:
	case MTK_CCCI_FS_OP_RENAME:
	case MTK_CCCI_FS_OP_MOVE:
	case MTK_CCCI_FS_OP_DELETE:
	case MTK_CCCI_FS_OP_XDELETE:
		if (!allow_scratch && !allow_real) {
			denied = true;
			pclass_label = "write-op";
			fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
		} else {
			fs_ret = mtk_md1_fs_dispatch_mut(
				req, env, root_mode, &pclass_label, &denied);
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_FINDFIRST: {
		char rel_pat[MTK_CCCI_FS_PATH_MAX];
		enum mtk_ccci_fs_path_class pcls;
		int path_err = MTK_CCCI_FS_PARAM_ERROR;
		size_t wname_bytes = 0U;
		char drv_letter = '\0';

		if (!allow_scratch && !allow_real)
			return -EOPNOTSUPP;

		if (req->argc < 4U || req->args[0].len < 2U ||
		    req->args[1].len < 1U || req->args[2].len < 1U ||
		    req->args[3].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			pclass_label = "invalid:param";
		} else {
			u8 attr = req->args[1].data[0];
			u8 attr_mask = req->args[2].data[0];
			u32 max_chars = get_unaligned_le32(req->args[3].data);

			if (max_chars > MTK_CCCI_FS_PATH_MAX)
				max_chars = MTK_CCCI_FS_PATH_MAX;
			pcls = mtk_ccci_fs_classify_wpath_root_mode(
				req->args[0].data, req->args[0].len, root_mode,
				false, &drv_letter, rel_pat, sizeof(rel_pat),
				&pclass_label, &path_err);
			if (pcls == MTK_CCCI_FS_PATH_SCRATCH) {
				s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

				if (!allow_scratch) {
					fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
					denied = true;
				} else {
					mtk_ccci_scratch_find_first(
						env->scratch, drv_letter,
						rel_pat, attr, attr_mask,
						max_chars, dos_entry,
						sizeof(dos_entry), wname_buf,
						sizeof(wname_buf),
						&wname_bytes, &hval);
					fs_ret = hval;
				}
			} else if (pcls == MTK_CCCI_FS_PATH_REAL_RW ||
				   pcls == MTK_CCCI_FS_PATH_ALLOWED_RO) {
				s32 hval = MTK_CCCI_FS_GENERAL_FAILURE;

				if (env && env->find_first) {
					env->find_first(
						env->priv, drv_letter, rel_pat,
						attr, attr_mask, max_chars,
						dos_entry, sizeof(dos_entry),
						wname_buf, sizeof(wname_buf),
						&wname_bytes, pclass_label,
						&hval);
					fs_ret = hval;
				} else {
					fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
				}
			} else {
				fs_ret = path_err;
				denied = true;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE;
		out_args[1].data = dos_entry;
		out_args[2].len = (u32)wname_bytes;
		out_args[2].data = wname_bytes > 0U ? wname_buf : NULL;
		out_n = 3U;
		break;
	}
	case MTK_CCCI_FS_OP_FINDNEXT: {
		size_t wname_bytes = 0U;

		if (!allow_scratch && !allow_real)
			return -EOPNOTSUPP;

		pclass_label = "handle";
		if (req->argc < 2U || req->args[0].len < 4U ||
		    req->args[1].len < 4U) {
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
			pclass_label = "invalid:param";
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);
			u32 max_chars = get_unaligned_le32(req->args[1].data);

			if (max_chars > MTK_CCCI_FS_PATH_MAX)
				max_chars = MTK_CCCI_FS_PATH_MAX;
			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_find_next(
						env->scratch, handle, max_chars,
						dos_entry, sizeof(dos_entry),
						wname_buf, sizeof(wname_buf),
						&wname_bytes);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else if (allow_real && env && env->find_next) {
				if (env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				fs_ret = env->find_next(
					env->priv, handle, max_chars,
					dos_entry, sizeof(dos_entry),
					wname_buf, sizeof(wname_buf),
					&wname_bytes);
			} else {
				fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE;
		out_args[1].data = dos_entry;
		out_args[2].len = (u32)wname_bytes;
		out_args[2].data = wname_bytes > 0U ? wname_buf : NULL;
		out_n = 3U;
		break;
	}
	case MTK_CCCI_FS_OP_FINDCLOSE:
		if (!allow_scratch && !allow_real) {
			pclass_label = "unsupported";
			fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
		} else if (req->argc < 1U || req->args[0].len < 4U) {
			pclass_label = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 handle = get_unaligned_le32(req->args[0].data);

			if (handle >= MTK_CCCI_FS_HANDLE_SCRATCH_BASE) {
				if (allow_scratch) {
					pclass_label = mtk_ccci_scratch_handle_class(
						env->scratch, handle);
					fs_ret = mtk_ccci_scratch_find_close(
						env->scratch, handle);
				} else {
					fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
				}
			} else if (allow_real && env && env->find_close) {
				if (env->handle_class)
					pclass_label = env->handle_class(
						env->priv, handle);
				fs_ret = env->find_close(env->priv, handle);
			} else {
				fs_ret = MTK_CCCI_FS_INVALID_FILE_HANDLE;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_GETDRIVE:
		if (!allow_scratch && !allow_real) {
			pclass_label = "unsupported";
			fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
		} else if (req->argc < 3U || req->args[0].len < 4U ||
			   req->args[1].len < 4U || req->args[2].len < 4U) {
			pclass_label = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 dtype = get_unaligned_le32(req->args[0].data);
			u32 serial = get_unaligned_le32(req->args[1].data);
			u32 alt = get_unaligned_le32(req->args[2].data);

			pclass_label = allow_real ? "real:z" : "scratch:z";
			if (dtype == MTK_CCCI_FS_DRIVE_I_SYSTEM &&
			    serial >= 1U && serial <= 2U &&
			    (alt == MTK_CCCI_FS_NO_ALT_DRIVE ||
			     !(alt & MTK_CCCI_FS_NO_ALT_DRIVE)) &&
			    (alt == MTK_CCCI_FS_ONLY_ALT_SERIAL ||
			     !(alt & MTK_CCCI_FS_ONLY_ALT_SERIAL)))
				fs_ret = 'Z';
			else
				fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_GETCLUSTERSIZE:
		if (!allow_scratch && !allow_real) {
			pclass_label = "unsupported";
			fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
		} else if (req->argc < 1U || req->args[0].len < 4U) {
			pclass_label = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			u32 drv_idx = get_unaligned_le32(req->args[0].data);
			char drv_c = (drv_idx <= 0x7fU) ? (char)drv_idx : '\0';
			const char *real_lbl = (allow_real && drv_c) ?
				mtk_ccci_real_drive_label(drv_c) : NULL;
			const char *scratch_lbl = (allow_scratch && drv_c) ?
				mtk_ccci_scratch_drive_label(drv_c) : NULL;

			if (real_lbl) {
				if (drv_c >= 'a' && drv_c <= 'z')
					drv_c = (char)(drv_c - ('a' - 'A'));
				pclass_label = real_lbl;
				fs_ret = (env && env->get_cluster_size) ?
					env->get_cluster_size(env->priv, drv_c,
							      NULL) :
					(int)MTK_CCCI_SCRATCH_BLK_SIZE;
			} else if (scratch_lbl &&
				   (!allow_real || drv_c == 'Q' ||
				    drv_c == 'q')) {
				pclass_label = scratch_lbl;
				fs_ret = (int)MTK_CCCI_SCRATCH_BLK_SIZE;
			} else if (drv_idx == 'U' || drv_idx == 'S' ||
				   drv_idx == 'u' || drv_idx == 's' ||
				   (allow_real &&
				    (drv_idx == 'Q' || drv_idx == 'q'))) {
				denied = true;
				pclass_label = "sensitive:cluster";
				fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
			} else if (drv_idx == 'R' || drv_idx == 'T' ||
				   drv_idx == 'W' || drv_idx == 'r' ||
				   drv_idx == 't' || drv_idx == 'w') {
				pclass_label = "unsupported";
				fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
			} else {
				pclass_label = "unknown-drive";
				fs_ret = MTK_CCCI_FS_DRIVE_NOT_FOUND;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_CLEARDISKFLAG:
	case MTK_CCCI_FS_OP_SETDISKFLAG:
		if (allow_real) {
			pclass_label = "real:noop";
			fs_ret = MTK_CCCI_FS_NO_ERROR;
		} else {
			denied = true;
			pclass_label = "write-op";
			fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_OTP_WRITE:
	case MTK_CCCI_FS_OP_OTP_LOCK:
		denied = true;
		pclass_label = "write-op";
		fs_ret = MTK_CCCI_FS_READ_ONLY_ERROR;
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_RESTORE:
		if (!allow_real) {
			denied = true;
			pclass_label = "restore-op";
			fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		} else if (req->argc < 1U || req->args[0].len < 2U) {
			pclass_label = "invalid:param";
			fs_ret = MTK_CCCI_FS_PARAM_ERROR;
		} else {
			char host_path[MTK_CCCI_FS_PATH_MAX];
			enum mtk_ccci_fs_path_class pcls;
			int path_err = MTK_CCCI_FS_PARAM_ERROR;
			char drv_letter = '\0';

			pcls = mtk_ccci_fs_classify_wpath_root_mode(
				req->args[0].data, req->args[0].len,
				MTK_CCCI_FS_ROOT_REAL, false, &drv_letter,
				host_path, sizeof(host_path),
				&pclass_label, &path_err);
			if (pcls != MTK_CCCI_FS_PATH_REAL_RW) {
				denied = true;
				fs_ret = (pcls == MTK_CCCI_FS_PATH_SCRATCH) ?
					 MTK_CCCI_FS_ACCESS_DENIED : path_err;
			} else if (env && env->restore_file) {
				fs_ret = env->restore_file(env->priv,
							   drv_letter,
							   host_path);
			} else {
				fs_ret = MTK_CCCI_FS_FILE_NOT_FOUND;
			}
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_BIN_REGION_ACCESS:
		denied = true;
		pclass_label = "restore-op";
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_OTP_READ:
	case MTK_CCCI_FS_OP_OTP_QUERYLEN:
		denied = true;
		pclass_label = "otp-op";
		fs_ret = MTK_CCCI_FS_ACCESS_DENIED;
		put_unaligned_le32((u32)fs_ret, words[0]);
		put_unaligned_le32(0U, words[1]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_args[1].len = 4U;
		out_args[1].data = words[1];
		out_n = 2U;
		break;
	case MTK_CCCI_FS_OP_CMPT_READ: {
		u32 file_sz = 0U, act_read = 0U;

		fs_ret = mtk_md1_fs_dispatch_cmpt_read(
			req, env, allow_real, read_scratch, read_scratch_cap,
			zero_cmpt_ret, &file_sz, &act_read, &pclass_label,
			&denied);
		put_unaligned_le32(file_sz, words[0]);
		put_unaligned_le32(act_read, words[1]);
		out_args[0].len = 8U;
		out_args[0].data = zero_cmpt_ret;
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_args[2].len = 4U;
		out_args[2].data = words[1];
		out_args[3].len = act_read;
		out_args[3].data = act_read > 0U ? read_scratch : NULL;
		out_n = 4U;
		break;
	}
	case MTK_CCCI_FS_OP_CMPT_WRITE: {
		s32 handle_ptr = -1;
		u32 act_write = 0U;

		fs_ret = mtk_md1_fs_dispatch_cmpt_write(
			req, env, allow_real, zero_cmpt_ret, &handle_ptr,
			&act_write, &pclass_label, &denied);
		put_unaligned_le32((u32)handle_ptr, words[0]);
		put_unaligned_le32(act_write, words[1]);
		out_args[0].len = 8U;
		out_args[0].data = zero_cmpt_ret;
		out_args[1].len = 4U;
		out_args[1].data = words[0];
		out_args[2].len = 4U;
		out_args[2].data = words[1];
		out_n = 3U;
		break;
	}
	case MTK_CCCI_FS_OP_LOCKFAT:
	case MTK_CCCI_FS_OP_UNLOCKALL:
		if (allow_real) {
			pclass_label = "real:noop";
			fs_ret = MTK_CCCI_FS_NO_ERROR;
		} else {
			pclass_label = "unsupported";
			fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
		}
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	case MTK_CCCI_FS_OP_GETFOLDERSIZE:
	case MTK_CCCI_FS_OP_COUNT:
		pclass_label = "unsupported";
		fs_ret = MTK_CCCI_FS_UNSUPPORTED_FUNC;
		put_unaligned_le32((u32)fs_ret, words[0]);
		out_args[0].len = 4U;
		out_args[0].data = words[0];
		out_n = 1U;
		break;
	default:
		return -EOPNOTSUPP;
	}

	if (fs_status_out)
		*fs_status_out = fs_ret;
	if (policy_denied_out)
		*policy_denied_out = denied;
	if (path_class_out)
		*path_class_out = pclass_label;

	if (reply_cap > MTK_CCCI_FS_MAX_PKT_SIZE)
		return mtk_ccci_fs_build_reply_full(req, tx_seq, assert_bit,
						    out_args, out_n,
						    reply_buf, reply_cap,
						    reply_len_out);
	return mtk_ccci_fs_build_reply(req, tx_seq, assert_bit,
				       out_args, out_n,
				       reply_buf, reply_cap,
				       reply_len_out);
}

static int mtk_md1_handle_q4_fs(struct mtk_md1_q4_fs_io *io,
				u32 *handled_out, bool *policy_stop_out)
{
	u32 i, handled = 0;
	int rc = 0;

	if (handled_out)
		*handled_out = 0;
	if (policy_stop_out)
		*policy_stop_out = false;

	if (!io || !io->q4_rb || !io->fs_env || !io->rx_pkt_buf ||
	    !io->reply_buf || !io->tx_frag_buf || !io->tx_seq_io ||
	    !io->handled_cnt_io || !io->denied_cnt_io || !io->send_q4)
		return -EINVAL;

	io->err_stage = MTK_MD1_Q4_ERR_NONE;
	io->err_len = 0;

	for (i = 0; i < io->max_poll_pkts; i++) {
		struct mtk_ccci_fs_req req;
		const char *path_class = NULL;
		const u8 *full_req = NULL;
		size_t pkt_len = 0, full_len = 0, reply_len = 0, frag_len = 0;
		int fs_status = 0, frag_more;
		u32 tx_off, tx_frags = 0U;
		u16 first_tx_seq = *io->tx_seq_io;
		u16 last_tx_seq = first_tx_seq;
		bool denied = false;

		if (!io->rx_slots) {
			rc = -ENOMEM;
			break;
		}

		rc = mtk_ccci_ringbuf_dequeue_rx(io->q4_rb, io->q4_span,
						 io->rx_pkt_buf, io->rx_pkt_cap,
						 &pkt_len);
		if (rc == -EAGAIN) {
			rc = 0;
			break;
		}
		if (rc) {
			io->err_stage = MTK_MD1_Q4_ERR_DEQUEUE;
			break;
		}

		io->fs_observed = true;
		rc = mtk_ccci_fs_rx_feed(io->rx_slots, io->rx_pkt_buf, pkt_len,
					 &full_req, &full_len);
		if (rc == -EAGAIN) {
			rc = 0;
			continue;
		}
		if (rc) {
			io->err_stage = MTK_MD1_Q4_ERR_REASSEMBLE;
			io->err_len = pkt_len;
			break;
		}

		rc = mtk_ccci_fs_parse_req_full(full_req, full_len, &req);
		if (rc) {
			io->err_stage = MTK_MD1_Q4_ERR_PARSE;
			io->err_len = full_len;
			break;
		}

		io->last_fs_op = req.op_id;
		rc = mtk_md1_dispatch_fs_req(&req, io->fs_env, *io->tx_seq_io,
					     io->assert_bit, io->read_buf,
					     io->read_cap, io->reply_buf,
					     io->reply_cap, &reply_len,
					     &fs_status, &denied, &path_class);
		if (rc) {
			io->err_stage = MTK_MD1_Q4_ERR_DISPATCH;
			break;
		}

		io->last_fs_status = fs_status;
		tx_off = 0U;
		do {
			u16 frag_seq = *io->tx_seq_io;

			frag_more = mtk_ccci_fs_next_tx_frag(
				io->reply_buf, reply_len, &tx_off,
				io->tx_seq_io, io->tx_frag_buf,
				io->tx_frag_cap, &frag_len);
			if (frag_more < 0) {
				rc = frag_more;
				io->err_stage = MTK_MD1_Q4_ERR_TX_FRAG;
				break;
			}
			rc = mtk_ccci_ringbuf_enqueue_tx(
				io->q4_rb, io->q4_span,
				io->tx_frag_buf, frag_len);
			if (rc) {
				io->err_stage = MTK_MD1_Q4_ERR_TX_ENQUEUE;
				break;
			}
			tx_frags++;
			last_tx_seq = frag_seq;

			rc = io->send_q4(io->priv);
			if (rc) {
				io->err_stage = MTK_MD1_Q4_ERR_CCIF_SEND;
				break;
			}
		} while (frag_more > 0);
		if (rc)
			break;

		handled++;
		(*io->handled_cnt_io)++;
		if (denied)
			(*io->denied_cnt_io)++;
		if (io->on_fs_done)
			io->on_fs_done(io->priv, *io->handled_cnt_io, full_len,
				       &req, fs_status, reply_len, path_class,
				       denied, tx_frags, first_tx_seq,
				       last_tx_seq);
		if (denied && *io->denied_cnt_io >= io->max_denied_pkts) {
			if (policy_stop_out)
				*policy_stop_out = true;
			break;
		}
	}

	if (handled_out)
		*handled_out = handled;
	return rc;
}

static int mtk_md1_q5_find_port_by_rx_ch(const struct mtk_md1_q5_io *io,
					  u16 rx_ch)
{
	const struct mtk_ccci_q5_port_cfg *cfg;
	size_t i;

	cfg = mtk_ccci_q5_port_by_rx_ch(rx_ch);
	if (!cfg || !io || !io->ports)
		return -1;

	for (i = 0U; i < io->port_cnt; i++) {
		if (io->ports[i].cfg == cfg ||
		    (io->ports[i].cfg && io->ports[i].cfg->rx_ch == rx_ch))
			return (int)i;
	}
	return -1;
}

static int mtk_md1_q5_drain_rx(struct mtk_md1_q5_io *io, u32 *handled_out)
{
	u32 i, limit, handled = 0U;
	int rc = 0;

	if (handled_out)
		*handled_out = 0U;
	if (!io || !io->q5_rb || !io->rx_pkt_buf || !io->ports ||
	    !io->deliver_rx)
		return -EINVAL;

	io->err_stage = MTK_MD1_Q5_ERR_NONE;
	io->err_ch = 0U;
	limit = io->max_rx_pkts ? io->max_rx_pkts : 64U;

	for (i = 0U; i < limit; i++) {
		struct mtk_md1_q5_port_io_state *ps;
		const u8 *payload = NULL;
		size_t pkt_len = 0U, payload_len = 0U;
		u16 rx_ch = 0U, rx_seq = 0U;
		bool assert_bit = false;
		bool is_open;
		int idx;

		rc = mtk_ccci_ringbuf_dequeue_rx(io->q5_rb, io->q5_span,
						 io->rx_pkt_buf,
						 io->rx_pkt_cap, &pkt_len);
		if (rc == -EAGAIN) {
			rc = 0;
			break;
		}
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_DEQUEUE;
			break;
		}

		rc = mtk_ccci_parse_port_rx_pkt(io->rx_pkt_buf, pkt_len,
						&rx_ch, &rx_seq, &assert_bit,
						&payload, &payload_len);
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_PARSE;
			break;
		}

		idx = mtk_md1_q5_find_port_by_rx_ch(io, rx_ch);
		if (idx < 0) {
			io->unhandled_ch_cnt++;
			if (io->unhandled_ch_cnt <= MD1_Q5_CH_SEEN_MAX)
				io->ch_seen[io->unhandled_ch_cnt - 1U] = rx_ch;
			handled++;
			continue;
		}

		ps = &io->ports[idx];
		is_open = io->is_port_open ?
			  io->is_port_open(io->priv, (size_t)idx) : ps->open;
		if (!is_open && !ps->cfg->allow_rx_when_closed) {
			ps->rx_drop_cnt++;
			handled++;
			continue;
		}
		if (!is_open &&
		    ps->preopen_rx_cnt >= MTK_CCCI_CHAR_MAX_QUEUE_LEN) {
			ps->rx_drop_cnt++;
			handled++;
			continue;
		}

		rc = io->deliver_rx(io->priv, (size_t)idx, payload, payload_len,
				    is_open);
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_DELIVER;
			io->err_ch = rx_ch;
			break;
		}

		if (!is_open)
			ps->preopen_rx_cnt++;
		ps->rx_pkts++;
		ps->rx_bytes += payload_len;
		handled++;
	}

	if (handled_out)
		*handled_out = handled;
	return rc;
}

static int mtk_md1_q5_send_payload(struct mtk_md1_q5_io *io, size_t port_idx,
				   const u8 *payload, size_t payload_len,
				   bool assert_bit)
{
	struct mtk_md1_q5_port_io_state *ps;
	size_t off = 0U;
	int rc;

	if (!io || !io->q5_rb || !io->tx_pkt_buf || !io->ports || !io->send_q5)
		return -EINVAL;
	if (port_idx >= io->port_cnt || !payload || !payload_len)
		return -EINVAL;

	ps = &io->ports[port_idx];
	if (!ps->cfg)
		return -EINVAL;

	io->err_stage = MTK_MD1_Q5_ERR_NONE;
	io->err_ch = ps->cfg->tx_ch;

	while (off < payload_len) {
		size_t chunk = payload_len - off;
		size_t pkt_len = 0U;

		if (chunk > MTK_CCCI_DEFAULT_NET_MTU)
			chunk = MTK_CCCI_DEFAULT_NET_MTU;

		rc = mtk_ccci_build_port_tx_pkt(ps->cfg->tx_ch, ps->tx_seq,
						assert_bit, payload + off,
						chunk, io->tx_pkt_buf,
						io->tx_pkt_cap, &pkt_len);
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_BUILD_TX;
			return rc;
		}

		rc = mtk_ccci_ringbuf_enqueue_tx(io->q5_rb, io->q5_span,
						 io->tx_pkt_buf, pkt_len);
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_TX_ENQUEUE;
			return rc;
		}

		ps->tx_seq++;
		ps->tx_pkts++;
		ps->tx_bytes += chunk;
		off += chunk;

		rc = io->send_q5(io->priv);
		if (rc < 0) {
			io->err_stage = MTK_MD1_Q5_ERR_CCIF_SEND;
			return rc;
		}
	}

	return 0;
}

/*
 * Q1 multiplexes non-RPC channels (e.g., CCCI_MD_DIRC_RX=200 / ccci_0_200,
 * beryl-u-oss port_cfg.c:456) alongside CCCI_RPC_RX=32. Classify Q1 packets
 * by header channel so ccci_hif_ccif.c:995-1065 + port_proxy.c:1468-1510
 * drop semantics apply cleanly instead of aborting Q1 RX draining.
 */
static int mtk_md1_q1_classify_rx(const void *pkt, size_t pkt_len,
				    u16 *rx_ch_out, u16 *rx_seq_out,
				    bool *is_rpc_out)
{
	const u8 *p = pkt;
	u32 w2;
	u16 ch, seq;

	if (is_rpc_out)
		*is_rpc_out = false;
	if (!pkt || pkt_len < MTK_CCCI_HDR_SIZE)
		return -EPROTO;

	w2 = get_unaligned_le32(p + 0x08);
	ch = (u16)(w2 & MTK_CCCI_HDR_CH_MASK);
	seq = (u16)((w2 & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT);
	if (rx_ch_out)
		*rx_ch_out = ch;
	if (rx_seq_out)
		*rx_seq_out = seq;
	if (is_rpc_out)
		*is_rpc_out = (ch == MTK_CCCI_CH_RPC_RX);
	return 0;
}

static int
mtk_md1_format_phy_cap_indicators(const struct mtk_md1_lk_layout *layout,
				  char *buf, size_t buf_sz)
{
	const struct mtk_md1_smem_entry_info *smem;

	if (!layout || !buf || !buf_sz)
		return -EINVAL;

	smem = &layout->nc_smem[MTK_SMEM_USER_RAW_PHY_CAP];
	return snprintf(buf, buf_sz,
			"md1_sib_info=(tag=%d,nz=%d,size=%u) md1_phy_cap=(tag=%d,size=%u) smem_phy_cap=(valid=%d,size=%u)",
			layout->has_sib_tag, layout->has_sib_size,
			layout->sib_size, layout->has_phy_cap_tag,
			layout->phy_cap_size, smem->valid, smem->size);
}
/* END_HOST_TESTABLE_HS_INTEGRATION_FUNCS */

static int parse_lk_layout(struct device *dev, struct device_node *md_np,
			   struct mtk_md1_lk_layout *layout)
{
	char phy_buf[160];
	struct device_node *chosen;
	const struct lk_modem_info_v2 *info;
	const void *atag_boot;
	struct timespec64 ts;
	u64 mem_addr, mem_size;
	u32 ver, tag_num;
	void *tags_va;
	int prop_len = 0, atag_len = 0;
	int ret;

	info = of_get_property(md_np, "ccci,modem_info_v2", &prop_len);
	if (!info || prop_len < sizeof(*info)) {
		dev_err(dev, "missing/short ccci,modem_info_v2 (len=%d)\n", prop_len);
		return -EINVAL;
	}

	mem_addr = le64_to_cpu(info->tag_mem_addr);
	mem_size = le64_to_cpu(info->tag_mem_size);
	ver = le32_to_cpu(info->version);
	tag_num = le32_to_cpu(info->tag_num);

	if (ver != LK_TAG_VERSION_V3 || tag_num == 0 || tag_num > LK_TAG_MAX_NUM ||
	    mem_size < MD1_LK_TAG_HDR_BYTES || mem_size > SZ_1M) {
		dev_err(dev, "invalid LK tag header: ver=%u num=%u addr=0x%llx sz=0x%llx\n",
			ver, tag_num, mem_addr, mem_size);
		return -EINVAL;
	}

	tags_va = memremap(mem_addr, mem_size, MEMREMAP_WB);
	if (!tags_va)
		return -ENOMEM;

	ret = mtk_md1_parse_lk_layout_buf(tags_va, (size_t)mem_size, tag_num,
					  layout);
	if (ret) {
		u32 p0 = 0, i;
		const u8 *b = tags_va;

		dev_err(dev,
			"failed to parse LK SMEM layout (%d): addr=0x%llx sz=%llu num=%u has_nc=%d has_c=%d ccism=(%d,%u)\n",
			ret, mem_addr, mem_size, tag_num, layout->has_nc_layout,
			layout->has_c_layout,
			layout->nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].valid,
			layout->nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].size);
		for (i = 0; i < tag_num && p0 + MD1_LK_TAG_HDR_BYTES <= mem_size; i++) {
			u32 doff = get_unaligned_le32(b + p0 + MD1_LK_TAG_NAME_MAX);
			u32 dsz = get_unaligned_le32(b + p0 + MD1_LK_TAG_NAME_MAX + 4U);
			u32 noff = get_unaligned_le32(b + p0 + MD1_LK_TAG_NAME_MAX + 8U);

			dev_err(dev, "  tag[%u] off=%u name='%.32s' doff=%u dsz=%u noff=%u\n",
				i, p0, (const char *)(b + p0), doff, dsz, noff);
			if (noff <= p0)
				break;
			p0 = noff;
		}
		memunmap(tags_va);
		return ret;
	}
	memunmap(tags_va);

	chosen = of_find_node_by_path("/chosen");
	atag_boot = chosen ? of_get_property(chosen, "atag,boot", &atag_len) : NULL;
	mtk_md1_apply_dt_and_gen97_defaults(atag_boot,
					     atag_len > 0 ? (size_t)atag_len : 0,
					     layout);
	of_node_put(chosen);

	ktime_get_real_ts64(&ts);
	layout->has_unix_time = true;
	layout->unix_sec = (u64)ts.tv_sec;
	layout->tz_min = (u32)sys_tz.tz_minuteswest;
	layout->dst_time = 0;
	layout->has_random_seed = true;
	layout->random_seed = get_random_u32();

	dev_info(dev,
		 "LK+DT layout: bank0=(%d,0x%llx,0x%x) bank4_c=(%d,0x%llx->0x%x,0x%x) md_img=(%d,0x%x,0x%x) boot_id=(%d,0x%x,attr=0x%x) sbp=(%d,0x%x,wm=0x%x) c2k=(%d,0x%x) mtee=(%d,%u)\n",
		 layout->has_bank0_size,
		 (unsigned long long)layout->md_bank0_base, layout->bank0_size,
		 layout->has_bank4_c,
		 (unsigned long long)layout->bank4_c_ap_phy,
		 layout->bank4_c_md_phy, layout->bank4_c_size,
		 layout->has_md_img_info, layout->md_img_md_phy,
		 layout->md_img_size, layout->has_booting_start_id,
		 layout->booting_start_id, layout->boot_attributes,
		 layout->has_sbp_code, layout->sbp_code, layout->wm_id,
		 layout->has_c2k_flags, layout->c2k_flags,
		 layout->has_mtee_enabled, layout->mtee_enabled);

	if (mtk_md1_format_phy_cap_indicators(layout, phy_buf,
					      sizeof(phy_buf)) >= 0)
		dev_info(dev, "MD1 PHY_CAPTURE indicators: %s\n", phy_buf);

	return 0;
}

static void snapshot_ccif_sram(struct mtk_md1_boot *ctx)
{
	u32 i;

	if (!ctx->hs1_captured) {
		for (i = 0; i < CCIF_HS1_MAX_WORDS; i++) {
			u32 w = readl(ctx->ap_ccif + CCIF_SRAM_BASE + i * 4);

			put_unaligned_le32(w, ctx->hs1_buf + i * 4);
		}
		if (mtk_ccci_classify_ctrl_msg(ctx->hs1_buf,
					       sizeof(ctx->hs1_buf)) ==
		    MTK_CCCI_CTRL_HS1)
			ctx->hs1_captured = true;
	}
}

static irqreturn_t mtk_md1_ccif_irq0(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	struct workqueue_struct *q5_wq = NULL;
	struct workqueue_struct *post_hs3_wq = NULL;
	bool sched_q5 = false;
	bool sched_post_hs3 = false;
	unsigned long flags;
	u32 rchnum;

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	ctx->irq0_cnt++;
	ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx);
	if (rchnum & 0xffffU)
		writel(rchnum & 0xffffU, ctx->ap_ccif + CCIF_ACK);
	if (ctx->q5_active && !ctx->q5_tearing_down) {
		if ((rchnum & BIT(MTK_CCIF_D2H_RINGQ5)) && ctx->q5_wq) {
			q5_wq = ctx->q5_wq;
			sched_q5 = true;
		}
		if (ctx->post_hs3_active && ctx->post_hs3_wq &&
		    (rchnum & (BIT(MTK_CCIF_D2H_RINGQ0) |
			       BIT(MTK_CCIF_D2H_RINGQ1) |
			       BIT(MTK_CCIF_D2H_RINGQ4)))) {
			post_hs3_wq = ctx->post_hs3_wq;
			sched_post_hs3 = true;
		}
	}
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (sched_q5)
		queue_work(q5_wq, &ctx->q5_rx_work);
	if (sched_post_hs3)
		queue_work(post_hs3_wq, &ctx->post_hs3_work);
	wake_up(&ctx->hs1_wq);
	return IRQ_HANDLED;
}

static irqreturn_t mtk_md1_ccif_irq1(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	struct workqueue_struct *post_hs3_wq = NULL;
	bool sched_ee = false;
	unsigned long flags;
	u32 rchnum;

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	ctx->irq1_cnt++;
	ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx);
	if (rchnum & 0x7fff8000U)
		writel(rchnum & 0x7fff8000U, ctx->ap_ccif + CCIF_ACK);
	/*
	 * Match beryl-u-oss eccci/hif/ccci_hif_ccif.c:1962-1983
	 * (md_cd_ccif_isr -> md_fsm_exp_info): dispatch D2H_EXCEPTION_INIT
	 * and AP_MD_SEQ_ERROR even after HS3_READY so post-HS3 MD1 exceptions
	 * are recorded and dumped instead of silently swallowed.
	 */
	if ((rchnum & CCIF_EX_CH_MASK) && ctx->post_hs3_active &&
	    !ctx->q5_tearing_down && ctx->post_hs3_wq) {
		post_hs3_wq = ctx->post_hs3_wq;
		sched_ee = true;
	}
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (sched_ee)
		queue_work(post_hs3_wq, &ctx->post_hs3_ee_work);
	wake_up(&ctx->hs1_wq);
	return IRQ_HANDLED;
}

static irqreturn_t mtk_md1_wdt_irq(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	unsigned long flags;

	/* Mirror stock ccci_md_all.ko: disable edge-triggered WDT IRQ in ISR */
	disable_irq_nosync(irq);
	spin_lock_irqsave(&ctx->lock, flags);
	ctx->wdt_irq_cnt++;
	spin_unlock_irqrestore(&ctx->lock, flags);

	wake_up(&ctx->hs1_wq);
	return IRQ_HANDLED;
}

static void check_md_regulators(struct mtk_md1_boot *ctx, struct device_node *md_np)
{
	struct platform_device *md_pdev;

	md_pdev = of_find_device_by_node(md_np);
	if (!md_pdev)
		return;

	ctx->reg_vmodem = regulator_get_optional(&md_pdev->dev, "md_vmodem");
	if (IS_ERR(ctx->reg_vmodem)) {
		dev_info(ctx->dev, "md_vmodem regulator optional (%ld)\n",
			 PTR_ERR(ctx->reg_vmodem));
		ctx->reg_vmodem = NULL;
	} else {
		dev_info(ctx->dev, "md_vmodem: enabled=%d uV=%d\n",
			 regulator_is_enabled(ctx->reg_vmodem),
			 regulator_get_voltage(ctx->reg_vmodem));
	}

	ctx->reg_vsram = regulator_get_optional(&md_pdev->dev, "md_vsram");
	if (IS_ERR(ctx->reg_vsram)) {
		dev_info(ctx->dev, "md_vsram regulator optional (%ld)\n",
			 PTR_ERR(ctx->reg_vsram));
		ctx->reg_vsram = NULL;
	} else {
		dev_info(ctx->dev, "md_vsram: enabled=%d uV=%d\n",
			 regulator_is_enabled(ctx->reg_vsram),
			 regulator_get_voltage(ctx->reg_vsram));
	}

	put_device(&md_pdev->dev);
}

static void md1_topclkgen_set(struct mtk_md1_boot *ctx, bool off)
{
	u32 val;

	if (ctx->power_flow_cfg & BIT(4))
		return;

	val = readl(ctx->topckgen + TOPCKGEN_CLK_MODE);
	if (off)
		val |= TOPCKGEN_MD_CLK_MASK;
	else
		val &= ~TOPCKGEN_MD_CLK_MASK;
	writel(val, ctx->topckgen + TOPCKGEN_CLK_MODE);
}

static void md1_flight_mode_set(struct mtk_md1_boot *ctx, bool enable)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_FLIGHT_MODE,
		      enable ? 1 : 0, 0, 0, 0, 0, 0, &res);
	dev_info(ctx->dev, "SMC flight_mode(%d): a0=0x%lx a1=0x%lx\n",
		 enable ? 1 : 0, res.a0, res.a1);
}

static int md1_bus_prot_update(struct mtk_md1_boot *ctx, u32 ctrl_off,
			       u32 sta_off, u32 mask, bool enable)
{
	u32 val, target = enable ? mask : 0;
	int ret;

	writel(mask, ctx->infracfg_ao + ctrl_off);
	ret = readl_poll_timeout(ctx->infracfg_ao + sta_off, val,
				 (val & mask) == target, 10, 10000);
	if (ret)
		dev_err(ctx->dev,
			"bus prot %s timeout (ctrl=0x%03x sta=0x%03x val=0x%08x mask=0x%08x)\n",
			enable ? "set" : "clr", ctrl_off, sta_off, val, mask);

	return ret;
}

static void unmask_ccif_clocks(struct mtk_md1_boot *ctx)
{
	u32 cg1, cg3;

	/* Ensure infracfg_ao CCIF clock gates are unmasked (0 = unmasked) */
	cg1 = readl(ctx->infracfg_ao + IFRAO_CG1_STA);
	if (cg1 & IFRAO_CG1_CCIF_MASK)
		writel(cg1 & IFRAO_CG1_CCIF_MASK, ctx->infracfg_ao + IFRAO_CG1_CLR);
	cg3 = readl(ctx->infracfg_ao + IFRAO_CG3_STA);
	if (cg3 & IFRAO_CG3_CCIF_MASK)
		writel(cg3 & IFRAO_CG3_CCIF_MASK, ctx->infracfg_ao + IFRAO_CG3_CLR);
	dev_info(ctx->dev, "ifrao ccif gates: cg1_sta=0x%08x->0x%08x cg3_sta=0x%08x->0x%08x\n",
		 cg1, readl(ctx->infracfg_ao + IFRAO_CG1_STA),
		 cg3, readl(ctx->infracfg_ao + IFRAO_CG3_STA));
}

static int md1_power_off_hw(struct mtk_md1_boot *ctx)
{
	u32 pwr_con, pwr_sta, val;
	int ret;

	pwr_con = readl(ctx->scpsys + SPM_MD1_PWR_CON);
	pwr_sta = readl(ctx->scpsys + SPM_PWR_STATUS);
	if ((pwr_sta & SPM_PWR_STA_MD1_BIT) || (pwr_con & SPM_MD1_PWR_ACK)) {
		dev_info(ctx->dev, "powering OFF MD1 MTCMOS (con=0x%08x sta=0x%08x)\n",
			 pwr_con, pwr_sta);
		ret = md1_bus_prot_update(ctx, IFRAO_TOPAXI_PROT_SET2,
					  IFRAO_TOPAXI_PROT_STA2,
					  IFRAO_MD1_BUS_PROT_BIT, true);
		if (ret)
			return ret;
		ret = md1_bus_prot_update(ctx, IFRAO_TOPAXI_PROT_SET3,
					  IFRAO_TOPAXI_PROT_STA3,
					  IFRAO_MD1_EMI_PROT_BITS, true);
		if (ret)
			return ret;

		writel(readl(ctx->scpsys + SPM_MD1_PWR_CON) & ~SPM_MD1_PWR_ON,
		       ctx->scpsys + SPM_MD1_PWR_CON);
		ret = readl_poll_timeout(ctx->scpsys + SPM_PWR_STATUS, val,
					 !(val & SPM_PWR_STA_MD1_BIT), 10, 10000);
		if (ret) {
			dev_err(ctx->dev, "MD1 MTCMOS disable timeout (sta=0x%08x)\n", val);
			return ret;
		}

		writel(readl(ctx->scpsys + SPM_MD1_SRAM_ISO) | 0x3U,
		       ctx->scpsys + SPM_MD1_SRAM_ISO);
		writel(readl(ctx->scpsys + SPM_MD1_PWR_CON) & ~SPM_MD1_PWR_RST_B,
		       ctx->scpsys + SPM_MD1_PWR_CON);
		dev_info(ctx->dev, "MD1 MTCMOS powered OFF (con=0x%08x sta=0x%08x)\n",
			 readl(ctx->scpsys + SPM_MD1_PWR_CON), val);
	} else {
		dev_info(ctx->dev, "MD1 MTCMOS already OFF (con=0x%08x sta=0x%08x)\n",
			 pwr_con, pwr_sta);
	}

	md1_flight_mode_set(ctx, true);
	md1_topclkgen_set(ctx, true);
	if (ctx->ap_ccif) {
		u32 pending = readl(ctx->ap_ccif + CCIF_RCHNUM);

		if (pending)
			writel(pending, ctx->ap_ccif + CCIF_ACK);
	}
	if (ctx->wdt_irq > 0)
		irq_set_irqchip_state(ctx->wdt_irq, IRQCHIP_STATE_PENDING, false);
	usleep_range(1000, 2000);
	return 0;
}

static int md_start_platform_and_power_off(struct mtk_md1_boot *ctx)
{
	struct arm_smccc_res res;
	int i;

	/* md_start_platform: wait up to 100 * 20 ms for LK-stage BROM PASS */
	for (i = 0; i < 100; i++) {
		arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
			      CCCI_SUB_WAIT_BROM_PASS, 0, 0, 0, 0, 0, &res);
		if (res.a0 == 0)
			break;
		msleep(20);
	}
	dev_info(ctx->dev, "SMC BROM_PASS(%d iters): a0=0x%lx a1=0x%lx a2=0x%lx a3=0x%lx\n",
		 i, res.a0, res.a1, res.a2, res.a3);

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_GET_BROM_RAW, 0, 0, 0, 0, 0, &res);
	dev_info(ctx->dev, "SMC BROM_RAW: a0=0x%lx a1=0x%lx a2=0x%lx a3=0x%lx\n",
		 res.a0, res.a1, res.a2, res.a3);

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_GET_BOOT_STATUS, 0, 0, 0, 0, 0, &res);
	dev_info(ctx->dev, "boot_status(pre-off): status0=0x%08lx status1=0x%08lx\n",
		 res.a1, res.a2);

	/*
	 * Stock LK leaves MD1 MTCMOS ON after MD_LK_BOOT_UP. MiCode
	 * md_start_platform() calls md_cd_power_off(md, 0) so the subsequent
	 * md_cd_power_on() + MD_KERNEL_BOOT_UP performs a clean cold boot.
	 */
	return md1_power_off_hw(ctx);
}

static int restore_md_regulator_uv(struct mtk_md1_boot *ctx,
				   struct regulator *reg, const char *name,
				   int target_uv)
{
	int ret;

	if (!reg)
		return 0;

	ret = regulator_set_voltage(reg, target_uv, target_uv);
	if (ret) {
		dev_err(ctx->dev, "%s: regulator_set_voltage(%d) err=%d\n",
			name, target_uv, ret);
		return ret;
	}

	ret = regulator_sync_voltage(reg);
	if (ret) {
		dev_err(ctx->dev, "%s: regulator_sync_voltage(%d) err=%d\n",
			name, target_uv, ret);
		return ret;
	}

	dev_info(ctx->dev, "%s: restored uV=%d\n", name,
		 regulator_get_voltage(reg));
	return 0;
}

static int ensure_md1_power_and_clocks(struct mtk_md1_boot *ctx)
{
	u32 val;
	int ret;

	/* 0. Restore MD1 boot rail voltages (md_cd_power_on md_reg_table) */
	ret = restore_md_regulator_uv(ctx, ctx->reg_vmodem, "md_vmodem",
				      MD1_BOOT_VMODEM_UV);
	if (ret)
		return ret;
	ret = restore_md_regulator_uv(ctx, ctx->reg_vsram, "md_vsram",
				      MD1_BOOT_VSRAM_UV);
	if (ret)
		return ret;

	/* 1. md_cd_topclkgen_on (!(power_flow_cfg & BIT(4))) */
	md1_topclkgen_set(ctx, false);

	/* 2. mtk_ccci_cfg_srclken_o1_on (power_flow_cfg & BIT(1)) */
	if (ctx->power_flow_cfg & BIT(1)) {
		writel(SPM_PROJECT_CODE, ctx->scpsys + SPM_POWERON_CONFIG_EN);
		val = readl(ctx->scpsys + SPM_SRCLKEN_O1_CON);
		if ((val & ctx->srclken_o1) != ctx->srclken_o1)
			writel(val | ctx->srclken_o1, ctx->scpsys + SPM_SRCLKEN_O1_CON);
		dev_info(ctx->dev, "md_power_o1: cfg=0x%08x srclken_o1_con=0x%08x\n",
			 readl(ctx->scpsys + SPM_POWERON_CONFIG_EN),
			 readl(ctx->scpsys + SPM_SRCLKEN_O1_CON));
	}

	/* 3. flight_mode_set_by_atf(0) */
	md1_flight_mode_set(ctx, false);

	/* 4. Cold-power MD1 MTCMOS ON (mtk-scpsys-mt6855 MD domain order) */
	writel(readl(ctx->scpsys + SPM_MD1_SRAM_ISO) & ~0x3U,
	       ctx->scpsys + SPM_MD1_SRAM_ISO);
	writel(readl(ctx->scpsys + SPM_MD1_PWR_CON) | SPM_MD1_PWR_RST_B,
	       ctx->scpsys + SPM_MD1_PWR_CON);
	writel(readl(ctx->scpsys + SPM_MD1_PWR_CON) | SPM_MD1_PWR_ON,
	       ctx->scpsys + SPM_MD1_PWR_CON);
	ret = readl_poll_timeout(ctx->scpsys + SPM_PWR_STATUS, val,
				 val & SPM_PWR_STA_MD1_BIT, 10, 10000);
	if (ret) {
		dev_err(ctx->dev, "MD1 MTCMOS enable timeout (sta=0x%08x)\n", val);
		return ret;
	}

	ret = md1_bus_prot_update(ctx, IFRAO_TOPAXI_PROT_CLR3,
				  IFRAO_TOPAXI_PROT_STA3,
				  IFRAO_MD1_EMI_PROT_BITS, false);
	if (ret)
		return ret;
	ret = md1_bus_prot_update(ctx, IFRAO_TOPAXI_PROT_CLR2,
				  IFRAO_TOPAXI_PROT_STA2,
				  IFRAO_MD1_BUS_PROT_BIT, false);
	if (ret)
		return ret;

	dev_info(ctx->dev,
		 "MD1 MTCMOS powered ON (con=0x%08x sta=0x%08x prot2=0x%08x prot3=0x%08x)\n",
		 readl(ctx->scpsys + SPM_MD1_PWR_CON), val,
		 readl(ctx->infracfg_ao + IFRAO_TOPAXI_PROT_STA2),
		 readl(ctx->infracfg_ao + IFRAO_TOPAXI_PROT_STA3));

	return 0;
}

static void reset_ccif_and_write_nbrt(struct mtk_md1_boot *ctx)
{
	u32 i;

	/* Reset AP/MD CCIF0 block (ccci_reset_ccif_hw ver=1) */
	writel(INFRACFG_CCIF0_RST_BIT, ctx->infracfg + INFRACFG_CCIF_RST_SET);
	wmb(); /* Ensure reset assertion completes before delay */
	udelay(10);
	writel(INFRACFG_CCIF0_RST_BIT, ctx->infracfg + INFRACFG_CCIF_RST_CLR);
	wmb(); /* Ensure reset release completes before SRAM writes */

	for (i = 0; i < ctx->sram_size; i += 4) {
		writel(0, ctx->ap_ccif + CCIF_SRAM_BASE + i);
		writel(0, ctx->md_ccif + CCIF_SRAM_BASE + i);
	}

	writel(CCIF_NBRT_MAGIC, ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_NBRT_OFF);
	writel(ctx->lk_layout.nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].md_view_phy,
	       ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_ADDR_OFF);
	writel(ctx->lk_layout.nc_smem[MD1_LK_SMEM_USER_CCISM_RAW].size,
	       ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_SIZE_OFF);
	wmb(); /* Publish nbrt + SMEM 0xd descriptor before MD1 release */

	dev_info(ctx->dev, "ccif_reset done: +0x2f4..+0x2fc = 0x%08x 0x%08x 0x%08x\n",
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_NBRT_OFF),
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_ADDR_OFF),
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_SIZE_OFF));
}

static u64 mtk_md1_ccif_now_ms(void *priv)
{
	return (u64)ktime_to_ms(ktime_get_boottime());
}

static int mtk_md1_ccif_wait_hs1(void *priv, void *buf, size_t cap,
				 size_t *out_len, u32 timeout_ms)
{
	struct mtk_md1_boot *ctx = priv;
	unsigned long flags;
	u32 rchnum;
	bool got_hs1;
	long wait_rc;

	if (!allow_md1_release)
		return -EPERM;

	if (cap < MTK_CCCI_HS1_FULL_SIZE)
		return -ENOSPC;

	wait_rc = wait_event_timeout(ctx->hs1_wq,
				     READ_ONCE(ctx->hs1_captured) ||
				     (readl(ctx->ap_ccif + CCIF_RCHNUM) &
				      CCIF_HS1_CH_BIT),
				     msecs_to_jiffies(timeout_ms));

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	if (rchnum)
		ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx);
	got_hs1 = ctx->hs1_captured;
	memcpy(buf, ctx->hs1_buf, MTK_CCCI_HS1_FULL_SIZE);
	*out_len = MTK_CCCI_HS1_FULL_SIZE;
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (!got_hs1 && wait_rc == 0)
		return -ETIMEDOUT;

	return got_hs1 ? 0 : -EPROTO;
}

static int mtk_md1_ccif_send_hs2(void *priv,
				 const struct mtk_md1_lk_layout *layout,
				 const void *sram_pkt, size_t sram_len,
				 const void *smem_tlv, size_t smem_len)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_md1_smem_entry_info *rt_smem;
	const u8 *pkt = sram_pkt;
	void *smem_va;
	u32 busy_val;
	size_t i;
	int ret;

	if (!allow_md1_release)
		return -EPERM;

	if (sram_len == 0 || (sram_len % 4U) != 0 ||
	    MTK_CCCI_HS2_SRAM_OFF + sram_len > MTK_CCCI_NBRT_SRAM_OFF ||
	    MTK_CCCI_HS2_SRAM_OFF + sram_len > ctx->sram_size ||
	    smem_len > MTK_CCCI_SMEM_RUNTIME_AP_SIZE)
		return -EINVAL;

	rt_smem = &layout->nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA];
	if (!rt_smem->valid || !rt_smem->ap_phy ||
	    rt_smem->size < MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ)
		return -ENODATA;

	smem_va = memremap((resource_size_t)rt_smem->ap_phy,
			   MTK_CCCI_SMEM_RUNTIME_AP_SIZE, MEMREMAP_WC);
	if (!smem_va)
		return -ENOMEM;

	memset(smem_va, 0, MTK_CCCI_SMEM_RUNTIME_AP_SIZE);
	memcpy(smem_va, smem_tlv, smem_len);
	wmb(); /* Publish runtime TLV stream in SMEM before ringing CCIF */
	memunmap(smem_va);

	ret = readl_poll_timeout(ctx->ap_ccif + CCIF_BUSY, busy_val,
				 !(busy_val & BIT(MTK_CCIF_H2D_SRAM)),
				 10, 10000);
	if (ret)
		return ret;

	writel(BIT(MTK_CCIF_H2D_SRAM), ctx->ap_ccif + CCIF_BUSY);
	for (i = 0; i < sram_len; i += 4U)
		writel(get_unaligned_le32(pkt + i),
		       ctx->ap_ccif + CCIF_SRAM_BASE + MTK_CCCI_HS2_SRAM_OFF + i);
	wmb(); /* Ensure HS2 SRAM descriptor lands before triggering H2D_SRAM */
	writel(MTK_CCIF_H2D_SRAM, ctx->ap_ccif + CCIF_TCHNUM);

	return 0;
}

static u32 mtk_md1_read_irq_snapshot(struct mtk_md1_boot *ctx, u32 *irq0_out,
				     u32 *irq1_out)
{
	unsigned long flags;
	u32 rchnum;

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = ctx->last_rchnum;
	if (irq0_out)
		*irq0_out = ctx->irq0_cnt;
	if (irq1_out)
		*irq1_out = ctx->irq1_cnt;
	spin_unlock_irqrestore(&ctx->lock, flags);

	return rchnum;
}

static int mtk_md1_find_smem_reserved_mem(const char *compat, u64 *base_out,
					    u64 *size_out, bool *nomap_out)
{
	struct device_node *resv_root, *child;
	int ret = -ENODEV;

	*base_out = 0;
	*size_out = 0;
	*nomap_out = false;

	resv_root = of_find_node_by_path("/reserved-memory");
	if (!resv_root)
		return -ENODEV;

	for_each_child_of_node(resv_root, child) {
		u64 base = 0, size = 0;

		if (!of_device_is_compatible(child, compat))
			continue;
		if (of_property_read_reg(child, 0, &base, &size) == 0 &&
		    base && size) {
			*base_out = base;
			*size_out = size;
			*nomap_out = of_property_read_bool(child, "no-map");
			ret = 0;
			of_node_put(child);
			break;
		}
	}

	of_node_put(resv_root);
	return ret;
}

static int mtk_md1_clear_smem_item(const struct mtk_md1_smem_clear_item *item)
{
	void *va;

	if (!item || !item->ap_phy || !item->size)
		return 0;

	va = memremap((resource_size_t)item->ap_phy, item->size, MEMREMAP_WC);
	if (!va)
		return -ENOMEM;

	memset(va, 0, item->size);
	wmb(); /* Ensure zeroed SMEM region is visible before MD1 access */
	memunmap(va);
	return 0;
}

/*
 * Initialize Gen97 CCISM ring buffers in SMEM_USER_CCISM_MCU (0x13, Q0..Q15)
 * and SMEM_USER_CCISM_MCU_EXP (0x14, Q0..Q15) and clear all valid NC+C SMEM
 * regions without SMF_NCLR_FIRST before cold MD1 power-on and LET_MD_GO.
 * Every region is proven inside boot-time no-map /reserved-memory and
 * non-overlapping before any mapping or write.
 * Mirrors ccif_start() -> md_ccif_ring_buf_init() / md_ccif_exp_ring_buf_init()
 * (ccci_hif_ccif.c:1653-1820,2105-2122) and clear_smem_region()
 * (ccci_modem.c:51-101,289-319,1113-1126; modem_sys1.c:376).
 */
static int mtk_md1_init_ccism_and_dbg_smem(struct mtk_md1_boot *ctx)
{
	const struct mtk_md1_smem_entry_info *ccism;
	const struct mtk_md1_smem_entry_info *ccism_exp;
	struct mtk_md1_smem_clear_plan *plan;
	struct mtk_ccci_ringbuf_info q0_info;
	u64 nc_resv_base = 0, nc_resv_size = 0;
	u64 c_resv_base = 0, c_resv_size = 0;
	bool nc_resv_nomap = false, c_resv_nomap = false;
	void *va;
	u32 norm_bytes = 0, exp_bytes = 0;
	u32 i;
	int ret;

	if (!allow_md1_release)
		return -EPERM;

	ret = mtk_md1_find_smem_reserved_mem("mediatek,ap_md_nc_smem",
					     &nc_resv_base, &nc_resv_size,
					     &nc_resv_nomap);
	if (ret || !nc_resv_nomap) {
		dev_err(ctx->dev, "missing no-map reserved-memory for ap_md_nc_smem (ret=%d nomap=%d)\n",
			ret, nc_resv_nomap);
		return ret ? ret : -ENODEV;
	}

	if (ctx->lk_layout.has_bank4_c) {
		ret = mtk_md1_find_smem_reserved_mem("mediatek,ap_md_c_smem",
						     &c_resv_base, &c_resv_size,
						     &c_resv_nomap);
		if (ret || !c_resv_nomap) {
			dev_err(ctx->dev, "missing no-map reserved-memory for ap_md_c_smem (ret=%d nomap=%d)\n",
				ret, c_resv_nomap);
			return ret ? ret : -ENODEV;
		}
	}

	plan = kzalloc(sizeof(*plan), GFP_KERNEL);
	if (!plan)
		return -ENOMEM;

	ret = mtk_md1_build_smem_clear_plan(&ctx->lk_layout,
					    nc_resv_base, nc_resv_size,
					    nc_resv_nomap,
					    c_resv_base, c_resv_size,
					    c_resv_nomap, plan);
	if (ret) {
		dev_err(ctx->dev, "SMEM reservation/bounds/non-overlap proof failed (%d)\n",
			ret);
		goto out_free;
	}

	ccism = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU];
	if (!ccism->valid || !ccism->ap_phy ||
	    ccism->size < MTK_CCIF_GEN97_SMEM_TOTAL_SIZE) {
		dev_err(ctx->dev, "invalid SMEM_USER_CCISM_MCU (0x13): valid=%d phy=0x%llx sz=0x%x\n",
			ccism->valid, (unsigned long long)ccism->ap_phy,
			ccism->size);
		ret = -ENODATA;
		goto out_free;
	}

	va = memremap((resource_size_t)ccism->ap_phy, ccism->size, MEMREMAP_WC);
	if (!va) {
		ret = -ENOMEM;
		goto out_free;
	}

	ret = mtk_ccci_ccism_ringbuf_init_gen97(va, ccism->size, false,
						&norm_bytes);
	if (ret) {
		memunmap(va);
		goto out_free;
	}
	wmb(); /* Publish Q0..Q15 ring headers/footers before MD1 release */
	ret = mtk_ccci_q0_ringbuf_inspect(va, MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
					  &q0_info);
	memunmap(va);
	if (ret) {
		dev_err(ctx->dev, "Q0 ring verify after init failed (%d)\n", ret);
		goto out_free;
	}

	ccism_exp = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU_EXP];
	if (!ccism_exp->valid || !ccism_exp->ap_phy ||
	    ccism_exp->size < MTK_CCIF_GEN97_EXP_SMEM_TOTAL_SIZE) {
		dev_err(ctx->dev, "invalid SMEM_USER_CCISM_MCU_EXP (0x14): valid=%d phy=0x%llx sz=0x%x\n",
			ccism_exp->valid, (unsigned long long)ccism_exp->ap_phy,
			ccism_exp->size);
		ret = -ENODATA;
		goto out_free;
	}

	va = memremap((resource_size_t)ccism_exp->ap_phy, ccism_exp->size,
		      MEMREMAP_WC);
	if (!va) {
		ret = -ENOMEM;
		goto out_free;
	}

	ret = mtk_ccci_ccism_ringbuf_init_gen97(va, ccism_exp->size, true,
						&exp_bytes);
	if (!ret)
		wmb(); /* Publish exp Q0..Q15 ring headers/footers */
	memunmap(va);
	if (ret)
		goto out_free;

	for (i = 0; i < plan->count; i++) {
		ret = mtk_md1_clear_smem_item(&plan->items[i]);
		if (ret) {
			dev_err(ctx->dev, "SMEM clear failed for %s uid=0x%02x sz=0x%x (%d)\n",
				plan->items[i].is_cacheable ? "C" : "NC",
				plan->items[i].uid, plan->items[i].size, ret);
			goto out_free;
		}
	}

	dev_info(ctx->dev,
		 "CCISM+SMEM init: 0x13=%u/%u B (Q0 rx=0x%x tx=0x%x) 0x14=%u/%u B; cleared nc=%u c=%u (%llu B), skipped nclr_first=%u\n",
		 norm_bytes, ccism->size, q0_info.rx_len, q0_info.tx_len,
		 exp_bytes, ccism_exp->size,
		 plan->nc_clear_cnt, plan->c_clear_cnt,
		 (unsigned long long)plan->total_clear_bytes,
		 plan->nclr_first_skip_cnt);
	ret = 0;

out_free:
	kfree(plan);
	return ret;
}

static void mtk_md1_log_nonzero_words(struct device *dev, const char *label,
				      const u8 *buf, size_t len)
{
	u32 offs[8];
	u32 vals[8];
	size_t i, words = len / 4U;
	u32 n = 0;

	for (i = 0; i < words && n < ARRAY_SIZE(offs); i++) {
		u32 w = get_unaligned_le32(buf + i * 4U);

		if (w != 0U) {
			offs[n] = (u32)(i * 4U);
			vals[n] = w;
			n++;
		}
	}

	if (n == 0)
		return;

	dev_info(dev,
		 "%s nonzero[%u]: (0x%03x=0x%08x 0x%03x=0x%08x 0x%03x=0x%08x 0x%03x=0x%08x)\n",
		 label, n,
		 offs[0], vals[0],
		 n > 1 ? offs[1] : 0U, n > 1 ? vals[1] : 0U,
		 n > 2 ? offs[2] : 0U, n > 2 ? vals[2] : 0U,
		 n > 3 ? offs[3] : 0U, n > 3 ? vals[3] : 0U);
}

static void mtk_md1_log_queue_rx_head(struct mtk_md1_boot *ctx, const char *label,
				      u32 q, const void *q_va, u32 span)
{
	u8 pkt[256];
	size_t pkt_len = 0;
	u32 cursor = MTK_CCCI_RB_CURSOR_INIT;
	u32 ch;
	int dq;

	dq = mtk_ccci_q0_ringbuf_dequeue_ro(q_va, span, &cursor,
					    pkt, sizeof(pkt), &pkt_len);
	if (dq != 0) {
		dev_info(ctx->dev, "%s Q%u rx_head dequeue rc=%d len=%zu\n",
			 label, q, dq, pkt_len);
		return;
	}

	ch = get_unaligned_le32(pkt + 0x08) & MTK_CCCI_HDR_CH_MASK;
	dev_info(ctx->dev,
		 "%s Q%u rx_head (len=%zu): %08x %08x %08x %08x\n",
		 label, q, pkt_len,
		 get_unaligned_le32(pkt + 0x00),
		 get_unaligned_le32(pkt + 0x04),
		 get_unaligned_le32(pkt + 0x08),
		 get_unaligned_le32(pkt + 0x0c));
	if (ch == MTK_CCCI_CH_RPC_RX && pkt_len >= MTK_CCCI_RPC_HDR_SIZE) {
		struct mtk_ccci_rpc_req rpc;

		if (mtk_ccci_rpc_parse_req(pkt, pkt_len, &rpc) == 0)
			dev_info(ctx->dev,
				 "%s Q%u RPC op=0x%04x para_num=%u arg0_len=%u arg1_len=%u arg2_len=%u\n",
				 label, q, rpc.op_id, rpc.para_num,
				 rpc.para_num > 0 ? rpc.args[0].len : 0U,
				 rpc.para_num > 1 ? rpc.args[1].len : 0U,
				 rpc.para_num > 2 ? rpc.args[2].len : 0U);
	} else if (ch == MTK_CCCI_CH_FS_RX && pkt_len >= 20U) {
		dev_info(ctx->dev, "%s Q%u FS fs_op=0x%08x\n",
			 label, q, get_unaligned_le32(pkt + 0x10));
	}
}

static void mtk_md1_inspect_ccism_queues_ro(struct mtk_md1_boot *ctx,
					    enum mtk_ccci_smem_user_id uid,
					    const char *label)
{
	const struct mtk_md1_smem_entry_info *ent = &ctx->lk_layout.nc_smem[uid];
	bool is_exp = (uid == MTK_SMEM_USER_CCISM_MCU_EXP);
	void *va;
	u32 q;

	if (!ent->valid || !ent->ap_phy || !ent->size)
		return;

	va = memremap((resource_size_t)ent->ap_phy, ent->size, MEMREMAP_WC);
	if (!va)
		return;

	rmb(); /* Observe latest MD1 writes in CCISM SMEM */
	for (q = 0; q < MTK_CCIF_QUEUE_NUM; q++) {
		struct mtk_ccci_ringbuf_info info;
		u32 off = 0, rx_sz = 0, tx_sz = 0, span;
		int rc;

		if (mtk_ccci_ccism_queue_geom_gen97(q, is_exp, &off, &rx_sz,
						    &tx_sz))
			break;
		span = MTK_CCCI_RINGBUF_CTL_LEN + rx_sz + tx_sz;
		if (off > ent->size || span > ent->size - off)
			break;

		rc = mtk_ccci_ringbuf_inspect_q((const u8 *)va + off, span,
						&info);
		if (rc || info.rx_read != info.rx_write ||
		    info.tx_read != info.tx_write) {
			dev_info(ctx->dev,
				 "%s Q%u (off=0x%x): rc=%d rx=(r=%u w=%u len=0x%x) tx=(r=%u w=%u len=0x%x)\n",
				 label, q, off, rc, info.rx_read, info.rx_write,
				 info.rx_len, info.tx_read, info.tx_write,
				 info.tx_len);
			if (rc == 0 && info.rx_read != info.rx_write)
				mtk_md1_log_queue_rx_head(ctx, label, q,
							  (const u8 *)va + off,
							  span);
		}
	}

	memunmap(va);
}

static void mtk_md1_log_fs_summary(struct mtk_md1_boot *ctx, const char *stage)
{
	unsigned long flags;
	u32 i, cnt, overflow;

	if (!ctx || (!ctx->fs_observed && ctx->fs_handled_cnt == 0U))
		return;

	dev_info(ctx->dev,
		 "Q4 FS summary (%s): total=%u ok=%u err=%u denied=%u unknown_drv=%u last_op=0x%04x last_st=%d\n",
		 stage, ctx->fs_handled_cnt, ctx->fs_ok_cnt, ctx->fs_err_cnt,
		 ctx->fs_denied_cnt, ctx->fs_unknown_drv_cnt,
		 ctx->hs_ctx.last_fs_op, ctx->hs_ctx.last_fs_status);
	if (!ctx->fs_summary_logged && (!stage || strcmp(stage, "post-hs3") != 0)) {
		spin_lock_irqsave(&ctx->lock, flags);
		cnt = min_t(u32, ctx->fs_stat_cnt, MD1_FS_MAX_STAT_BUCKETS);
		overflow = ctx->fs_stat_overflow;
		spin_unlock_irqrestore(&ctx->lock, flags);
		for (i = 0U; i < cnt; i++) {
			const struct mtk_md1_fs_stat_bucket *b =
				&ctx->fs_stat_buckets[i];

			if (b->status >= 0 &&
			    b->op_id != MTK_CCCI_FS_OP_GETDRIVE &&
			    b->op_id != MTK_CCCI_FS_OP_FINDFIRST &&
			    b->op_id != MTK_CCCI_FS_OP_FINDNEXT &&
			    b->op_id != MTK_CCCI_FS_OP_OPEN &&
			    b->op_id != MTK_CCCI_FS_OP_OPENHINT &&
			    b->op_id != MTK_CCCI_FS_OP_CMPT_READ)
				continue;

			dev_info(ctx->dev,
				 "Q4 FS stat[%u]: op=0x%04x class=%s st=%d post_hs3=%u denied=%u cnt=%u\n",
				 i, b->op_id,
				 b->path_class ? b->path_class : "none",
				 b->status, b->post_hs3 ? 1U : 0U,
				 b->denied ? 1U : 0U, b->count);
		}
		if (overflow)
			dev_info(ctx->dev, "Q4 FS stat overflow=%u\n",
				 overflow);
		ctx->fs_summary_logged = true;
	}
}

static void mtk_md1_dump_ee_and_queues(struct mtk_md1_boot *ctx, const char *tag)
{
	const struct mtk_md1_smem_entry_info *dbg_0c;
	const struct mtk_md1_smem_entry_info *dbg_0d;
	struct mtk_ccci_ee_dbg_info ee;
	void *va_0c = NULL, *va_0d = NULL;

	mtk_md1_log_fs_summary(ctx, tag);

	dbg_0c = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_RAW_MDCCCI_DBG];
	dbg_0d = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_RAW_MDSS_DBG];

	if (dbg_0c->valid && dbg_0c->ap_phy && dbg_0c->size)
		va_0c = memremap((resource_size_t)dbg_0c->ap_phy, dbg_0c->size,
				 MEMREMAP_WC);
	if (dbg_0d->valid && dbg_0d->ap_phy && dbg_0d->size)
		va_0d = memremap((resource_size_t)dbg_0d->ap_phy, dbg_0d->size,
				 MEMREMAP_WC);

	rmb(); /* Observe latest MD1 exception records before parsing */
	if (mtk_ccci_parse_ee_smem(va_0c, va_0c ? dbg_0c->size : 0,
				   va_0d, va_0d ? dbg_0d->size : 0, &ee) == 0) {
		dev_info(ctx->dev,
			 "EE SMEM (%s): 0x0c(seqerr=0x%08x nz=%u head=%08x %08x %08x %08x) 0x0d(nz=%u head=%08x %08x %08x %08x v5=%d)\n",
			 tag, ee.mdccci_seqerr, ee.mdccci_nonzero_words,
			 ee.mdccci_head[0], ee.mdccci_head[1],
			 ee.mdccci_head[2], ee.mdccci_head[3],
			 ee.mdss_nonzero_words, ee.mdss_head[0],
			 ee.mdss_head[1], ee.mdss_head[2], ee.mdss_head[3],
			 ee.has_ex_overview_v5);
		if (va_0c && ee.mdccci_nonzero_words > 0)
			mtk_md1_log_nonzero_words(ctx->dev, "0x0c_MDCCCI_DBG",
						  va_0c, dbg_0c->size);
		if (ee.has_ex_overview_v5) {
			dev_warn(ctx->dev,
				 "MDSS EX_OVERVIEW v5: verno=0x%08x cores=%u core=%s ex_type=0x%x class=%u elm=0x%02x sys=(%u,%u) code=(0x%08x,0x%08x,0x%08x) pc=0x%08x lr=0x%08x addr=0x%08x line=%u offender=%s file=%s\n",
				 ee.overview_verno, ee.core_num, ee.core_name,
				 ee.ex_type, ee.maincontent_type, ee.elm_status,
				 ee.system_info1, ee.system_info2,
				 ee.code1, ee.code2, ee.code3, ee.error_pc,
				 ee.error_lr, ee.error_addr, ee.line_num,
				 ee.offender, ee.file_name);
		} else if (va_0d && ee.mdss_nonzero_words > 0) {
			mtk_md1_log_nonzero_words(ctx->dev, "0x0d_MDSS_DBG",
						  va_0d, dbg_0d->size);
		}
	}

	if (va_0c)
		memunmap(va_0c);
	if (va_0d)
		memunmap(va_0d);

	mtk_md1_inspect_ccism_queues_ro(ctx, MTK_SMEM_USER_CCISM_MCU,
					"CCISM_0x13");
	mtk_md1_inspect_ccism_queues_ro(ctx, MTK_SMEM_USER_CCISM_MCU_EXP,
					"CCISM_EXP_0x14");
}

static void mtk_md1_copy_sanitized_ascii(char *dst, size_t dst_sz,
					   const u8 *src, size_t src_len)
{
	size_t i;

	if (!dst || dst_sz == 0)
		return;

	for (i = 0; i + 1 < dst_sz && i < src_len; i++) {
		u8 ch = src[i];

		if (ch == 0)
			break;
		dst[i] = (ch >= 0x20U && ch <= 0x7eU) ? (char)ch : '.';
	}
	dst[i] = '\0';
}

static int mtk_md1_rpc_lookup_gpio_num(void *priv, const char *name,
				       size_t len, u32 *md_val)
{
	char key[128];
	const char *mapped;
	struct device_node *node;
	struct of_phandle_args args;
	int ret;

	(void)priv;
	if (!name || !md_val || len == 0 || len >= sizeof(key))
		return -EINVAL;

	memcpy(key, name, len);
	key[len] = '\0';
	mapped = mtk_ccci_rpc_map_gpio_name(key, strlen(key));

	node = of_find_compatible_node(NULL, NULL,
				       "mediatek,gpio_usage_mapping");
	if (!node)
		return -ENODEV;

	ret = of_parse_phandle_with_fixed_args(node, mapped ? mapped : key,
						 2, 0, &args);
	if (ret == 0) {
		*md_val = args.args[0];
		of_node_put(args.np);
	}
	of_node_put(node);
	return ret;
}

static int mtk_md1_rpc_get_gpio_val(void *priv, u32 gpio_num, int *val_out)
{
	struct device_node *pinctrl_np;
	struct gpio_device *gdev;
	struct gpio_desc *desc;
	int val;

	(void)priv;
	if (!val_out)
		return -EINVAL;

	pinctrl_np = of_find_compatible_node(NULL, NULL,
					     "mediatek,mt6855-pinctrl");
	if (!pinctrl_np)
		return -ENODEV;

	gdev = gpio_device_find_by_fwnode(of_fwnode_handle(pinctrl_np));
	of_node_put(pinctrl_np);
	if (!gdev)
		return -ENODEV;

	desc = gpio_device_get_desc(gdev, gpio_num);
	if (IS_ERR(desc)) {
		gpio_device_put(gdev);
		return PTR_ERR(desc);
	}

	val = gpiod_get_raw_value_cansleep(desc);
	gpio_device_put(gdev);
	if (val < 0)
		return val;

	*val_out = val;
	return 0;
}

static int mtk_md1_rpc_lookup_eint_attr(void *priv, const char *name,
					size_t len, u32 type, int *val_out)
{
	static const char *const eint_names[] = {
		"MD1_SIM1_HOT_PLUG_EINT",
		"MD1_SIM2_HOT_PLUG_EINT",
		"MD1_SIM3_HOT_PLUG_EINT",
		"MD1_SIM4_HOT_PLUG_EINT",
	};
	struct mtk_ccci_rpc_sim_eint_attr attr;
	struct device_node *node = NULL;
	char key[64];
	size_t i, n;

	(void)priv;
	if (!name || !val_out)
		return MTK_CCCI_ERR_SIM_EINT_NULL_PTR;
	if (type >= MTK_CCCI_SIM_EINT_MAX)
		return MTK_CCCI_ERR_SIM_EINT_QUERY_TYPE;

	n = len < sizeof(key) ? len : sizeof(key) - 1U;
	memcpy(key, name, n);
	key[n] = '\0';

	for (i = 0; i < ARRAY_SIZE(eint_names); i++) {
		if (strcmp(key, eint_names[i]) == 0) {
			node = of_find_node_by_name(NULL, eint_names[i]);
			break;
		}
	}
	if (!node) {
		*val_out = MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
		return MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
	}

	memset(&attr, 0, sizeof(attr));
	if (of_property_read_u32_index(node, "interrupts", 0,
				       &attr.irq_num) == 0 &&
	    of_property_read_u32_index(node, "interrupts", 1,
				       &attr.irq_flags) == 0)
		attr.has_irq = true;
	if (of_property_read_u32_index(node, "debounce", 1,
				       &attr.debounce_us) == 0)
		attr.has_debounce = true;
	if (of_property_read_u32_index(node, "sockettype", 1,
				       &attr.sockettype) == 0)
		attr.has_sockettype = true;
	if (of_property_read_u32_index(node, "dedicated", 1,
				       &attr.dedicated) == 0)
		attr.has_dedicated = true;
	if (of_property_read_u32_index(node, "src_pin", 1,
				       &attr.src_pin) == 0)
		attr.has_src_pin = true;
	of_node_put(node);

	return mtk_ccci_rpc_eint_attr_val(&attr, type, val_out);
}

static int mtk_md1_rpc_query_dtsi_u32(void *priv, const char *name,
				      u32 *val_out)
{
	struct device_node *node;
	int ret;

	(void)priv;
	if (!name || !val_out)
		return -EINVAL;

	node = of_find_compatible_node(NULL, NULL, "mediatek,md_attr_node");
	if (!node)
		return -ENODEV;

	ret = of_property_read_u32(node, name, val_out);
	of_node_put(node);
	return ret;
}

static int mtk_md1_rpc_get_trng_u32(void *priv, u32 *rnd_out)
{
	struct arm_smccc_res res;

	(void)priv;
	if (!rnd_out)
		return -EINVAL;

	arm_smccc_smc(MD1_RPC_TRNG_SMC_ID, MTK_CCCI_RPC_TRNG_MAGIC,
		      0, 0, 0, 0, 0, 0, &res);
	*rnd_out = (u32)res.a0;
	return 0;
}

#define MD1_MKIMG_MAGIC			0x58881688U
#define MD1_MKIMG_EXT_MAGIC		0x58891689U
#define MD1_MKIMG_HDR_SIZE		512U
#define MD1_MKIMG_MAX_ENTRIES		64U

static int mtk_md1_read_exact(struct file *filp, void *buf, size_t len,
			      loff_t pos)
{
	size_t done = 0;

	while (done < len) {
		ssize_t n = kernel_read(filp, (u8 *)buf + done, len - done,
					&pos);

		if (n <= 0)
			return n < 0 ? (int)n : -EIO;
		done += (size_t)n;
	}
	return 0;
}

static void mtk_md1_amms_drdi_teardown(struct mtk_md1_boot *ctx)
{
	if (ctx->amms_drdi_filp) {
		filp_close(ctx->amms_drdi_filp, NULL);
		ctx->amms_drdi_filp = NULL;
	}
	ctx->amms_drdi_img_off = 0;
	memset(&ctx->amms_drdi_state, 0, sizeof(ctx->amms_drdi_state));
	ctx->amms_drdi_state.copy_state = -1;
}

static void mtk_md1_amms_drdi_prepare(struct mtk_md1_boot *ctx)
{
	static const char * const md1img_paths[] = {
		"/dev/disk/by-partlabel/md1img_a",
		"/dev/disk/by-partlabel/md1img",
	};
	const struct mtk_md1_smem_entry_info *drdi_smem;
	struct file *filp = NULL;
	u8 hdr[MD1_MKIMG_HDR_SIZE];
	loff_t off = 0;
	u32 idx;

	mtk_md1_amms_drdi_teardown(ctx);
	if (!ctx->lk_layout.has_nc_layout)
		return;

	drdi_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_MD_DRDI];
	if (!drdi_smem->valid || !drdi_smem->ap_phy ||
	    drdi_smem->size < PAGE_SIZE) {
		dev_warn(ctx->dev,
			 "AMMS DRDI SMEM (0x%02x) unavailable (valid=%d sz=0x%x)\n",
			 MTK_SMEM_USER_MD_DRDI, drdi_smem->valid,
			 drdi_smem->size);
		return;
	}

	for (idx = 0; idx < ARRAY_SIZE(md1img_paths); idx++) {
		filp = filp_open(md1img_paths[idx], O_RDONLY, 0);
		if (!IS_ERR(filp))
			break;
		filp = NULL;
	}
	if (!filp) {
		dev_warn(ctx->dev, "AMMS DRDI: md1img read-only open failed\n");
		return;
	}
	if (!S_ISBLK(file_inode(filp)->i_mode)) {
		dev_warn(ctx->dev, "AMMS DRDI: md1img node is not a block dev\n");
		filp_close(filp, NULL);
		return;
	}

	for (idx = 0; idx < MD1_MKIMG_MAX_ENTRIES; idx++) {
		u32 magic, dsize, ext_magic, hdr_sz, align;
		u64 step;
		char cname[33];

		if (mtk_md1_read_exact(filp, hdr, sizeof(hdr), off) != 0)
			break;
		magic = get_unaligned_le32(hdr);
		if (magic != MD1_MKIMG_MAGIC)
			break;
		dsize = get_unaligned_le32(hdr + 0x04);
		memcpy(cname, hdr + 0x08, 32);
		cname[32] = '\0';

		hdr_sz = MD1_MKIMG_HDR_SIZE;
		align = 16U;
		ext_magic = get_unaligned_le32(hdr + 0x30);
		if (ext_magic == MD1_MKIMG_EXT_MAGIC) {
			u32 ext_hdr_sz = get_unaligned_le32(hdr + 0x34);
			u32 ext_align = get_unaligned_le32(hdr + 0x40);

			if (ext_hdr_sz >= MD1_MKIMG_HDR_SIZE)
				hdr_sz = ext_hdr_sz;
			if (ext_align >= 1U && is_power_of_2(ext_align))
				align = ext_align;
		}

		if (strcmp(cname, "md1drdi") == 0) {
			ctx->amms_drdi_filp = filp;
			ctx->amms_drdi_img_off = (u64)off + (u64)hdr_sz;
			ctx->amms_drdi_state.drdi_img_size = dsize;
			ctx->amms_drdi_state.smem_size = drdi_smem->size;
			ctx->amms_drdi_state.copy_state = -1;
			ctx->amms_drdi_state.ready = true;
			dev_info(ctx->dev,
				 "AMMS DRDI ready: img_off=0x%llx img_sz=0x%x smem_sz=0x%x\n",
				 (unsigned long long)ctx->amms_drdi_img_off,
				 dsize, drdi_smem->size);
			return;
		}

		step = (u64)hdr_sz +
			(((u64)dsize + (u64)align - 1ULL) & ~((u64)align - 1ULL));
		if (step < MD1_MKIMG_HDR_SIZE)
			break;
		off += (loff_t)step;
	}

	dev_warn(ctx->dev, "AMMS DRDI: md1drdi sub-image not found\n");
	filp_close(filp, NULL);
}

static int mtk_md1_amms_drdi_copy_slice(void *priv, u32 src_off, u32 dst_off,
					u32 len)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_md1_smem_entry_info *drdi_smem;
	void *smem_va;
	u8 *bounce;
	int rc;

	if (!ctx || !ctx->amms_drdi_filp || !ctx->amms_drdi_state.ready ||
	    len == 0U)
		return -EINVAL;

	drdi_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_MD_DRDI];
	if (!drdi_smem->valid || !drdi_smem->ap_phy ||
	    len > drdi_smem->size ||
	    (u64)src_off + (u64)len > (u64)ctx->amms_drdi_state.drdi_img_size ||
	    (u64)dst_off + (u64)len > (u64)drdi_smem->size)
		return -EINVAL;

	bounce = kmalloc(len, GFP_KERNEL);
	if (!bounce)
		return -ENOMEM;

	rc = mtk_md1_read_exact(ctx->amms_drdi_filp, bounce, len,
				(loff_t)(ctx->amms_drdi_img_off + src_off));
	if (rc) {
		kfree(bounce);
		return rc;
	}

	smem_va = memremap((resource_size_t)drdi_smem->ap_phy,
			   drdi_smem->size, MEMREMAP_WC);
	if (!smem_va) {
		kfree(bounce);
		return -ENOMEM;
	}

	memcpy((u8 *)smem_va + dst_off, bounce, len);
	wmb(); /* Publish copied DRDI slice before replying to MD1 */
	memunmap(smem_va);
	kfree(bounce);
	return 0;
}

static int mtk_md1_rpc_handle_amms_drdi(
	void *priv, const u8 *req_buf, size_t req_len,
	u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE], s32 *ret_val_out)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_ccci_amms_drdi_copy_ops copy_ops = {
		.priv = ctx,
		.copy_slice = mtk_md1_amms_drdi_copy_slice,
	};
	int rc;

	if (!ctx)
		return -EINVAL;

	rc = mtk_ccci_rpc_handle_amms_drdi(req_buf, req_len,
					   &ctx->amms_drdi_state, &copy_ops,
					   resp_buf, ret_val_out);
	if (rc == 0)
		dev_info(ctx->dev,
			 "Q1 RPC AMMS_DRDI_CTRL: cmd=%u seq=%u ver=%u sets=%u ret=%d st=0x%02x cstat=0x%02x istat=0x%02x\n",
			 req_len > 0 ? req_buf[0] : 0U,
			 req_len > 1 ? req_buf[1] : 0U,
			 resp_buf[4], ctx->amms_drdi_state.total_sets,
			 *ret_val_out, resp_buf[0], resp_buf[5], resp_buf[6]);
	return rc;
}

static int mtk_md1_ccif_send_q(struct mtk_md1_boot *ctx, u32 ccif_ch)
{
	u32 busy_val;
	int ret;

	if (!allow_md1_release)
		return -EPERM;
	if (ccif_ch >= MTK_CCIF_CH_NUM)
		return -EINVAL;

	mutex_lock(&ctx->ccif_send_lock);
	ret = readl_poll_timeout(ctx->ap_ccif + CCIF_BUSY, busy_val,
				 !(busy_val & BIT(ccif_ch)), 10, 10000);
	if (!ret) {
		writel(BIT(ccif_ch), ctx->ap_ccif + CCIF_BUSY);
		wmb(); /* Publish TX ring write before ringing CCIF channel */
		writel(ccif_ch, ctx->ap_ccif + CCIF_TCHNUM);
	}
	mutex_unlock(&ctx->ccif_send_lock);
	return ret;
}

static atomic_t mtk_md1_scratch_instances = ATOMIC_INIT(0);
static atomic_t mtk_md1_scratch_allocs = ATOMIC_INIT(0);

static void *mtk_md1_scratch_kzalloc(void *priv, size_t size)
{
	void *p = kzalloc(size, GFP_KERNEL);

	(void)priv;
	if (p)
		atomic_inc(&mtk_md1_scratch_allocs);
	return p;
}

static void mtk_md1_scratch_kfree(void *priv, void *ptr)
{
	(void)priv;
	if (!ptr)
		return;
	atomic_dec(&mtk_md1_scratch_allocs);
	kfree(ptr);
}

static const struct mtk_ccci_scratch_mem_ops mtk_md1_scratch_mem_ops = {
	.zalloc = mtk_md1_scratch_kzalloc,
	.free_mem = mtk_md1_scratch_kfree,
	.priv = NULL,
};

static void mtk_md1_scratch_teardown(struct mtk_md1_boot *ctx)
{
	struct mtk_ccci_scratch_teardown_stats stats;
	int rc;

	if (!ctx || !ctx->scratch_fs)
		return;

	rc = mtk_ccci_scratch_fs_destroy(ctx->scratch_fs, &stats);
	ctx->scratch_fs = NULL;
	atomic_dec(&mtk_md1_scratch_instances);
	if (rc || !stats.clean) {
		dev_err(ctx->dev,
			"CCCI FS scratch teardown FAILED: rc=%d rem_h=%u rem_n=%u rem_b=%zu bal=%lld\n",
			rc, stats.remaining_handles, stats.remaining_nodes,
			stats.remaining_bytes, (long long)stats.alloc_balance);
		WARN(1, DRV_NAME ": scratch FS resources left behind on teardown\n");
		return;
	}

	dev_info(ctx->dev,
		 "CCCI FS scratch roots discarded (freed_nodes=%u freed_files=%u freed_bytes=%zu closed_handles=%u)\n",
		 stats.freed_nodes, stats.freed_files, stats.freed_bytes,
		 stats.closed_handles);
}

static int mtk_md1_scratch_init(struct mtk_md1_boot *ctx)
{
	u32 files = 0, dirs = 0, handles = 0;
	size_t bytes = 0;

	if (!allow_md1_release)
		return -EPERM;
	if (!fs_scratch_roots && !fs_real_roots)
		return 0;
	if (ctx->scratch_fs)
		return -EBUSY;

	ctx->scratch_fs = mtk_ccci_scratch_fs_create(&mtk_md1_scratch_mem_ops);
	if (!ctx->scratch_fs)
		return -ENOMEM;

	atomic_inc(&mtk_md1_scratch_instances);
	mtk_ccci_scratch_fs_stats(ctx->scratch_fs, &files, &dirs, &bytes,
				  &handles);
	if (files != 0U || dirs != 0U || bytes != 0U || handles != 0U) {
		WARN(1, DRV_NAME ": scratch FS did not start empty (%u,%u,%zu,%u)\n",
		     files, dirs, bytes, handles);
		mtk_md1_scratch_teardown(ctx);
		return -EFAULT;
	}

	dev_info(ctx->dev,
		 "CCCI FS scratch roots enabled (%s, max_bytes=%u, files=%u)\n",
		 fs_real_roots ? "volatile Q: scratch alongside real roots" :
				 "volatile in-memory RAM tree",
		 MTK_CCCI_SCRATCH_MAX_TOTAL_BYTES, files);
	return 0;
}

static struct vfsmount *mtk_md1_real_expected_mnt(struct mtk_md1_boot *ctx,
						char drv)
{
	if (!ctx || !ctx->real_roots_active)
		return NULL;
	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	switch (drv) {
	case 'Z':
	case 'V':
		return ctx->real_mnts[MD1_REAL_MNT_NVDATA];
	case 'X':
		return ctx->real_mnts[MD1_REAL_MNT_PROTECT_F];
	case 'Y':
		return ctx->real_mnts[MD1_REAL_MNT_PROTECT_S];
	case 'S':
		return ctx->real_mnts[MD1_REAL_MNT_NVCFG];
	default:
		return NULL;
	}
}

static struct vfsmount *
mtk_md1_real_expected_mnt_from_path(struct mtk_md1_boot *ctx,
				    const char *host_path)
{
	if (!ctx || !ctx->real_roots_active || !host_path)
		return NULL;
	if (strncmp(host_path, "/mnt/vendor/nvdata/", 19) == 0 ||
	    strcmp(host_path, "/mnt/vendor/nvdata") == 0)
		return ctx->real_mnts[MD1_REAL_MNT_NVDATA];
	if (strncmp(host_path, "/mnt/vendor/protect_f/", 22) == 0 ||
	    strcmp(host_path, "/mnt/vendor/protect_f") == 0)
		return ctx->real_mnts[MD1_REAL_MNT_PROTECT_F];
	if (strncmp(host_path, "/mnt/vendor/protect_s/", 22) == 0 ||
	    strcmp(host_path, "/mnt/vendor/protect_s") == 0)
		return ctx->real_mnts[MD1_REAL_MNT_PROTECT_S];
	if (strncmp(host_path, "/mnt/vendor/nvcfg/", 18) == 0 ||
	    strcmp(host_path, "/mnt/vendor/nvcfg") == 0)
		return ctx->real_mnts[MD1_REAL_MNT_NVCFG];
	return NULL;
}

static int mtk_md1_errno_to_fs_err(int err, bool is_parent_lookup)
{
	if (err == 0)
		return MTK_CCCI_FS_NO_ERROR;
	if (err == -ENOENT || err == -ELOOP)
		return is_parent_lookup ? MTK_CCCI_FS_PATH_NOT_FOUND :
					  MTK_CCCI_FS_FILE_NOT_FOUND;
	if (err == -ENOTDIR)
		return MTK_CCCI_FS_PATH_NOT_FOUND;
	if (err == -EEXIST)
		return MTK_CCCI_FS_FILE_EXISTS;
	if (err == -EACCES || err == -EPERM)
		return MTK_CCCI_FS_ACCESS_DENIED;
	if (err == -EROFS)
		return MTK_CCCI_FS_READ_ONLY_ERROR;
	if (err == -ENOSPC)
		return MTK_CCCI_FS_DISK_FULL;
	if (err == -ENAMETOOLONG)
		return MTK_CCCI_FS_PATH_OVER_LEN;
	return MTK_CCCI_FS_GENERAL_FAILURE;
}

static int mtk_md1_fs_lookup_path(struct mtk_md1_boot *ctx,
				  const char *host_path, unsigned int flags,
				  struct path *path_out)
{
	const char *rel;

	if (!host_path || !path_out || host_path[0] != '/')
		return -EINVAL;
	if (!ctx || !ctx->has_fs_root)
		return kern_path(host_path, flags, path_out);

	rel = host_path + 1;
	if (*rel == '\0') {
		*path_out = ctx->fs_root;
		path_get(path_out);
		return 0;
	}
	return vfs_path_lookup(ctx->fs_root.dentry, ctx->fs_root.mnt, rel,
			       flags, path_out);
}

static struct file *mtk_md1_fs_open_host_path(struct mtk_md1_boot *ctx,
					      const char *host_path,
					      int open_flags, umode_t mode)
{
	const char *rel;

	if (!host_path || host_path[0] != '/')
		return ERR_PTR(-EINVAL);
	if (!ctx || !ctx->has_fs_root)
		return filp_open(host_path, open_flags, mode);

	rel = (host_path[1] == '\0') ? "." : (host_path + 1);
	return file_open_root(&ctx->fs_root, rel, open_flags, mode);
}

static int mtk_md1_split_parent_leaf(const char *host_path, char *parent_out,
				     size_t parent_cap, const char **leaf_out)
{
	const char *slash;
	size_t plen;

	if (!host_path || !parent_out || parent_cap == 0U || !leaf_out)
		return -EINVAL;
	slash = strrchr(host_path, '/');
	if (!slash || slash == host_path || slash[1] == '\0')
		return -EINVAL;
	plen = (size_t)(slash - host_path);
	if (plen + 1U > parent_cap)
		return -ENAMETOOLONG;
	memcpy(parent_out, host_path, plen);
	parent_out[plen] = '\0';
	*leaf_out = slash + 1U;
	return 0;
}

static int mtk_md1_real_mkdir_path(struct mtk_md1_boot *ctx,
				   struct vfsmount *expected_mnt,
				   const char *host_path)
{
	char parent_dir[MTK_CCCI_FS_PATH_MAX];
	const char *leaf = NULL;
	struct path parent_path;
	struct dentry *dentry;
	struct qstr qname;
	int err;

	if (!expected_mnt || !host_path)
		return MTK_CCCI_FS_ACCESS_DENIED;

	err = mtk_md1_split_parent_leaf(host_path, parent_dir,
					sizeof(parent_dir), &leaf);
	if (err)
		return mtk_md1_errno_to_fs_err(err, false);

	err = mtk_md1_fs_lookup_path(ctx, parent_dir, LOOKUP_DIRECTORY,
				     &parent_path);
	if (err)
		return mtk_md1_errno_to_fs_err(err, true);

	if (parent_path.mnt != expected_mnt ||
	    !d_is_dir(parent_path.dentry)) {
		path_put(&parent_path);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = mnt_want_write(parent_path.mnt);
	if (err) {
		path_put(&parent_path);
		return mtk_md1_errno_to_fs_err(err, false);
	}

	qname = QSTR_LEN(leaf, strlen(leaf));
	dentry = start_creating(mnt_idmap(parent_path.mnt),
				parent_path.dentry, &qname);
	if (IS_ERR(dentry)) {
		mnt_drop_write(parent_path.mnt);
		path_put(&parent_path);
		return mtk_md1_errno_to_fs_err((int)PTR_ERR(dentry), false);
	}
	if (d_really_is_positive(dentry)) {
		end_creating(dentry);
		mnt_drop_write(parent_path.mnt);
		path_put(&parent_path);
		return MTK_CCCI_FS_FILE_EXISTS;
	}

	dentry = vfs_mkdir(mnt_idmap(parent_path.mnt),
			   d_inode(parent_path.dentry), dentry, 0770, NULL);
	err = IS_ERR(dentry) ? (int)PTR_ERR(dentry) : 0;
	end_creating(dentry);
	mnt_drop_write(parent_path.mnt);
	path_put(&parent_path);
	return mtk_md1_errno_to_fs_err(err, false);
}

static void mtk_md1_fs_root_teardown(struct mtk_md1_boot *ctx)
{
	if (!ctx || !ctx->has_fs_root)
		return;
	path_put(&ctx->fs_root);
	memset(&ctx->fs_root, 0, sizeof(ctx->fs_root));
	ctx->has_fs_root = false;
}

static int mtk_md1_fs_root_init(struct mtk_md1_boot *ctx)
{
	int err;

	if (!ctx)
		return -EINVAL;
	if (ctx->has_fs_root)
		return 0;

	/*
	 * Pin the probe-time host root so post-HS3 Q4 FS workqueues run on
	 * kthreadd workers do not resolve paths against an unswitched initramfs.
	 */
	err = kern_path("/", LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &ctx->fs_root);
	if (err)
		return err;
	ctx->has_fs_root = true;
	return 0;
}

static void mtk_md1_real_roots_teardown(struct mtk_md1_boot *ctx)
{
	u32 i;

	if (!ctx)
		return;
	for (i = 0; i < MD1_REAL_MNT_COUNT; i++) {
		if (ctx->real_mnts[i]) {
			mntput(ctx->real_mnts[i]);
			ctx->real_mnts[i] = NULL;
		}
	}
	ctx->real_roots_active = false;
}

static int mtk_md1_real_roots_init(struct mtk_md1_boot *ctx)
{
	static const char *const mnt_dirs[MD1_REAL_MNT_COUNT] = {
		"/mnt/vendor/nvdata",
		"/mnt/vendor/protect_f",
		"/mnt/vendor/protect_s",
		"/mnt/vendor/nvcfg",
	};
	static const struct {
		enum mtk_md1_real_mnt_idx mnt_idx;
		const char *dir;
	} subdirs[] = {
		{ MD1_REAL_MNT_NVDATA, "/mnt/vendor/nvdata/md" },
		{ MD1_REAL_MNT_NVDATA, "/mnt/vendor/nvdata/md_cmn" },
		{ MD1_REAL_MNT_PROTECT_F, "/mnt/vendor/protect_f/md" },
		{ MD1_REAL_MNT_PROTECT_S, "/mnt/vendor/protect_s/md" },
	};
	struct path root_path, p;
	u32 i;
	int err;

	if (!allow_md1_release)
		return -EPERM;
	if (!fs_real_roots)
		return 0;
	if (fs_scratch_roots) {
		dev_err(ctx->dev,
			"fs_scratch_roots and fs_real_roots are mutually exclusive\n");
		return -EINVAL;
	}
	if (ctx->real_roots_active)
		return -EBUSY;

	err = kern_path("/", LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &root_path);
	if (err)
		return err;

	for (i = 0; i < MD1_REAL_MNT_COUNT; i++) {
		err = kern_path(mnt_dirs[i], LOOKUP_FOLLOW | LOOKUP_DIRECTORY,
				&p);
		if (err) {
			dev_err(ctx->dev,
				"CCCI FS real root #%u unavailable (%d)\n",
				i, err);
			goto err_out;
		}
		if (p.mnt == root_path.mnt || p.dentry != p.mnt->mnt_root) {
			dev_err(ctx->dev,
				"CCCI FS real root #%u is not a mounted partition\n",
				i);
			path_put(&p);
			err = -ENODEV;
			goto err_out;
		}
		if (sb_rdonly(p.dentry->d_sb) || __mnt_is_readonly(p.mnt)) {
			dev_err(ctx->dev,
				"CCCI FS real root #%u is read-only\n", i);
			path_put(&p);
			err = -EROFS;
			goto err_out;
		}
		ctx->real_mnts[i] = mntget(p.mnt);
		path_put(&p);
	}
	path_put(&root_path);
	ctx->real_roots_active = true;

	for (i = 0; i < ARRAY_SIZE(subdirs); i++) {
		struct path sp;

		err = kern_path(subdirs[i].dir, 0, &sp);
		if (err == 0) {
			if (sp.mnt != ctx->real_mnts[subdirs[i].mnt_idx] ||
			    !d_is_dir(sp.dentry)) {
				path_put(&sp);
				mtk_md1_real_roots_teardown(ctx);
	mtk_md1_fs_root_teardown(ctx);
				return -ENOTDIR;
			}
			path_put(&sp);
		} else if (err == -ENOENT) {
			int mrc = mtk_md1_real_mkdir_path(
				ctx, ctx->real_mnts[subdirs[i].mnt_idx],
				subdirs[i].dir);

			if (mrc != MTK_CCCI_FS_NO_ERROR &&
			    mrc != MTK_CCCI_FS_FILE_EXISTS) {
				mtk_md1_real_roots_teardown(ctx);
	mtk_md1_fs_root_teardown(ctx);
				return -EIO;
			}
		} else {
			mtk_md1_real_roots_teardown(ctx);
	mtk_md1_fs_root_teardown(ctx);
			return err;
		}
	}

	dev_info(ctx->dev,
		 "CCCI FS real roots verified (nvdata/protect_f/protect_s/nvcfg mounted RW)\n");
	return 0;

err_out:
	path_put(&root_path);
	mtk_md1_real_roots_teardown(ctx);
	mtk_md1_fs_root_teardown(ctx);
	return err;
}

static void mtk_md1_reset_fs_handle(struct mtk_md1_fs_handle *h)
{
	memset(h, 0, sizeof(*h));
}

static int mtk_md1_fs_close_all_handles(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	u32 i;

	if (!ctx)
		return MTK_CCCI_FS_PARAM_ERROR;

	for (i = 1U; i < MD1_FS_MAX_HANDLES; i++) {
		struct mtk_md1_fs_handle *h = &ctx->fs_handles[i];

		if (h->in_use && h->filp) {
			if (h->committed && h->writable && !h->is_dir)
				vfs_fsync(h->filp, 0);
			filp_close(h->filp, NULL);
			mtk_md1_reset_fs_handle(h);
		}
	}
	if (ctx->scratch_fs)
		mtk_ccci_scratch_close_all(ctx->scratch_fs);
	return MTK_CCCI_FS_NO_ERROR;
}

static const char *mtk_md1_fs_handle_class(void *priv, u32 handle)
{
	struct mtk_md1_boot *ctx = priv;

	if (!ctx || handle == 0U || handle >= MD1_FS_MAX_HANDLES ||
	    !ctx->fs_handles[handle].in_use ||
	    !ctx->fs_handles[handle].class_label)
		return "handle";
	return ctx->fs_handles[handle].class_label;
}

static int mtk_md1_fs_open_file(void *priv, char drv_letter,
				const char *host_path, u32 flags,
				bool writable_root, const char *class_label,
				s32 *handle_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt = NULL;
	struct file *filp;
	struct inode *inode;
	int open_flags;
	bool want_dir, want_ro, writable;
	u32 i, free_idx = 0U;

	if (!ctx || !host_path || !handle_out)
		return -EINVAL;

	if (writable_root) {
		expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
		if (!expected_mnt) {
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
	}

	for (i = 1U; i < MD1_FS_MAX_HANDLES; i++) {
		if (!ctx->fs_handles[i].in_use) {
			free_idx = i;
			break;
		}
	}
	if (free_idx == 0U) {
		*handle_out = MTK_CCCI_FS_TOO_MANY_FILES;
		return 0;
	}

	want_dir = !!(flags & MTK_CCCI_FS_OPEN_DIR);
	want_ro = !writable_root ||
		  ((flags & MTK_CCCI_FS_READ_ONLY) &&
		   !(flags & (MTK_CCCI_FS_CREATE |
			      MTK_CCCI_FS_CREATE_ALWAYS)));

	if (want_dir) {
		if (!writable_root ||
		    (flags & (MTK_CCCI_FS_CREATE |
			      MTK_CCCI_FS_CREATE_ALWAYS |
			      MTK_CCCI_FS_OPEN_NO_DIR))) {
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
		open_flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW;
		writable = false;
	} else {
		open_flags = (want_ro ? O_RDONLY : O_RDWR) | O_NOFOLLOW;
		writable = !want_ro;
		if (writable) {
			if (flags & MTK_CCCI_FS_CREATE_ALWAYS)
				open_flags |= O_CREAT | O_TRUNC;
			else if (flags & MTK_CCCI_FS_CREATE)
				open_flags |= O_CREAT;
		}
	}

	filp = mtk_md1_fs_open_host_path(ctx, host_path, open_flags, 0660);
	if (IS_ERR(filp)) {
		*handle_out = mtk_md1_errno_to_fs_err((int)PTR_ERR(filp), false);
		return 0;
	}

	if (expected_mnt && filp->f_path.mnt != expected_mnt) {
		filp_close(filp, NULL);
		*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
		return 0;
	}

	inode = file_inode(filp);
	if (want_dir) {
		if (!S_ISDIR(inode->i_mode)) {
			filp_close(filp, NULL);
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
	} else if (!S_ISREG(inode->i_mode)) {
		filp_close(filp, NULL);
		*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
		return 0;
	}

	mtk_md1_reset_fs_handle(&ctx->fs_handles[free_idx]);
	ctx->fs_handles[free_idx].filp = filp;
	ctx->fs_handles[free_idx].pos = 0;
	ctx->fs_handles[free_idx].in_use = true;
	ctx->fs_handles[free_idx].writable = writable;
	ctx->fs_handles[free_idx].committed =
		writable && !!(flags & MTK_CCCI_FS_COMMITTED);
	ctx->fs_handles[free_idx].is_dir = want_dir;
	ctx->fs_handles[free_idx].is_search = false;
	ctx->fs_handles[free_idx].drv_letter = drv_letter;
	ctx->fs_handles[free_idx].class_label = class_label ? class_label :
							      "handle";
	*handle_out = (s32)free_idx;
	return 0;
}

static int mtk_md1_fs_open_ro(void *priv, const char *host_path, u32 flags,
			      s32 *handle_out)
{
	return mtk_md1_fs_open_file(priv, '\0', host_path,
				    flags | MTK_CCCI_FS_READ_ONLY, false,
				    "allowed-ro", handle_out);
}

static int mtk_md1_fs_get_size(void *priv, u32 handle, u32 *size_out)
{
	struct mtk_md1_boot *ctx = priv;
	loff_t sz;

	if (!ctx || !size_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*size_out = 0U;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES ||
	    !ctx->fs_handles[handle].in_use ||
	    ctx->fs_handles[handle].is_search ||
	    ctx->fs_handles[handle].is_dir ||
	    !ctx->fs_handles[handle].filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	sz = i_size_read(file_inode(ctx->fs_handles[handle].filp));
	if (sz < 0 || sz > U32_MAX)
		return MTK_CCCI_FS_GENERAL_FAILURE;

	*size_out = (u32)sz;
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_seek(void *priv, u32 handle, s32 offset, u32 whence,
			   s32 *pos_out)
{
	struct mtk_md1_boot *ctx = priv;
	loff_t new_pos;
	int linux_whence;

	if (!ctx || !pos_out)
		return -EINVAL;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES ||
	    !ctx->fs_handles[handle].in_use ||
	    ctx->fs_handles[handle].is_search ||
	    ctx->fs_handles[handle].is_dir ||
	    !ctx->fs_handles[handle].filp) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		return 0;
	}

	switch (whence) {
	case MTK_CCCI_FS_SEEK_SET:
		linux_whence = SEEK_SET;
		break;
	case MTK_CCCI_FS_SEEK_CUR:
		linux_whence = SEEK_CUR;
		break;
	case MTK_CCCI_FS_SEEK_END:
		linux_whence = SEEK_END;
		break;
	default:
		*pos_out = MTK_CCCI_FS_PARAM_ERROR;
		return 0;
	}

	new_pos = vfs_llseek(ctx->fs_handles[handle].filp, (loff_t)offset,
			     linux_whence);
	if (new_pos < 0 || new_pos > INT_MAX) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_POS;
		return 0;
	}

	ctx->fs_handles[handle].pos = new_pos;
	*pos_out = (s32)new_pos;
	return 0;
}

static int mtk_md1_fs_read(void *priv, u32 handle, u8 *buf, u32 num_bytes,
			   u32 *read_bytes_out)
{
	struct mtk_md1_boot *ctx = priv;
	ssize_t n;

	if (!ctx || !buf || !read_bytes_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*read_bytes_out = 0U;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES ||
	    !ctx->fs_handles[handle].in_use ||
	    ctx->fs_handles[handle].is_search ||
	    ctx->fs_handles[handle].is_dir ||
	    !ctx->fs_handles[handle].filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	if (num_bytes == 0U)
		return MTK_CCCI_FS_NO_ERROR;

	n = kernel_read(ctx->fs_handles[handle].filp, buf, num_bytes,
			&ctx->fs_handles[handle].pos);
	if (n < 0)
		return MTK_CCCI_FS_GENERAL_FAILURE;

	*read_bytes_out = (u32)n;
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_write(void *priv, u32 handle, const u8 *buf,
			    u32 num_bytes, u32 *written_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct mtk_md1_fs_handle *h;
	ssize_t n;

	if (!ctx || !written_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*written_out = 0U;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	h = &ctx->fs_handles[handle];
	if (!h->in_use || h->is_search || h->is_dir || !h->filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (!h->writable)
		return MTK_CCCI_FS_READ_ONLY_ERROR;
	if (num_bytes == 0U)
		return MTK_CCCI_FS_NO_ERROR;
	if (!buf)
		return MTK_CCCI_FS_PARAM_ERROR;

	n = kernel_write(h->filp, buf, num_bytes, &h->pos);
	if (n < 0)
		return mtk_md1_errno_to_fs_err((int)n, false);

	*written_out = (u32)n;
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_close(void *priv, u32 handle)
{
	struct mtk_md1_boot *ctx = priv;
	struct mtk_md1_fs_handle *h;
	int err = 0;

	if (!ctx)
		return MTK_CCCI_FS_PARAM_ERROR;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	h = &ctx->fs_handles[handle];
	if (!h->in_use || h->is_search || !h->filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	if (h->committed && h->writable && !h->is_dir)
		err = vfs_fsync(h->filp, 0);
	filp_close(h->filp, NULL);
	mtk_md1_reset_fs_handle(h);
	return err < 0 ? MTK_CCCI_FS_GENERAL_FAILURE : MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_get_disk_info(void *priv, const char *host_root,
				    char drive_letter, u32 flags,
				    struct mtk_ccci_fs_disk_facts *facts_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt = NULL;
	struct path path;
	struct kstatfs kst;
	bool is_real;
	int err;

	(void)flags;
	if (!ctx || !host_root || !facts_out)
		return MTK_CCCI_FS_PARAM_ERROR;

	is_real = ctx->real_roots_active &&
		  mtk_ccci_real_drive_label(drive_letter) != NULL;
	if (!is_real && drive_letter != 'R' && drive_letter != 'T' &&
	    drive_letter != 'W')
		return MTK_CCCI_FS_ACCESS_DENIED;
	if (is_real) {
		expected_mnt = mtk_md1_real_expected_mnt(ctx, drive_letter);
		if (!expected_mnt)
			return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = mtk_md1_fs_lookup_path(ctx, host_root,
				     LOOKUP_FOLLOW | LOOKUP_DIRECTORY, &path);
	if (err)
		return mtk_md1_errno_to_fs_err(err, true);
	if (expected_mnt && path.mnt != expected_mnt) {
		path_put(&path);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = vfs_statfs(&path, &kst);
	path_put(&path);
	if (err)
		return MTK_CCCI_FS_GENERAL_FAILURE;

	memset(facts_out, 0, sizeof(*facts_out));
	facts_out->drive_letter = drive_letter;
	facts_out->write_protect = !is_real;
	facts_out->block_size = kst.f_bsize > 0 ?
		(u32)min_t(long, kst.f_bsize, U32_MAX) :
		MTK_CCCI_FS_DISK_SECTOR_BYTES;
	facts_out->total_blocks = kst.f_blocks;
	facts_out->free_blocks = kst.f_bavail;
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_get_cluster_size(void *priv, char drv_letter,
				       const char *host_root)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt;
	struct path path;
	struct kstatfs kst;
	int err;

	(void)host_root;
	if (!ctx)
		return MTK_CCCI_FS_PARAM_ERROR;
	expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
	if (!expected_mnt)
		return MTK_CCCI_FS_ACCESS_DENIED;

	path.mnt = expected_mnt;
	path.dentry = expected_mnt->mnt_root;
	err = vfs_statfs(&path, &kst);
	if (err || kst.f_bsize <= 0)
		return (int)MTK_CCCI_SCRATCH_BLK_SIZE;
	return (int)min_t(long, kst.f_bsize, INT_MAX);
}

static int mtk_md1_fs_stat_confined(struct mtk_md1_boot *ctx,
				    const char *host_path,
				    umode_t *mode_out,
				    struct mtk_ccci_fs_file_detail *detail_out)
{
	struct vfsmount *expected_mnt;
	struct path path;
	struct inode *inode;
	umode_t mode;
	int err;

	if (!ctx || !host_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (detail_out)
		memset(detail_out, 0, sizeof(*detail_out));

	expected_mnt = mtk_md1_real_expected_mnt_from_path(ctx, host_path);
	err = mtk_md1_fs_lookup_path(ctx, host_path, 0, &path);
	if (err)
		return mtk_md1_errno_to_fs_err(err, false);

	if (expected_mnt && path.mnt != expected_mnt) {
		path_put(&path);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	inode = d_backing_inode(path.dentry);
	if (!inode) {
		path_put(&path);
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	}
	mode = inode->i_mode;
	if (S_ISLNK(mode)) {
		path_put(&path);
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	}
	if (!S_ISREG(mode) && !S_ISDIR(mode)) {
		path_put(&path);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	if (mode_out)
		*mode_out = mode;
	if (detail_out) {
		detail_out->mtime = (u64)inode_get_mtime_sec(inode);
		detail_out->atime = (u64)inode_get_atime_sec(inode);
		detail_out->ctime = (u64)inode_get_ctime_sec(inode);
	}
	path_put(&path);
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_get_attributes(void *priv, const char *host_path)
{
	struct mtk_md1_boot *ctx = priv;
	umode_t mode = 0;
	int ret;

	ret = mtk_md1_fs_stat_confined(ctx, host_path, &mode, NULL);
	if (ret != MTK_CCCI_FS_NO_ERROR)
		return ret;
	return mtk_ccci_fs_attr_from_mode((u32)mode);
}

static int mtk_md1_fs_get_file_detail(void *priv, const char *host_path,
				      struct mtk_ccci_fs_file_detail *detail_out)
{
	struct mtk_md1_boot *ctx = priv;

	if (!detail_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	return mtk_md1_fs_stat_confined(ctx, host_path, NULL, detail_out);
}

static int mtk_md1_fs_mkdir_real(void *priv, char drv_letter,
				 const char *host_path)
{
	struct mtk_md1_boot *ctx = priv;

	return mtk_md1_real_mkdir_path(
		ctx, mtk_md1_real_expected_mnt(ctx, drv_letter), host_path);
}

static int mtk_md1_fs_remove_one(struct mtk_md1_boot *ctx, char drv_letter,
				 const char *host_path, bool is_dir)
{
	struct vfsmount *expected_mnt;
	char parent_dir[MTK_CCCI_FS_PATH_MAX];
	const char *leaf = NULL;
	struct path ppath;
	struct dentry *dentry;
	struct qstr qname;
	int err;

	expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
	if (!expected_mnt)
		return MTK_CCCI_FS_ACCESS_DENIED;

	err = mtk_md1_split_parent_leaf(host_path, parent_dir,
					sizeof(parent_dir), &leaf);
	if (err)
		return mtk_md1_errno_to_fs_err(err, false);

	err = mtk_md1_fs_lookup_path(ctx, parent_dir, 0, &ppath);
	if (err)
		return mtk_md1_errno_to_fs_err(err, true);

	if (ppath.mnt != expected_mnt || !d_is_dir(ppath.dentry)) {
		path_put(&ppath);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = mnt_want_write(ppath.mnt);
	if (err) {
		path_put(&ppath);
		return mtk_md1_errno_to_fs_err(err, false);
	}

	qname = QSTR_LEN(leaf, strlen(leaf));
	dentry = start_removing(mnt_idmap(ppath.mnt), ppath.dentry, &qname);
	if (IS_ERR(dentry)) {
		mnt_drop_write(ppath.mnt);
		path_put(&ppath);
		return mtk_md1_errno_to_fs_err((int)PTR_ERR(dentry), false);
	}

	if (is_dir) {
		if (!d_is_dir(dentry))
			err = -ENOTDIR;
		else
			err = vfs_rmdir(mnt_idmap(ppath.mnt),
					d_inode(ppath.dentry), dentry, NULL);
	} else {
		if (d_is_dir(dentry))
			err = -EISDIR;
		else
			err = vfs_unlink(mnt_idmap(ppath.mnt),
					 d_inode(ppath.dentry), dentry, NULL);
	}

	end_removing(dentry);
	mnt_drop_write(ppath.mnt);
	path_put(&ppath);
	return mtk_md1_errno_to_fs_err(err, false);
}

static int mtk_md1_fs_rmdir_real(void *priv, char drv_letter,
				 const char *host_path)
{
	return mtk_md1_fs_remove_one(priv, drv_letter, host_path, true);
}

static int mtk_md1_fs_unlink_real(void *priv, char drv_letter,
				  const char *host_path)
{
	return mtk_md1_fs_remove_one(priv, drv_letter, host_path, false);
}

#define MD1_XDEL_BATCH		32U
#define MD1_XDEL_MAX_DEPTH	16U

struct mtk_md1_xdel_batch {
	struct dir_context ctx;
	char (*names)[MTK_CCCI_SCRATCH_NAME_MAX];
	u8 *is_dir;
	u32 count;
	bool overflow;
};

static bool mtk_md1_xdel_actor(struct dir_context *dctx, const char *name,
			       int namelen, loff_t offset, u64 ino,
			       unsigned int d_type)
{
	struct mtk_md1_xdel_batch *b = container_of(dctx,
						    struct mtk_md1_xdel_batch,
						    ctx);

	(void)offset;
	(void)ino;
	if (namelen <= 0 || namelen >= MTK_CCCI_SCRATCH_NAME_MAX)
		return true;
	if ((namelen == 1 && name[0] == '.') ||
	    (namelen == 2 && name[0] == '.' && name[1] == '.'))
		return true;
	if (b->count >= MD1_XDEL_BATCH) {
		b->overflow = true;
		return false;
	}
	memcpy(b->names[b->count], name, (size_t)namelen);
	b->names[b->count][namelen] = '\0';
	b->is_dir[b->count] = (d_type == DT_DIR) ? 1U : 0U;
	b->count++;
	return true;
}

static int mtk_md1_xdelete_dir_rec(struct mtk_md1_boot *ctx,
				   struct vfsmount *expected_mnt,
				   char drv_letter, const char *dir_path,
				   u32 flags, u32 depth, bool remove_self)
{
	char (*names)[MTK_CCCI_SCRATCH_NAME_MAX];
	u8 *is_dir;
	char *child_path;
	int deleted = 0, rc = 0;

	if (depth > MD1_XDEL_MAX_DEPTH)
		return MTK_CCCI_FS_GENERAL_FAILURE;

	names = kcalloc(MD1_XDEL_BATCH, sizeof(*names), GFP_KERNEL);
	is_dir = kcalloc(MD1_XDEL_BATCH, sizeof(*is_dir), GFP_KERNEL);
	child_path = kmalloc(MTK_CCCI_FS_PATH_MAX, GFP_KERNEL);
	if (!names || !is_dir || !child_path) {
		kfree(child_path);
		kfree(is_dir);
		kfree(names);
		return MTK_CCCI_FS_GENERAL_FAILURE;
	}

	for (;;) {
		struct file *dir_filp;
		struct mtk_md1_xdel_batch batch = {
			.ctx = { .actor = mtk_md1_xdel_actor },
			.names = names,
			.is_dir = is_dir,
			.count = 0U,
			.overflow = false,
		};
		u32 i, removed_round = 0U;

		dir_filp = mtk_md1_fs_open_host_path(
			ctx, dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
		if (IS_ERR(dir_filp)) {
			rc = mtk_md1_errno_to_fs_err((int)PTR_ERR(dir_filp),
						     false);
			goto out_free;
		}
		if (dir_filp->f_path.mnt != expected_mnt) {
			filp_close(dir_filp, NULL);
			rc = MTK_CCCI_FS_ACCESS_DENIED;
			goto out_free;
		}

		rc = iterate_dir(dir_filp, &batch.ctx);
		filp_close(dir_filp, NULL);
		if (rc < 0) {
			rc = MTK_CCCI_FS_GENERAL_FAILURE;
			goto out_free;
		}

		for (i = 0U; i < batch.count; i++) {
			bool entry_is_dir = (is_dir[i] != 0U);
			int n;

			n = snprintf(child_path, MTK_CCCI_FS_PATH_MAX,
				     "%s/%s", dir_path, names[i]);
			if (n < 0 || n >= MTK_CCCI_FS_PATH_MAX) {
				rc = MTK_CCCI_FS_PATH_OVER_LEN;
				goto out_free;
			}
			if (entry_is_dir &&
			    (flags & MTK_CCCI_FS_RECURSIVE_TYPE)) {
				int sub_rc = mtk_md1_xdelete_dir_rec(
					ctx, expected_mnt, drv_letter,
					child_path, flags, depth + 1U,
					!!(flags & MTK_CCCI_FS_DIR_TYPE));

				if (sub_rc < 0) {
					rc = sub_rc;
					goto out_free;
				}
				deleted += sub_rc;
				if (flags & MTK_CCCI_FS_DIR_TYPE)
					removed_round++;
			} else if (!entry_is_dir &&
				   (flags & MTK_CCCI_FS_FILE_TYPE)) {
				int urc = mtk_md1_fs_remove_one(
					ctx, drv_letter, child_path, false);

				if (urc == MTK_CCCI_FS_NO_ERROR) {
					deleted++;
					removed_round++;
				}
			}
		}

		if (!batch.overflow || removed_round == 0U)
			break;
	}

	if (remove_self) {
		int rrc = mtk_md1_fs_remove_one(ctx, drv_letter, dir_path,
						true);

		if (rrc == MTK_CCCI_FS_NO_ERROR)
			deleted++;
	}
	rc = deleted;

out_free:
	kfree(child_path);
	kfree(is_dir);
	kfree(names);
	return rc;
}

static int mtk_md1_fs_xdelete_real(void *priv, char drv_letter,
				    const char *host_path, u32 flags)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt;
	u32 allowed = MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_DIR_TYPE |
		      MTK_CCCI_FS_RECURSIVE_TYPE;
	bool is_root;

	if (!ctx || !host_path)
		return MTK_CCCI_FS_PARAM_ERROR;
	if ((flags & allowed) == 0U || (flags & ~allowed) != 0U)
		return MTK_CCCI_FS_PARAM_ERROR;

	expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
	if (!expected_mnt)
		return MTK_CCCI_FS_ACCESS_DENIED;

	is_root = (strcmp(host_path, "/mnt/vendor/nvdata/md") == 0 ||
		   strcmp(host_path, "/mnt/vendor/nvdata/md_cmn") == 0 ||
		   strcmp(host_path, "/mnt/vendor/protect_f/md") == 0 ||
		   strcmp(host_path, "/mnt/vendor/protect_s/md") == 0 ||
		   strcmp(host_path, "/mnt/vendor/nvcfg") == 0);

	return mtk_md1_xdelete_dir_rec(
		ctx, expected_mnt, drv_letter, host_path, flags, 0U,
		!is_root && !!(flags & MTK_CCCI_FS_DIR_TYPE) &&
			!!(flags & MTK_CCCI_FS_RECURSIVE_TYPE));
}

static int mtk_md1_fs_rename_real(void *priv, char src_drv,
				  const char *src_path, char dst_drv,
				  const char *dst_path)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *src_mnt, *dst_mnt;
	char src_parent[MTK_CCCI_FS_PATH_MAX], dst_parent[MTK_CCCI_FS_PATH_MAX];
	const char *src_leaf = NULL, *dst_leaf = NULL;
	struct path old_ppath, new_ppath;
	struct renamedata rd;
	struct qstr old_q, new_q;
	int err;

	src_mnt = mtk_md1_real_expected_mnt(ctx, src_drv);
	dst_mnt = mtk_md1_real_expected_mnt(ctx, dst_drv);
	if (!src_mnt || !dst_mnt || src_mnt != dst_mnt)
		return MTK_CCCI_FS_ACCESS_DENIED;

	if (mtk_md1_split_parent_leaf(src_path, src_parent,
				      sizeof(src_parent), &src_leaf) ||
	    mtk_md1_split_parent_leaf(dst_path, dst_parent,
				      sizeof(dst_parent), &dst_leaf))
		return MTK_CCCI_FS_INVALID_FILENAME;

	err = mtk_md1_fs_lookup_path(ctx, src_parent, 0, &old_ppath);
	if (err)
		return mtk_md1_errno_to_fs_err(err, true);
	if (old_ppath.mnt != src_mnt || !d_is_dir(old_ppath.dentry)) {
		path_put(&old_ppath);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = mtk_md1_fs_lookup_path(ctx, dst_parent, 0, &new_ppath);
	if (err) {
		path_put(&old_ppath);
		return mtk_md1_errno_to_fs_err(err, true);
	}
	if (new_ppath.mnt != dst_mnt || !d_is_dir(new_ppath.dentry)) {
		path_put(&new_ppath);
		path_put(&old_ppath);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	err = mnt_want_write(old_ppath.mnt);
	if (err) {
		path_put(&new_ppath);
		path_put(&old_ppath);
		return mtk_md1_errno_to_fs_err(err, false);
	}

	memset(&rd, 0, sizeof(rd));
	rd.mnt_idmap = mnt_idmap(old_ppath.mnt);
	rd.old_parent = old_ppath.dentry;
	rd.new_parent = new_ppath.dentry;
	old_q = QSTR_LEN(src_leaf, strlen(src_leaf));
	new_q = QSTR_LEN(dst_leaf, strlen(dst_leaf));

	err = start_renaming(&rd, 0, &old_q, &new_q);
	if (err) {
		mnt_drop_write(old_ppath.mnt);
		path_put(&new_ppath);
		path_put(&old_ppath);
		return mtk_md1_errno_to_fs_err(err, false);
	}

	if (d_really_is_positive(rd.new_dentry))
		err = -EEXIST;
	else
		err = vfs_rename(&rd);

	end_renaming(&rd);
	mnt_drop_write(old_ppath.mnt);
	path_put(&new_ppath);
	path_put(&old_ppath);
	return mtk_md1_errno_to_fs_err(err, false);
}

static int mtk_md1_fs_move_real(void *priv, char src_drv, const char *src_path,
				char dst_drv, const char *dst_path, u32 flags)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *src_mnt, *dst_mnt;
	struct file *src_f, *dst_f;
	u8 *copy_buf;
	loff_t src_pos = 0, dst_pos = 0;
	u32 allowed = MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_KILL |
		      MTK_CCCI_FS_MOVE_OVERWRITE;
	int dst_open_flags;
	int rc = MTK_CCCI_FS_NO_ERROR;

	if ((flags & (MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_KILL)) == 0U ||
	    (flags & ~allowed) != 0U)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (strcmp(src_path, dst_path) == 0)
		return MTK_CCCI_FS_PARAM_ERROR;

	src_mnt = mtk_md1_real_expected_mnt(ctx, src_drv);
	dst_mnt = mtk_md1_real_expected_mnt(ctx, dst_drv);
	if (!src_mnt || !dst_mnt)
		return MTK_CCCI_FS_ACCESS_DENIED;

	if (src_mnt == dst_mnt && !(flags & MTK_CCCI_FS_MOVE_COPY)) {
		if (flags & MTK_CCCI_FS_MOVE_OVERWRITE)
			mtk_md1_fs_remove_one(ctx, dst_drv, dst_path, false);
		return mtk_md1_fs_rename_real(priv, src_drv, src_path,
					      dst_drv, dst_path);
	}

	src_f = mtk_md1_fs_open_host_path(ctx, src_path,
					  O_RDONLY | O_NOFOLLOW, 0);
	if (IS_ERR(src_f))
		return mtk_md1_errno_to_fs_err((int)PTR_ERR(src_f), false);
	if (src_f->f_path.mnt != src_mnt ||
	    !S_ISREG(file_inode(src_f)->i_mode)) {
		filp_close(src_f, NULL);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	dst_open_flags = O_WRONLY | O_CREAT | O_NOFOLLOW |
			 ((flags & MTK_CCCI_FS_MOVE_OVERWRITE) ? O_TRUNC :
								 O_EXCL);
	dst_f = mtk_md1_fs_open_host_path(ctx, dst_path, dst_open_flags, 0660);
	if (IS_ERR(dst_f)) {
		filp_close(src_f, NULL);
		return mtk_md1_errno_to_fs_err((int)PTR_ERR(dst_f), false);
	}
	if (dst_f->f_path.mnt != dst_mnt) {
		filp_close(dst_f, NULL);
		filp_close(src_f, NULL);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}

	copy_buf = kmalloc(SZ_4K, GFP_KERNEL);
	if (!copy_buf) {
		filp_close(dst_f, NULL);
		filp_close(src_f, NULL);
		return MTK_CCCI_FS_GENERAL_FAILURE;
	}

	for (;;) {
		ssize_t nr = kernel_read(src_f, copy_buf, SZ_4K, &src_pos);
		ssize_t nw;

		if (nr < 0) {
			rc = MTK_CCCI_FS_GENERAL_FAILURE;
			break;
		}
		if (nr == 0)
			break;
		nw = kernel_write(dst_f, copy_buf, (size_t)nr, &dst_pos);
		if (nw != nr) {
			rc = (nw < 0) ? mtk_md1_errno_to_fs_err((int)nw, false) :
					MTK_CCCI_FS_DISK_FULL;
			break;
		}
	}

	kfree(copy_buf);
	filp_close(dst_f, NULL);
	filp_close(src_f, NULL);
	if (rc == MTK_CCCI_FS_NO_ERROR && (flags & MTK_CCCI_FS_MOVE_KILL))
		rc = mtk_md1_fs_remove_one(ctx, src_drv, src_path, false);
	return rc;
}

struct mtk_md1_find_scan_ctx {
	struct dir_context ctx;
	const char *pattern;
	bool found;
	char match_name[MTK_CCCI_SCRATCH_NAME_MAX];
};

static bool mtk_md1_find_actor(struct dir_context *dctx, const char *name,
			       int namelen, loff_t offset, u64 ino,
			       unsigned int d_type)
{
	struct mtk_md1_find_scan_ctx *s = container_of(
		dctx, struct mtk_md1_find_scan_ctx, ctx);
	char cname[MTK_CCCI_SCRATCH_NAME_MAX];

	(void)offset;
	(void)ino;
	(void)d_type;
	if (namelen <= 0 || namelen >= MTK_CCCI_SCRATCH_NAME_MAX)
		return true;
	if ((namelen == 1 && name[0] == '.') ||
	    (namelen == 2 && name[0] == '.' && name[1] == '.'))
		return true;

	memcpy(cname, name, (size_t)namelen);
	cname[namelen] = '\0';
	if (!mtk_ccci_fs_pat_match(s->pattern, cname))
		return true;
	if (s->found)
		return false;

	memcpy(s->match_name, cname, (size_t)namelen + 1U);
	s->found = true;
	return true;
}

static bool mtk_md1_is_allowed_ro_drive(char drv)
{
	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	return drv == 'R' || drv == 'T' || drv == 'W';
}

static bool mtk_md1_allowed_ro_prefix_ok(char drv, const char *host_path)
{
	const char *root;
	size_t rlen;

	if (!host_path)
		return false;
	if (drv >= 'a' && drv <= 'z')
		drv = (char)(drv - ('a' - 'A'));
	switch (drv) {
	case 'R':
		root = "/vendor/etc/md";
		break;
	case 'T':
		root = "/vendor/etc/mdota";
		break;
	case 'W':
		root = "/vendor/firmware";
		break;
	default:
		return false;
	}
	rlen = strlen(root);
	return strncmp(host_path, root, rlen) == 0 &&
	       (host_path[rlen] == '/' || host_path[rlen] == '\0');
}

static int mtk_md1_real_scan_next(struct mtk_md1_boot *ctx,
				  struct mtk_md1_fs_handle *h, u32 max_chars,
				  u8 *dos_entry_out, size_t dos_entry_cap,
				  u8 *wname_out, size_t wname_cap,
				  size_t *wname_bytes_out)
{
	struct vfsmount *expected_mnt = NULL;
	struct qstr qname;
	struct dentry *child;
	struct inode *cinode;
	bool is_ro_drv;
	u32 tries;

	*wname_bytes_out = 0U;
	if (dos_entry_out && dos_entry_cap >= MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE)
		memset(dos_entry_out, 0, MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);

	if (!ctx || !h || !h->filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	is_ro_drv = mtk_md1_is_allowed_ro_drive(h->drv_letter);
	if (!is_ro_drv) {
		expected_mnt = mtk_md1_real_expected_mnt(ctx, h->drv_letter);
		if (!expected_mnt || h->filp->f_path.mnt != expected_mnt)
			return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}

	for (tries = 0U; tries < 512U; tries++) {
		struct mtk_md1_find_scan_ctx scan = {
			.ctx = {
				.actor = mtk_md1_find_actor,
				.pos = h->filp->f_pos,
			},
			.pattern = h->search_pattern,
			.found = false,
		};
		umode_t cmode = 0;
		u64 csize = 0ULL;
		u8 file_attr, lfn = MTK_CCCI_FS_FIND_NOT_MATCH;
		int rc;

		rc = iterate_dir(h->filp, &scan.ctx);
		h->filp->f_pos = scan.ctx.pos;
		if (rc < 0)
			return MTK_CCCI_FS_GENERAL_FAILURE;
		if (!scan.found)
			return MTK_CCCI_FS_NO_MORE_FILES;

		qname = QSTR_LEN(scan.match_name, strlen(scan.match_name));
		child = lookup_noperm_unlocked(&qname, h->filp->f_path.dentry);
		if (IS_ERR(child))
			continue;
		cinode = d_backing_inode(child);
		if (!cinode) {
			dput(child);
			continue;
		}
		cmode = cinode->i_mode;
		if (S_ISLNK(cmode) || (!S_ISREG(cmode) && !S_ISDIR(cmode))) {
			dput(child);
			continue;
		}
		csize = S_ISDIR(cmode) ? 0ULL : (u64)i_size_read(cinode);
		dput(child);

		file_attr = (u8)mtk_ccci_fs_attr_from_mode((u32)cmode);
		if ((file_attr & h->attr_req) == h->attr_req &&
		    (file_attr & h->attr_mask) == 0U) {
			mtk_ccci_fs_encode_wname(scan.match_name, max_chars,
						 wname_out, wname_cap,
						 wname_bytes_out, &lfn);
			mtk_ccci_fs_encode_dos_entry_raw(
				(u32)cmode, csize, lfn, dos_entry_out,
				dos_entry_cap);
			return MTK_CCCI_FS_NO_ERROR;
		}
	}

	return MTK_CCCI_FS_NO_MORE_FILES;
}

static int mtk_md1_fs_find_first_real(void *priv, char drv_letter,
				      const char *host_pattern, u8 attr,
				      u8 attr_mask, u32 max_chars,
				      u8 *dos_entry_out, size_t dos_entry_cap,
				      u8 *wname_out, size_t wname_cap,
				      size_t *wname_bytes_out,
				      const char *class_label, s32 *handle_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt = NULL;
	char dir_path[MTK_CCCI_FS_PATH_MAX];
	const char *pat = NULL;
	struct file *dir_filp;
	bool is_ro_drv;
	u32 i, free_idx = 0U;
	size_t pat_len;
	int rc;

	if (!ctx || !host_pattern || !wname_bytes_out || !handle_out)
		return -EINVAL;
	*wname_bytes_out = 0U;
	*handle_out = MTK_CCCI_FS_PARAM_ERROR;

	is_ro_drv = mtk_md1_is_allowed_ro_drive(drv_letter);
	if (is_ro_drv) {
		if (!mtk_md1_allowed_ro_prefix_ok(drv_letter, host_pattern)) {
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
	} else {
		expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
		if (!expected_mnt) {
			*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
			return 0;
		}
	}

	if (mtk_md1_split_parent_leaf(host_pattern, dir_path, sizeof(dir_path),
				      &pat)) {
		*handle_out = MTK_CCCI_FS_INVALID_FILENAME;
		return 0;
	}
	pat_len = strlen(pat);
	if (pat_len == 0U || pat_len >= MTK_CCCI_SCRATCH_NAME_MAX ||
	    (pat_len == 1U && pat[0] == '.') ||
	    (pat_len == 2U && pat[0] == '.' && pat[1] == '.')) {
		*handle_out = MTK_CCCI_FS_INVALID_FILENAME;
		return 0;
	}

	for (i = 1U; i < MD1_FS_MAX_HANDLES; i++) {
		if (!ctx->fs_handles[i].in_use) {
			free_idx = i;
			break;
		}
	}
	if (free_idx == 0U) {
		*handle_out = MTK_CCCI_FS_TOO_MANY_FILES;
		return 0;
	}

	dir_filp = mtk_md1_fs_open_host_path(
		ctx, dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	if (IS_ERR(dir_filp)) {
		/*
		 * Stock /vendor/bin/ccci_fsd FS_CCCI_FindFirst (0x16ea4..0x174c8)
		 * passes opendir() errno to FS_ErrorConv() (0x1af38..0x1afb8),
		 * returning -9 (FS_FILE_NOT_FOUND) on ENOENT, not -19.
		 */
		*handle_out = mtk_md1_errno_to_fs_err((int)PTR_ERR(dir_filp),
						      false);
		return 0;
	}
	if (expected_mnt && dir_filp->f_path.mnt != expected_mnt) {
		filp_close(dir_filp, NULL);
		*handle_out = MTK_CCCI_FS_ACCESS_DENIED;
		return 0;
	}

	mtk_md1_reset_fs_handle(&ctx->fs_handles[free_idx]);
	ctx->fs_handles[free_idx].filp = dir_filp;
	ctx->fs_handles[free_idx].in_use = true;
	ctx->fs_handles[free_idx].is_dir = true;
	ctx->fs_handles[free_idx].is_search = true;
	ctx->fs_handles[free_idx].drv_letter = drv_letter;
	ctx->fs_handles[free_idx].class_label = class_label ? class_label :
							      "handle";
	memcpy(ctx->fs_handles[free_idx].search_pattern, pat, pat_len + 1U);
	ctx->fs_handles[free_idx].attr_req = attr;
	ctx->fs_handles[free_idx].attr_mask = attr_mask;

	rc = mtk_md1_real_scan_next(ctx, &ctx->fs_handles[free_idx], max_chars,
				    dos_entry_out, dos_entry_cap, wname_out,
				    wname_cap, wname_bytes_out);
	if (rc != MTK_CCCI_FS_NO_ERROR) {
		filp_close(dir_filp, NULL);
		mtk_md1_reset_fs_handle(&ctx->fs_handles[free_idx]);
		*handle_out = rc;
		return 0;
	}

	*handle_out = (s32)free_idx;
	return 0;
}

static int mtk_md1_fs_find_next_real(void *priv, u32 handle, u32 max_chars,
				     u8 *dos_entry_out, size_t dos_entry_cap,
				     u8 *wname_out, size_t wname_cap,
				     size_t *wname_bytes_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct mtk_md1_fs_handle *h;

	if (!ctx || !wname_bytes_out)
		return MTK_CCCI_FS_PARAM_ERROR;
	*wname_bytes_out = 0U;

	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	h = &ctx->fs_handles[handle];
	if (!h->in_use || !h->is_search || !h->filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	return mtk_md1_real_scan_next(ctx, h, max_chars, dos_entry_out,
				      dos_entry_cap, wname_out, wname_cap,
				      wname_bytes_out);
}

static int mtk_md1_fs_find_close_real(void *priv, u32 handle)
{
	struct mtk_md1_boot *ctx = priv;
	struct mtk_md1_fs_handle *h;

	if (!ctx)
		return MTK_CCCI_FS_PARAM_ERROR;
	if (handle == 0U || handle >= MD1_FS_MAX_HANDLES)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	h = &ctx->fs_handles[handle];
	if (!h->in_use || !h->is_search || !h->filp)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;

	filp_close(h->filp, NULL);
	mtk_md1_reset_fs_handle(h);
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_fs_restore_real(void *priv, char drv_letter,
				   const char *host_path)
{
	struct mtk_md1_boot *ctx = priv;
	struct vfsmount *expected_mnt;
	struct path path;
	struct inode *inode;
	int err;

	expected_mnt = mtk_md1_real_expected_mnt(ctx, drv_letter);
	if (!expected_mnt || !host_path)
		return MTK_CCCI_FS_ACCESS_DENIED;

	err = mtk_md1_fs_lookup_path(ctx, host_path, 0, &path);
	if (err)
		return mtk_md1_errno_to_fs_err(err, false);
	if (path.mnt != expected_mnt) {
		path_put(&path);
		return MTK_CCCI_FS_ACCESS_DENIED;
	}
	inode = d_backing_inode(path.dentry);
	if (!inode || !S_ISREG(inode->i_mode)) {
		path_put(&path);
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	}
	path_put(&path);
	return MTK_CCCI_FS_NO_ERROR;
}

static int mtk_md1_q4_send(void *priv)
{
	struct mtk_md1_boot *ctx = priv;

	wmb(); /* Ensure Q4 TX ringbuf payload & write ptr land first */
	return mtk_md1_ccif_send_q(ctx, MTK_CCIF_H2D_RINGQ4);
}

static void mtk_md1_q4_record_fs_stat(struct mtk_md1_boot *ctx, u16 op_id,
					const char *cls, int fs_status,
					bool denied)
{
	unsigned long flags;
	bool post_hs3 = ctx->hs_ctx.hs3_verified;
	s32 norm_st;
	u32 i;

	if (fs_status < 0 ||
	    op_id == MTK_CCCI_FS_OP_GETDRIVE ||
	    op_id == MTK_CCCI_FS_OP_FINDFIRST ||
	    op_id == MTK_CCCI_FS_OP_FINDNEXT)
		norm_st = fs_status;
	else
		norm_st = 0;

	spin_lock_irqsave(&ctx->lock, flags);
	for (i = 0U; i < ctx->fs_stat_cnt; i++) {
		struct mtk_md1_fs_stat_bucket *b = &ctx->fs_stat_buckets[i];

		if (b->op_id == op_id && b->post_hs3 == post_hs3 &&
		    b->denied == denied && b->status == norm_st &&
		    strcmp(b->path_class, cls) == 0) {
			b->count++;
			spin_unlock_irqrestore(&ctx->lock, flags);
			return;
		}
	}
	if (ctx->fs_stat_cnt < MD1_FS_MAX_STAT_BUCKETS) {
		struct mtk_md1_fs_stat_bucket *b =
			&ctx->fs_stat_buckets[ctx->fs_stat_cnt++];

		b->op_id = op_id;
		b->post_hs3 = post_hs3;
		b->denied = denied;
		b->status = norm_st;
		b->path_class = cls;
		b->count = 1U;
	} else {
		ctx->fs_stat_overflow++;
	}
	spin_unlock_irqrestore(&ctx->lock, flags);
}

static void mtk_md1_q4_on_fs_done(void *priv, u32 handled_idx, size_t full_len,
				  const struct mtk_ccci_fs_req *req,
				  int fs_status, size_t reply_len,
				  const char *path_class, bool denied,
				  u32 tx_frags, u16 first_tx_seq,
				  u16 last_tx_seq)
{
	struct mtk_md1_boot *ctx = priv;
	const char *cls = path_class ? path_class : "none";

	if (fs_status >= 0)
		ctx->fs_ok_cnt++;
	else if (!denied)
		ctx->fs_err_cnt++;
	if (path_class && strcmp(path_class, "unknown-drive") == 0)
		ctx->fs_unknown_drv_cnt++;
	mtk_md1_q4_record_fs_stat(ctx, req->op_id, cls, fs_status, denied);
	if (denied && ctx->fs_denied_cnt <= 40U)
		dev_info(ctx->dev,
			 "Q4 FS[%u] DENIED: op=0x%04x class=%s status=%d\n",
			 handled_idx, req->op_id, cls, fs_status);

	dev_dbg(ctx->dev,
		"Q4 FS[%u] RX/TX: len=%zu seq=%u op=0x%04x status=%d reply_len=%zu class=%s%s\n",
		handled_idx, full_len, req->seq_num, req->op_id,
		fs_status, reply_len,
		path_class ? path_class : "none",
		denied ? " (policy-denied)" : "");
	if (req->op_id == MTK_CCCI_FS_OP_GETDRIVE && req->argc >= 3U &&
	    req->args[0].len >= 4U && req->args[1].len >= 4U &&
	    req->args[2].len >= 4U) {
		dev_dbg(ctx->dev,
			"Q4 FS[%u] GETDRIVE args: type=0x%x serial=0x%x alt=0x%x status=%d\n",
			handled_idx,
			get_unaligned_le32(req->args[0].data),
			get_unaligned_le32(req->args[1].data),
			get_unaligned_le32(req->args[2].data),
			fs_status);
	}
	if (path_class && strcmp(path_class, "unknown-drive") == 0 &&
	    req->argc >= 1U && req->args[0].len >= 2U) {
		u8 drv_byte = req->args[0].data[0];

		dev_dbg(ctx->dev,
			"Q4 FS[%u] unknown-drive: op=0x%04x drv=0x%02x status=%d\n",
			handled_idx, req->op_id, drv_byte, fs_status);
	}
	if (fs_status < 0 &&
	    (req->op_id == MTK_CCCI_FS_OP_OPEN ||
	     req->op_id == MTK_CCCI_FS_OP_OPENHINT) &&
	    req->argc >= 2U && req->args[1].len >= 4U) {
		dev_dbg(ctx->dev,
			"Q4 FS[%u] OPEN err: op=0x%04x flags=0x%08x class=%s status=%d\n",
			handled_idx, req->op_id,
			get_unaligned_le32(req->args[1].data),
			path_class ? path_class : "none", fs_status);
	}
	if (fs_status < 0 && req->op_id == MTK_CCCI_FS_OP_CMPT_READ &&
	    req->argc >= 2U &&
	    req->args[1].len >= MTK_CCCI_FS_CMPT_PARA_SIZE) {
		const u8 *para = req->args[1].data;

		dev_dbg(ctx->dev,
			"Q4 FS[%u] CMPT_READ err: opid=0x%x flag=0x%x len=%u class=%s status=%d\n",
			handled_idx,
			get_unaligned_le32(para + 0x00U),
			get_unaligned_le32(para + 0x0cU),
			get_unaligned_le32(para + 0x20U),
			path_class ? path_class : "none", fs_status);
	}
	if (tx_frags > 1U)
		dev_dbg(ctx->dev,
			"Q4 FS[%u] TX_FRAG: op=0x%04x frags=%u tx_seq=%u..%u reply_len=%zu\n",
			handled_idx, req->op_id, tx_frags,
			first_tx_seq, last_tx_seq, reply_len);
}

static int mtk_md1_ccif_poll_fs(void *priv, u32 *handled_out,
				bool *policy_stop_out)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_md1_smem_entry_info *ccism_smem;
	const struct mtk_md1_fs_env fs_env = {
		.priv = ctx,
		.scratch = (fs_scratch_roots ||
			    (fs_real_roots && ctx->real_roots_active)) ?
			   ctx->scratch_fs : NULL,
		.allow_real_roots = fs_real_roots && ctx->real_roots_active,
		.open_ro = mtk_md1_fs_open_ro,
		.open_file = mtk_md1_fs_open_file,
		.handle_class = mtk_md1_fs_handle_class,
		.get_size = mtk_md1_fs_get_size,
		.seek = mtk_md1_fs_seek,
		.read = mtk_md1_fs_read,
		.write = mtk_md1_fs_write,
		.close = mtk_md1_fs_close,
		.close_all = mtk_md1_fs_close_all_handles,
		.get_attributes = mtk_md1_fs_get_attributes,
		.get_file_detail = mtk_md1_fs_get_file_detail,
		.get_disk_info = mtk_md1_fs_get_disk_info,
		.get_cluster_size = mtk_md1_fs_get_cluster_size,
		.mkdir = mtk_md1_fs_mkdir_real,
		.rmdir = mtk_md1_fs_rmdir_real,
		.unlink = mtk_md1_fs_unlink_real,
		.xdelete = mtk_md1_fs_xdelete_real,
		.rename = mtk_md1_fs_rename_real,
		.move = mtk_md1_fs_move_real,
		.find_first = mtk_md1_fs_find_first_real,
		.find_next = mtk_md1_fs_find_next_real,
		.find_close = mtk_md1_fs_find_close_real,
		.restore_file = mtk_md1_fs_restore_real,
	};
	struct mtk_md1_q4_fs_io io;
	void *smem_va;
	u32 q4_off = 0, q4_rx = 0, q4_tx = 0, q4_span;
	u32 handled = 0;
	int rc;

	if (handled_out)
		*handled_out = 0;
	if (policy_stop_out)
		*policy_stop_out = false;

	if (!allow_md1_release)
		return -EPERM;

	ccism_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU];
	if (!ccism_smem->valid || !ccism_smem->ap_phy ||
	    ccism_smem->size < MTK_CCIF_GEN97_SMEM_TOTAL_SIZE)
		return -ENODATA;

	if (mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_FS_Q_IDX, false,
					    &q4_off, &q4_rx, &q4_tx))
		return -EINVAL;
	q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;
	if (q4_off > ccism_smem->size || q4_span > ccism_smem->size - q4_off)
		return -EINVAL;

	smem_va = memremap((resource_size_t)ccism_smem->ap_phy,
			   ccism_smem->size, MEMREMAP_WC);
	if (!smem_va)
		return -ENOMEM;

	rmb(); /* Observe latest MD1 writes in Q4 before reading */
	memset(&io, 0, sizeof(io));
	io.priv = ctx;
	io.q4_rb = (u8 *)smem_va + q4_off;
	io.q4_span = q4_span;
	io.fs_env = &fs_env;
	io.rx_slots = ctx->fs_rx_slots;
	io.rx_pkt_buf = ctx->fs_rx_pkt_buf;
	io.rx_pkt_cap = sizeof(ctx->fs_rx_pkt_buf);
	io.read_buf = ctx->fs_read_buf;
	io.read_cap = sizeof(ctx->fs_read_buf);
	io.reply_buf = ctx->fs_reply_buf;
	io.reply_cap = sizeof(ctx->fs_reply_buf);
	io.tx_frag_buf = ctx->fs_tx_frag_buf;
	io.tx_frag_cap = sizeof(ctx->fs_tx_frag_buf);
	io.tx_seq_io = &ctx->fs_tx_seq;
	io.assert_bit = (ctx->hs_ctx.fsm.state == MTK_CCCI_HS_WAIT_HS3);
	io.handled_cnt_io = &ctx->fs_handled_cnt;
	io.denied_cnt_io = &ctx->fs_denied_cnt;
	io.max_poll_pkts = MD1_FS_MAX_POLL_PKTS;
	io.max_denied_pkts = MD1_FS_MAX_DENIED_PKTS;
	io.send_q4 = mtk_md1_q4_send;
	io.on_fs_done = mtk_md1_q4_on_fs_done;
	io.last_fs_op = ctx->hs_ctx.last_fs_op;
	io.last_fs_status = ctx->hs_ctx.last_fs_status;

	rc = mtk_md1_handle_q4_fs(&io, &handled, policy_stop_out);

	if (io.fs_observed)
		ctx->fs_observed = true;
	ctx->hs_ctx.last_fs_op = io.last_fs_op;
	ctx->hs_ctx.last_fs_status = io.last_fs_status;
	ctx->hs_ctx.fs_denied_cnt = ctx->fs_denied_cnt;

	switch (io.err_stage) {
	case MTK_MD1_Q4_ERR_DEQUEUE:
		dev_warn(ctx->dev, "Q4 FS RX dequeue err=%d\n", rc);
		break;
	case MTK_MD1_Q4_ERR_REASSEMBLE:
		dev_warn(ctx->dev, "Q4 FS RX reassemble err=%d len=%zu\n",
			 rc, io.err_len);
		break;
	case MTK_MD1_Q4_ERR_PARSE:
		dev_warn(ctx->dev, "Q4 FS RX parse err=%d len=%zu\n",
			 rc, io.err_len);
		break;
	case MTK_MD1_Q4_ERR_DISPATCH:
		dev_warn(ctx->dev,
			 "Q4 FS op=0x%04x unsupported/err (%d); stopping without guessing\n",
			 io.last_fs_op, rc);
		break;
	case MTK_MD1_Q4_ERR_TX_FRAG:
		dev_err(ctx->dev, "Q4 FS TX frag err=%d\n", rc);
		break;
	case MTK_MD1_Q4_ERR_TX_ENQUEUE:
		dev_err(ctx->dev, "Q4 FS TX ring enqueue err=%d\n", rc);
		break;
	case MTK_MD1_Q4_ERR_CCIF_SEND:
		dev_err(ctx->dev, "Q4 CCIF H2D_RINGQ4 trigger err=%d\n", rc);
		break;
	case MTK_MD1_Q4_ERR_NONE:
		break;
	}

	memunmap(smem_va);
	if (handled_out)
		*handled_out = handled;
	return rc;
}

static int mtk_md1_ccif_poll_rpc(void *priv, u32 *handled_out,
				 bool *fs_seen_out, u32 *unhandled_op_out)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_md1_smem_entry_info *ccism_smem;
	const struct mtk_md1_rpc_env rpc_env = {
		.priv = ctx,
		.lookup_gpio_num = mtk_md1_rpc_lookup_gpio_num,
		.get_gpio_val = mtk_md1_rpc_get_gpio_val,
		.lookup_eint_attr = mtk_md1_rpc_lookup_eint_attr,
		.query_dtsi_u32 = mtk_md1_rpc_query_dtsi_u32,
		.get_trng_u32 = mtk_md1_rpc_get_trng_u32,
		.handle_amms_drdi = mtk_md1_rpc_handle_amms_drdi,
	};
	void *smem_va;
	u32 q1_off = 0, q1_rx = 0, q1_tx = 0, q1_span;
	u32 i, handled = 0;
	int rc = 0;

	if (handled_out)
		*handled_out = 0;
	if (fs_seen_out)
		*fs_seen_out = false;
	if (unhandled_op_out)
		*unhandled_op_out = 0;

	if (!allow_md1_release)
		return -EPERM;

	ccism_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU];
	if (!ccism_smem->valid || !ccism_smem->ap_phy ||
	    ccism_smem->size < MTK_CCIF_GEN97_SMEM_TOTAL_SIZE)
		return -ENODATA;

	if (mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_RPC_Q_IDX, false,
					    &q1_off, &q1_rx, &q1_tx))
		return -EINVAL;
	q1_span = MTK_CCCI_RINGBUF_CTL_LEN + q1_rx + q1_tx;
	if (q1_off > ccism_smem->size || q1_span > ccism_smem->size - q1_off)
		return -EINVAL;

	smem_va = memremap((resource_size_t)ccism_smem->ap_phy,
			   ccism_smem->size, MEMREMAP_WC);
	if (!smem_va)
		return -ENOMEM;

	rmb(); /* Observe latest MD1 writes in Q1 and Q4 before reading */
	for (i = 0; i < MD1_RPC_MAX_POLL_PKTS; i++) {
		struct mtk_ccci_rpc_req req;
		size_t req_len = 0, reply_len = 0;
		u16 rx_ch = 0, rx_seq = 0;
		bool is_rpc = false;
		bool redact_val = false;
		bool assert_bit;
		char arg_name[65];

		rc = mtk_ccci_ringbuf_dequeue_rx((u8 *)smem_va + q1_off,
						 q1_span, ctx->rpc_req_buf,
						 sizeof(ctx->rpc_req_buf),
						 &req_len);
		if (rc == -EAGAIN) {
			rc = 0;
			break;
		}
		if (rc) {
			dev_warn(ctx->dev, "Q1 RPC RX dequeue err=%d\n", rc);
			break;
		}

		rc = mtk_md1_q1_classify_rx(ctx->rpc_req_buf, req_len,
					    &rx_ch, &rx_seq, &is_rpc);
		if (rc) {
			dev_warn(ctx->dev,
				 "Q1 RX malformed pkt err=%d len=%zu\n",
				 rc, req_len);
			break;
		}
		if (!is_rpc) {
			dev_info_ratelimited(ctx->dev,
					     "Q1 RX non-RPC ch=%u seq=%u len=%zu (dropped)\n",
					     rx_ch, rx_seq, req_len);
			continue;
		}

		rc = mtk_ccci_rpc_parse_req(ctx->rpc_req_buf, req_len, &req);
		if (rc) {
			dev_warn(ctx->dev,
				 "Q1 RPC RX parse err=%d len=%zu\n",
				 rc, req_len);
			break;
		}

		ctx->hs_ctx.last_rpc_op = req.op_id;
		arg_name[0] = '\0';
		if ((req.op_id == MTK_CCCI_RPC_OP_GET_TDD_EINT_NUM ||
		     req.op_id == MTK_CCCI_RPC_OP_GET_GPIO_NUM ||
		     req.op_id == MTK_CCCI_RPC_OP_GET_EINT_ATTR ||
		     req.op_id == MTK_CCCI_RPC_OP_QUERY_AP_SYS_PROP) &&
		    req.para_num > 0 && req.args[0].len > 0) {
			mtk_md1_copy_sanitized_ascii(arg_name, sizeof(arg_name),
						     req.args[0].data,
						     req.args[0].len);
		} else if (req.op_id == MTK_CCCI_RPC_OP_DTSI_QUERY &&
			   req.para_num == 1 &&
			   req.args[0].len == MTK_CCCI_RPC_DTSI_IN_SIZE) {
			mtk_md1_copy_sanitized_ascii(arg_name, sizeof(arg_name),
						     req.args[0].data + 2U,
						     64U);
		}

		dev_info(ctx->dev,
			 "Q1 RPC RX: len=%zu seq=%u assert=%d rsv=%u op=0x%04x para=%u lens=(%u,%u,%u) name=%s\n",
			 req_len, req.seq_num, req.assert_bit, req.reserved,
			 req.op_id, req.para_num,
			 req.para_num > 0 ? req.args[0].len : 0U,
			 req.para_num > 1 ? req.args[1].len : 0U,
			 req.para_num > 2 ? req.args[2].len : 0U,
			 arg_name[0] ? arg_name : "-");

		assert_bit = (ctx->hs_ctx.fsm.state == MTK_CCCI_HS_WAIT_HS3);
		rc = mtk_md1_dispatch_rpc_req(&req, &rpc_env,
					      &ctx->rpc_tx_seq, assert_bit,
					      ctx->rpc_reply_buf,
					      sizeof(ctx->rpc_reply_buf),
					      &reply_len, &redact_val);
		if (rc) {
			if (rc == -EOPNOTSUPP && unhandled_op_out)
				*unhandled_op_out = req.op_id;
			dev_warn(ctx->dev,
				 "Q1 RPC op=0x%04x unsupported/err (%d); stopping without guessing\n",
				 req.op_id, rc);
			break;
		}

		rc = mtk_ccci_ringbuf_enqueue_tx((u8 *)smem_va + q1_off,
						 q1_span, ctx->rpc_reply_buf,
						 reply_len);
		if (rc) {
			dev_err(ctx->dev, "Q1 RPC TX ring enqueue err=%d\n", rc);
			break;
		}
		wmb(); /* Ensure Q1 TX ringbuf payload & write ptr land first */

		rc = mtk_md1_ccif_send_q(ctx, MTK_CCIF_H2D_RINGQ1);
		if (rc) {
			dev_err(ctx->dev, "Q1 CCIF H2D_RINGQ1 trigger err=%d\n",
				rc);
			break;
		}

		handled++;
		ctx->rpc_handled_cnt++;
		dev_info(ctx->dev,
			 "Q1 RPC TX: op=0x%04x reply_len=%zu next_seq=%u val=%s\n",
			 req.op_id, reply_len, ctx->rpc_tx_seq,
			 redact_val ? "<redacted>" : "ok");
	}

	memunmap(smem_va);

	if (handled_out)
		*handled_out = handled;
	return rc;
}

static int mtk_md1_ccif_wait_ctrl_msg(void *priv, void *buf, size_t cap,
				      size_t *out_len, u32 timeout_ms)
{
	struct mtk_md1_boot *ctx = priv;
	const struct mtk_md1_smem_entry_info *ccism_smem;
	unsigned long deadline;
	void *smem_va;
	u32 q1_off = 0, q1_rx = 0, q1_tx = 0, q1_span;
	u32 q4_off = 0, q4_rx = 0, q4_tx = 0, q4_span;
	int rc = -ETIMEDOUT;

	if (!allow_md1_release)
		return -EPERM;

	if (!buf || !out_len)
		return -EINVAL;

	*out_len = 0;
	ccism_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU];
	if (!ccism_smem->valid || !ccism_smem->ap_phy ||
	    ccism_smem->size < MTK_CCIF_GEN97_SMEM_TOTAL_SIZE)
		return -ENODATA;

	if (mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_RPC_Q_IDX, false,
					    &q1_off, &q1_rx, &q1_tx) ||
	    mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_FS_Q_IDX, false,
					    &q4_off, &q4_rx, &q4_tx))
		return -EINVAL;
	q1_span = MTK_CCCI_RINGBUF_CTL_LEN + q1_rx + q1_tx;
	q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;

	smem_va = memremap((resource_size_t)ccism_smem->ap_phy,
			   ccism_smem->size, MEMREMAP_WC);
	if (!smem_va)
		return -ENOMEM;

	deadline = jiffies + msecs_to_jiffies(timeout_ms);
	for (;;) {
		struct mtk_ccci_ringbuf_info rb_info, q1_info, q4_info;
		u32 seen_irq0 = 0, seen_irq1 = 0;
		u32 rchnum;
		unsigned long step;

		if (READ_ONCE(ctx->wdt_irq_cnt) > 0) {
			rc = -EIO;
			break;
		}

		rchnum = mtk_md1_read_irq_snapshot(ctx, &seen_irq0, &seen_irq1);
		if (rchnum & CCIF_EX_CH_MASK) {
			dev_warn(ctx->dev,
				 "CCIF exception channel raised while waiting Q0 (rchnum=0x%08x q0_hdr=0x%08x 0x%08x)\n",
				 rchnum,
				 get_unaligned_le32((const u8 *)smem_va + 0x00),
				 get_unaligned_le32((const u8 *)smem_va + 0x04));
			rc = -EPROTO;
			break;
		}

		rmb(); /* Observe latest SMEM writes from MD1 before inspecting rings */
		rc = mtk_ccci_q0_ringbuf_inspect(smem_va,
						 MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
						 &rb_info);
		if (rc == 0) {
			if (rb_info.rx_len != MTK_CCIF_GEN97_Q0_RX_SIZE ||
			    rb_info.tx_len != MTK_CCIF_GEN97_Q0_TX_SIZE) {
				rc = -EPROTO;
				break;
			}
			rc = mtk_ccci_q0_ringbuf_dequeue_ro(
				smem_va, MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
				&ctx->ccism_q0_rx_cursor, buf, cap, out_len);
			if (rc != -EAGAIN)
				break;
		}

		if (mtk_ccci_ringbuf_inspect_q((const u8 *)smem_va + q1_off,
					       q1_span, &q1_info) == 0 &&
		    q1_info.rx_read != q1_info.rx_write) {
			rc = -EAGAIN;
			break;
		}

		if (mtk_ccci_ringbuf_inspect_q((const u8 *)smem_va + q4_off,
					       q4_span, &q4_info) == 0 &&
		    q4_info.rx_read != q4_info.rx_write) {
			rc = -EAGAIN;
			break;
		}

		if (timeout_ms == 0 || time_after_eq(jiffies, deadline)) {
			if (rc == 0 || rc == -EAGAIN)
				rc = -ETIMEDOUT;
			break;
		}

		step = min_t(unsigned long, deadline - jiffies,
			     msecs_to_jiffies(50U));
		wait_event_timeout(ctx->hs1_wq,
				   mtk_md1_read_irq_snapshot(ctx, NULL, NULL) &
				   CCIF_EX_CH_MASK ||
				   READ_ONCE(ctx->irq0_cnt) != seen_irq0 ||
				   READ_ONCE(ctx->irq1_cnt) != seen_irq1 ||
				   READ_ONCE(ctx->wdt_irq_cnt) > 0,
				   step);
	}

	if (rc && rc != -ETIMEDOUT && rc != -EAGAIN)
		dev_warn(ctx->dev,
			 "CCISM Q0 (0x13) read-only dequeue rc=%d cursor=0x%x irq0=%u irq1=%u wdt=%u\n",
			 rc, ctx->ccism_q0_rx_cursor,
			 READ_ONCE(ctx->irq0_cnt), READ_ONCE(ctx->irq1_cnt),
			 READ_ONCE(ctx->wdt_irq_cnt));

	memunmap(smem_va);
	return rc;
}

static int release_md1_and_verify_hs1(struct mtk_md1_boot *ctx)
{
	struct arm_smccc_res res;
	enum mtk_md1_boot_status_class status_cls;
	const struct mtk_md1_ccif_ops ops = {
		.priv = ctx,
		.boot_timeout_ms = MTK_CCCI_BOOT_TIMEOUT_MS,
		.now_ms = mtk_md1_ccif_now_ms,
		.wait_hs1 = mtk_md1_ccif_wait_hs1,
		.send_hs2 = mtk_md1_ccif_send_hs2,
		.poll_rpc = mtk_md1_ccif_poll_rpc,
		.poll_fs = mtk_md1_ccif_poll_fs,
		.wait_ctrl_msg = mtk_md1_ccif_wait_ctrl_msg,
	};
	unsigned long flags;
	u32 sram[CCIF_HS1_LOG_WORDS];
	u32 rchnum, irq0_cnt, irq1_cnt, wdt_cnt, boot0, boot1, expected, i;
	bool got_hs1;
	int hs_rc;

	if (!allow_md1_release)
		return -EPERM;

	ctx->ccism_q0_rx_cursor = MTK_CCCI_RB_CURSOR_INIT;
	ctx->rpc_tx_seq = 0;
	ctx->rpc_handled_cnt = 0;
	ctx->fs_tx_seq = 0;
	ctx->fs_handled_cnt = 0;
	ctx->fs_denied_cnt = 0;
	ctx->fs_ok_cnt = 0;
	ctx->fs_err_cnt = 0;
	ctx->fs_unknown_drv_cnt = 0;
	ctx->fs_observed = false;
	ctx->fs_logged = false;
	ctx->fs_summary_logged = false;

	/* md_cd_let_md_go: BL31 writes 1 to MD boot_slave 0x20000024 */
	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_LET_MD_GO, 0, 0, 0, 0, 0, &res);
	dev_info(ctx->dev, "SMC LET_MD_GO: a0=0x%lx status0=0x%lx status1=0x%lx slave=0x%lx\n",
		 res.a0, res.a1, res.a2, res.a3);

	hs_rc = mtk_md1_run_hs_sequence(&ctx->hs_ctx, &ctx->lk_layout, &ops,
					allow_md1_release);
	mtk_md1_fs_close_all_handles(ctx);

	spin_lock_irqsave(&ctx->lock, flags);
	got_hs1 = ctx->hs1_captured;
	for (i = 0; i < CCIF_HS1_LOG_WORDS; i++)
		sram[i] = get_unaligned_le32(ctx->hs1_buf + i * 4U);
	rchnum = ctx->last_rchnum;
	irq0_cnt = ctx->irq0_cnt;
	irq1_cnt = ctx->irq1_cnt;
	wdt_cnt = ctx->wdt_irq_cnt;
	spin_unlock_irqrestore(&ctx->lock, flags);

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_GET_BOOT_STATUS, 0, 0, 0, 0, 0, &res);
	boot0 = (u32)res.a1;
	boot1 = (u32)res.a2;
	expected = mtk_md1_expected_boot_status(ctx->md_gen, ctx->md_sub_ver);
	status_cls = mtk_md1_classify_boot_status(boot0, sram[0], expected);

	dev_info(ctx->dev,
		 "post-release (hs_rc=%d fsm=%d fail=%d): boot0=0x%08x (exp=0x%08x, %s) boot1=0x%08x irq=(%u,%u) wdt_irq=%u rchnum=0x%08x ex=%d\n",
		 hs_rc, ctx->hs_ctx.fsm.state, ctx->hs_ctx.fsm.fail_reason,
		 boot0, expected, mtk_md1_boot_status_desc(status_cls),
		 boot1, irq0_cnt, irq1_cnt, wdt_cnt, rchnum,
		 !!(rchnum & CCIF_EX_CH_MASK));
	dev_info(ctx->dev,
		 "AP_CCIF0 regs: CON=0x%08x BUSY=0x%08x START=0x%08x RCH=0x%08x MASK0=0x%08x MASK1=0x%08x\n",
		 readl(ctx->ap_ccif + CCIF_CON),
		 readl(ctx->ap_ccif + CCIF_BUSY),
		 readl(ctx->ap_ccif + CCIF_START),
		 readl(ctx->ap_ccif + CCIF_RCHNUM),
		 readl(ctx->ap_ccif + CCIF_IRQ0_MASK),
		 readl(ctx->ap_ccif + CCIF_IRQ1_MASK));
	dev_info(ctx->dev,
		 "AP_CCIF0 SRAM[0..7]: %08x %08x %08x %08x %08x %08x %08x %08x\n",
		 sram[0], sram[1], sram[2], sram[3],
		 sram[4], sram[5], sram[6], sram[7]);
	dev_info(ctx->dev,
		 "AP_CCIF0 SRAM[8..15]: %08x %08x %08x %08x %08x %08x %08x %08x\n",
		 sram[8], sram[9], sram[10], sram[11],
		 sram[12], sram[13], sram[14], sram[15]);
	dev_info(ctx->dev,
		 "HS1 match=%d parsed=%d (data0=0x%08x seq=%u feat_q=%d) hs2_sent=%d (sram=%u smem=%u) hs3=%d rpc=%u last_rpc=0x%04x rpc_unhandled=%d fs_seen=%d fs=%u fs_denied=%u last_fs=0x%04x fs_st=%d fs_unhandled=%d fs_pol_stop=%d\n",
		 got_hs1, ctx->hs_ctx.hs1_parsed, sram[0],
		 ctx->hs_ctx.hs1.seq_num, ctx->hs_ctx.hs1.has_feature_query,
		 ctx->hs_ctx.hs2_sent, ctx->hs_ctx.hs2_res.sram_len,
		 ctx->hs_ctx.hs2_res.smem_len, ctx->hs_ctx.hs3_verified,
		 ctx->hs_ctx.rpc_handled_cnt, ctx->hs_ctx.last_rpc_op,
		 ctx->hs_ctx.rpc_unhandled, ctx->hs_ctx.fs_req_observed,
		 ctx->hs_ctx.fs_handled_cnt, ctx->hs_ctx.fs_denied_cnt,
		 ctx->hs_ctx.last_fs_op, ctx->hs_ctx.last_fs_status,
		 ctx->hs_ctx.fs_unhandled, ctx->hs_ctx.fs_policy_stopped);

	if (hs_rc == 0) {
		dev_info(ctx->dev,
			 "HS3 verified: data0=0x%08x ch=%u seq=%u assert=%d boot_ready_id=0x%08x\n",
			 ctx->hs_ctx.hs3.data0, ctx->hs_ctx.hs3.channel,
			 ctx->hs_ctx.hs3.seq_num, ctx->hs_ctx.hs3.assert_bit,
			 ctx->hs_ctx.hs3.boot_ready_id);
		if (rchnum & ~CCIF_HS1_CH_BIT)
			mtk_md1_dump_ee_and_queues(ctx, "post-hs3");
	} else {
		mtk_md1_dump_ee_and_queues(ctx, "hs-fail");
	}

	if (!got_hs1)
		dev_warn(ctx->dev, "CCIF HS1 pattern not observed within %u ms (%s)\n",
			 ctx->hs_ctx.fsm.boot_timeout_ms,
			 mtk_md1_boot_status_desc(status_cls));
	else if (hs_rc == -ENODATA)
		dev_warn(ctx->dev,
			 "HS2 TX disabled due to unknown/missing runtime fields (feat_mask=0x%llx smem_mask=0x%llx boot_id_unk=%d sbp_unk=%d sib_unk=%d c_smem_unk=%d bank0_unk=%d)\n",
			 (unsigned long long)ctx->hs_ctx.unknowns.missing_feature_mask,
			 (unsigned long long)ctx->hs_ctx.unknowns.missing_smem_user_mask,
			 ctx->hs_ctx.unknowns.missing_booting_start_id,
			 ctx->hs_ctx.unknowns.missing_sbp_code,
			 ctx->hs_ctx.unknowns.missing_sib_size,
			 ctx->hs_ctx.unknowns.missing_c_smem_range,
			 ctx->hs_ctx.unknowns.missing_bank0_size);
	else if (ctx->hs_ctx.unknowns.ccism_q0_ring_unknown)
		dev_warn(ctx->dev,
			 "HS2 sent (sram=%u smem=%u); HS3 SMEM_USER_CCISM_MCU (0x13) Q0 ring layout unknown, HS3 dequeue disabled\n",
			 ctx->hs_ctx.hs2_res.sram_len,
			 ctx->hs_ctx.hs2_res.smem_len);

	if (hs_rc) {
		dev_err(ctx->dev,
			"MD1 release/handshake failed: hs_rc=%d (fsm=%d fail=%d)\n",
			hs_rc, ctx->hs_ctx.fsm.state,
			ctx->hs_ctx.fsm.fail_reason);
		return hs_rc;
	}

	if (!got_hs1) {
		dev_err(ctx->dev, "MD1 HS1 missing despite hs_rc=0\n");
		return -ETIMEDOUT;
	}

	return 0;
}

static irqreturn_t mtk_md1_dpmaif_irq_handler(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	struct mtk_dpmaif_irq_snapshot snap;
	unsigned long flags;
	bool sched_rx = false;
	u32 ul_qdone = 0U;
	u32 txq_num = 0U;
	struct workqueue_struct *wq = NULL;

	spin_lock_irqsave(&ctx->lock, flags);
	if (ctx->dpmaif_active && ctx->dpmaif.hw_initialized &&
	    mtk_dpmaif_plat_handle_irq(&ctx->dpmaif, &snap) == 0) {
		if (snap.ul_err || snap.dl_err)
			dev_warn_ratelimited(ctx->dev,
					     "DPMAIF L2 err irq=%d ul=0x%08x/0x%08x dl=0x%08x/0x%08x\n",
					     irq, snap.ul_isr, snap.ul_mask,
					     snap.dl_isr, snap.dl_mask);
		if (ctx->dpmaif_net_active && ctx->dpmaif_data_active &&
		    ctx->dpmaif_data.started) {
			if (snap.dl_isr & MTK_DPMAIF_DL_INT_QDONE_MSK) {
				(void)mtk_dpmaif_plat_mask_dl_rx(&ctx->dpmaif);
				sched_rx = true;
			}
			ul_qdone = snap.ul_isr & MTK_DPMAIF_UL_INT_QDONE_MSK;
			if (ul_qdone) {
				u8 q;

				txq_num = ctx->dpmaif_data.cfg.txq_num;
				if (txq_num > MTK_DPMAIF_V3_TXQ_NUM)
					txq_num = MTK_DPMAIF_V3_TXQ_NUM;
				for (q = 0U; q < txq_num; q++) {
					if (ul_qdone & BIT(q))
						(void)mtk_dpmaif_plat_mask_ul_tx(&ctx->dpmaif, q);
				}
				wq = ctx->dpmaif_wq;
			}
		}
	}
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (sched_rx)
		(void)mtk_dpmaif_net_schedule_rx(&ctx->dpmaif_net, 0U);
	if (ul_qdone && wq) {
		u8 q;

		for (q = 0U; q < txq_num; q++) {
			if (ul_qdone & BIT(q))
				queue_work(wq, &ctx->dpmaif_tx_work[q]);
		}
	}
	return IRQ_HANDLED;
}

static int mtk_md1_dpmaif_get_clks(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	size_t n_clks = 0, i;
	const char *const *names = mtk_dpmaif_plat_clk_names(&n_clks);

	if (n_clks > ARRAY_SIZE(ctx->dpmaif_clks))
		return -EINVAL;

	for (i = 0; i < n_clks; i++) {
		struct clk *clk = of_clk_get_by_name(ctx->dpmaif_np, names[i]);

		if (IS_ERR(clk)) {
			while (i > 0) {
				i--;
				clk_put(ctx->dpmaif_clks[i]);
				ctx->dpmaif_clks[i] = NULL;
			}
			return PTR_ERR(clk);
		}
		ctx->dpmaif_clks[i] = clk;
	}
	return 0;
}

static void mtk_md1_dpmaif_put_clks(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	size_t i;

	for (i = ARRAY_SIZE(ctx->dpmaif_clks); i > 0; i--) {
		size_t idx = i - 1;

		if (ctx->dpmaif_clks[idx]) {
			clk_put(ctx->dpmaif_clks[idx]);
			ctx->dpmaif_clks[idx] = NULL;
		}
	}
}

static int mtk_md1_dpmaif_enable_clks(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	size_t i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(ctx->dpmaif_clks); i++) {
		ret = clk_prepare_enable(ctx->dpmaif_clks[i]);
		if (ret) {
			while (i > 0) {
				i--;
				clk_disable_unprepare(ctx->dpmaif_clks[i]);
			}
			return ret;
		}
	}
	return 0;
}

static void mtk_md1_dpmaif_disable_clks(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	size_t i;

	for (i = ARRAY_SIZE(ctx->dpmaif_clks); i > 0; i--) {
		size_t idx = i - 1;

		if (ctx->dpmaif_clks[idx])
			clk_disable_unprepare(ctx->dpmaif_clks[idx]);
	}
}

static void mtk_md1_dpmaif_unmap_mmio(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	size_t i;

	for (i = ARRAY_SIZE(ctx->dpmaif_wins); i > 0; i--) {
		size_t idx = i - 1;

		if (ctx->dpmaif_wins[idx]) {
			iounmap(ctx->dpmaif_wins[idx]);
			ctx->dpmaif_wins[idx] = NULL;
		}
	}
}

static int mtk_md1_dpmaif_map_mmio(void *priv, bool need_reset_pd)
{
	struct mtk_md1_boot *ctx = priv;
	size_t i;

	if (!ctx->infracfg_ao || (need_reset_pd && !ctx->infracfg))
		return -ENODEV;

	for (i = 0; i < ARRAY_SIZE(ctx->dpmaif_wins); i++) {
		ctx->dpmaif_wins[i] = of_iomap(ctx->dpmaif_np, (int)i);
		if (!ctx->dpmaif_wins[i]) {
			mtk_md1_dpmaif_unmap_mmio(ctx);
			return -ENOMEM;
		}
	}
	return 0;
}

static int mtk_md1_dpmaif_request_irq(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	int ret;

	ctx->dpmaif_irq = of_irq_get(ctx->dpmaif_np, 0);
	if (ctx->dpmaif_irq <= 0) {
		ctx->dpmaif_irq = 0;
		return -ENODEV;
	}

	ctx->dpmaif_irq_aux = of_irq_get(ctx->dpmaif_np, 1);
	if (ctx->dpmaif_irq_aux <= 0)
		ctx->dpmaif_irq_aux = 0;

	ret = request_irq(ctx->dpmaif_irq, mtk_md1_dpmaif_irq_handler,
			  IRQF_NO_AUTOEN, "mtk-dpmaif", ctx);
	if (ret) {
		ctx->dpmaif_irq = 0;
		ctx->dpmaif_irq_aux = 0;
		return ret;
	}

	return 0;
}

static void mtk_md1_dpmaif_free_irq(void *priv)
{
	struct mtk_md1_boot *ctx = priv;

	if (ctx->dpmaif_irq > 0) {
		free_irq(ctx->dpmaif_irq, ctx);
		ctx->dpmaif_irq = 0;
	}
	ctx->dpmaif_irq_aux = 0;
}

static void mtk_md1_dpmaif_enable_irq(void *priv)
{
	struct mtk_md1_boot *ctx = priv;

	if (ctx->dpmaif_irq > 0)
		enable_irq(ctx->dpmaif_irq);
}

static void mtk_md1_dpmaif_disable_irq(void *priv)
{
	struct mtk_md1_boot *ctx = priv;

	if (ctx->dpmaif_irq > 0)
		disable_irq(ctx->dpmaif_irq);
}

static int mtk_md1_dpmaif_dma_alloc(void *priv, size_t size, bool cacheable,
				    struct mtk_dpmaif_dma_buf *buf)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;
	dma_addr_t dma_handle;
	void *va;

	if (cacheable) {
		va = kzalloc(size, GFP_KERNEL);
		if (!va)
			return -ENOMEM;
		dma_handle = dma_map_single(dma_dev, va, size, DMA_BIDIRECTIONAL);
		if (dma_mapping_error(dma_dev, dma_handle)) {
			kfree(va);
			return -ENOMEM;
		}
	} else {
		va = dma_alloc_coherent(dma_dev, size, &dma_handle, GFP_KERNEL);
		if (!va)
			return -ENOMEM;
	}

	buf->va = va;
	buf->dma_addr = (u64)dma_handle;
	buf->size = size;
	buf->cacheable = cacheable;
	return 0;
}

static void mtk_md1_dpmaif_dma_free(void *priv, struct mtk_dpmaif_dma_buf *buf)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;

	if (!buf || !buf->va)
		return;

	if (buf->cacheable) {
		dma_unmap_single(dma_dev, (dma_addr_t)buf->dma_addr, buf->size,
				 DMA_BIDIRECTIONAL);
		kfree(buf->va);
	} else {
		dma_free_coherent(dma_dev, buf->size, buf->va,
				  (dma_addr_t)buf->dma_addr);
	}
}

static void mtk_md1_dpmaif_dma_sync_dev(void *priv,
					const struct mtk_dpmaif_dma_buf *buf)
{
	struct mtk_md1_boot *ctx = priv;

	if (buf && buf->cacheable && buf->va)
		dma_sync_single_for_device(&ctx->dpmaif_pdev->dev,
					   (dma_addr_t)buf->dma_addr,
					   buf->size, DMA_BIDIRECTIONAL);
}

static void __iomem *mtk_md1_dpmaif_win_base(struct mtk_md1_boot *ctx,
					     enum mtk_dpmaif_mmio_win win)
{
	if (win < MTK_DPMAIF_REG_WIN_COUNT)
		return ctx->dpmaif_wins[win];
	if (win == MTK_DPMAIF_WIN_INFRACFG_AO)
		return ctx->infracfg_ao;
	if (win == MTK_DPMAIF_WIN_INFRACFG)
		return ctx->infracfg;
	return NULL;
}

static u32 mtk_md1_dpmaif_read32(void *priv, enum mtk_dpmaif_mmio_win win,
				 u32 off)
{
	void __iomem *base = mtk_md1_dpmaif_win_base(priv, win);

	return base ? readl(base + off) : 0U;
}

static void mtk_md1_dpmaif_write32(void *priv, enum mtk_dpmaif_mmio_win win,
				   u32 off, u32 val)
{
	void __iomem *base = mtk_md1_dpmaif_win_base(priv, win);

	if (base) {
		writel(val, base + off);
		mb(); /* Preserve MMIO ordering across DPMAIF/INFRA windows */
	}
}

static void mtk_md1_dpmaif_udelay(void *priv, unsigned int usecs)
{
	(void)priv;
	udelay(usecs);
}

static void *mtk_md1_dpmaif_mem_alloc(void *priv, size_t size)
{
	(void)priv;
	return kvzalloc(size, GFP_KERNEL);
}

static void mtk_md1_dpmaif_mem_free(void *priv, void *ptr)
{
	(void)priv;
	kvfree(ptr);
}

static struct sk_buff *mtk_md1_dpmaif_rx_skb_alloc(void *priv, u32 size)
{
	(void)priv;
	return __dev_alloc_skb(size, GFP_ATOMIC);
}

static void mtk_md1_dpmaif_skb_free(void *priv, struct sk_buff *skb)
{
	(void)priv;
	dev_kfree_skb_any(skb);
}

static int mtk_md1_dpmaif_rx_skb_set_data(void *priv, struct sk_buff *skb,
					  u32 offset, u32 len)
{
	(void)priv;

	skb->len = 0;
	skb_reset_tail_pointer(skb);
	skb_reserve(skb, offset);
	if (skb_tailroom(skb) < (int)len)
		return -ENOBUFS;

	skb_put(skb, len);
	return 0;
}

static struct page *mtk_md1_dpmaif_rx_frag_alloc(void *priv, u32 size,
						 u32 *offset_out)
{
	struct page *page;
	void *vaddr;

	(void)priv;
	vaddr = netdev_alloc_frag(size);
	if (!vaddr)
		return NULL;

	page = virt_to_head_page(vaddr);
	*offset_out = (u32)((u8 *)vaddr - (u8 *)page_address(page));
	return page;
}

static void mtk_md1_dpmaif_rx_frag_free(void *priv, struct page *page)
{
	(void)priv;
	put_page(page);
}

static int mtk_md1_dpmaif_rx_skb_add_frag(void *priv, struct sk_buff *skb,
					  struct page *page, u32 offset,
					  u32 len, u32 truesize)
{
	struct skb_shared_info *shinfo = skb_shinfo(skb);

	(void)priv;
	if (shinfo->nr_frags >= MAX_SKB_FRAGS)
		return -EINVAL;

	skb_add_rx_frag(skb, shinfo->nr_frags, page, offset, len, truesize);
	return 0;
}

static int mtk_md1_dpmaif_dma_map_rx_skb(void *priv, struct sk_buff *skb,
					 u32 size, u64 *dma_addr_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;
	dma_addr_t addr;

	addr = dma_map_single(dma_dev, skb->data, size, DMA_FROM_DEVICE);
	if (dma_mapping_error(dma_dev, addr))
		return -ENOMEM;

	*dma_addr_out = (u64)addr;
	return 0;
}

static void mtk_md1_dpmaif_dma_unmap_rx_skb(void *priv, u64 dma_addr, u32 size)
{
	struct mtk_md1_boot *ctx = priv;

	dma_unmap_single(&ctx->dpmaif_pdev->dev, (dma_addr_t)dma_addr, size,
			 DMA_FROM_DEVICE);
}

static int mtk_md1_dpmaif_dma_map_rx_frag(void *priv, struct page *page,
					  u32 offset, u32 size,
					  u64 *dma_addr_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;
	dma_addr_t addr;

	addr = dma_map_page(dma_dev, page, offset, size, DMA_FROM_DEVICE);
	if (dma_mapping_error(dma_dev, addr))
		return -ENOMEM;

	*dma_addr_out = (u64)addr;
	return 0;
}

static void mtk_md1_dpmaif_dma_unmap_rx_frag(void *priv, u64 dma_addr,
					     u32 size)
{
	struct mtk_md1_boot *ctx = priv;

	dma_unmap_page(&ctx->dpmaif_pdev->dev, (dma_addr_t)dma_addr, size,
		       DMA_FROM_DEVICE);
}

static void mtk_md1_dpmaif_dma_sync_pit_cpu(void *priv,
					    const struct mtk_dpmaif_dma_buf *buf,
					    size_t offset, size_t len)
{
	struct mtk_md1_boot *ctx = priv;

	dma_sync_single_range_for_cpu(&ctx->dpmaif_pdev->dev,
				      (dma_addr_t)buf->dma_addr, offset, len,
				      DMA_BIDIRECTIONAL);
}

static int mtk_md1_dpmaif_tx_skb_inspect(void *priv, const struct sk_buff *skb,
					 u32 *pkt_len_out, u8 *ip_ver_out,
					 bool *csum_partial_out,
					 bool *high_prio_out,
					 u16 *seg_lens_out, size_t max_segs,
					 size_t *seg_cnt_out)
{
	const struct skb_shared_info *shinfo = skb_shinfo(skb);
	u32 headlen = skb_headlen(skb);
	u8 nibble;
	size_t i;

	(void)priv;
	if (shinfo->frag_list)
		return -EOPNOTSUPP;
	if (headlen == 0U || headlen > 0xffffU)
		return -EINVAL;
	if (1U + shinfo->nr_frags > max_segs)
		return -EMSGSIZE;

	nibble = skb->data[0] & 0xf0U;
	if (nibble == 0x40U)
		*ip_ver_out = 4U;
	else if (nibble == 0x60U)
		*ip_ver_out = 6U;
	else
		return -EPROTONOSUPPORT;

	*pkt_len_out = skb->len;
	*csum_partial_out = (skb->ip_summed == CHECKSUM_PARTIAL);
	*high_prio_out = !!(skb->mark & MTK_DPMAIF_DATA_TX_PRIO_MARK);
	seg_lens_out[0] = (u16)headlen;

	for (i = 0U; i < shinfo->nr_frags; i++) {
		u32 flen = skb_frag_size(&shinfo->frags[i]);

		if (flen == 0U || flen > 0xffffU)
			return -EINVAL;
		seg_lens_out[i + 1U] = (u16)flen;
	}

	*seg_cnt_out = 1U + shinfo->nr_frags;
	return 0;
}

static int mtk_md1_dpmaif_tx_dma_map_seg(void *priv, const struct sk_buff *skb,
					 size_t seg_idx, u64 *dma_addr_out)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;
	dma_addr_t addr;

	if (seg_idx == 0U) {
		addr = dma_map_single(dma_dev, skb->data, skb_headlen(skb),
				      DMA_TO_DEVICE);
	} else {
		const skb_frag_t *frag = &skb_shinfo(skb)->frags[seg_idx - 1U];

		addr = skb_frag_dma_map(dma_dev, frag, 0, skb_frag_size(frag),
					DMA_TO_DEVICE);
	}

	if (dma_mapping_error(dma_dev, addr))
		return -ENOMEM;

	*dma_addr_out = (u64)addr;
	return 0;
}

static void mtk_md1_dpmaif_tx_dma_unmap_seg(void *priv, u64 dma_addr, u32 len,
					    bool is_frag)
{
	struct mtk_md1_boot *ctx = priv;
	struct device *dma_dev = &ctx->dpmaif_pdev->dev;

	if (is_frag)
		dma_unmap_page(dma_dev, (dma_addr_t)dma_addr, len,
			       DMA_TO_DEVICE);
	else
		dma_unmap_single(dma_dev, (dma_addr_t)dma_addr, len,
				 DMA_TO_DEVICE);
}

static void mtk_md1_dpmaif_schedule_rx_refill(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	unsigned long flags;

	spin_lock_irqsave(&ctx->lock, flags);
	if (ctx->dpmaif_data_active && !ctx->dpmaif_data.tearing_down &&
	    ctx->dpmaif_wq)
		queue_work(ctx->dpmaif_wq, &ctx->dpmaif_rx_refill_work);
	spin_unlock_irqrestore(&ctx->lock, flags);
}

static void mtk_md1_dpmaif_pit_seq_err(void *priv, u32 pit_idx, u8 obs_seq,
				       u8 expect_seq, u64 timeouts, u32 consec)
{
	struct mtk_md1_boot *ctx = priv;

	dev_err_ratelimited(ctx->dev,
			    "DPMAIF RX pit_seq mismatch idx=%u obs=%u exp=%u tmo=%llu consec=%u\n",
			    pit_idx, obs_seq, expect_seq, timeouts, consec);
}

static void mtk_md1_dpmaif_rx_refill_work_fn(struct work_struct *work)
{
	struct mtk_md1_boot *ctx =
		container_of(work, struct mtk_md1_boot, dpmaif_rx_refill_work);

	if (ctx->dpmaif_data_active && !ctx->dpmaif_data.tearing_down)
		(void)mtk_dpmaif_data_refill_rx(&ctx->dpmaif_data);
}

static void mtk_md1_dpmaif_tx_done_work_fn(struct work_struct *work)
{
	struct mtk_md1_boot *ctx;
	u8 q_idx = 0U;
	int ret;

	for (q_idx = 0U; q_idx < MTK_DPMAIF_V3_TXQ_NUM; q_idx++) {
		ctx = container_of(work, struct mtk_md1_boot,
				   dpmaif_tx_work[q_idx]);
		if (ctx->dpmaif_tx_work + q_idx == work)
			break;
	}
	if (q_idx >= MTK_DPMAIF_V3_TXQ_NUM)
		return;

	if (!ctx->dpmaif_data_active || ctx->dpmaif_data.tearing_down)
		return;

	ret = mtk_dpmaif_data_tx_done(&ctx->dpmaif_data, q_idx,
				      ctx->dpmaif_data.cfg.drb_cnt);
	if (ret == -EAGAIN) {
		unsigned long flags;

		spin_lock_irqsave(&ctx->lock, flags);
		if (ctx->dpmaif_data_active && !ctx->dpmaif_data.tearing_down &&
		    ctx->dpmaif_wq)
			queue_work(ctx->dpmaif_wq, work);
		spin_unlock_irqrestore(&ctx->lock, flags);
	} else if (ret < 0 && ret != -ENODEV) {
		dev_err_ratelimited(ctx->dev, "DPMAIF TXQ%u done err=%d\n",
				    q_idx, ret);
	}
}

static void mtk_md1_teardown_dpmaif_net(struct mtk_md1_boot *ctx)
{
	if (ctx->dpmaif_net_active) {
		mtk_dpmaif_net_teardown(&ctx->dpmaif_net);
		ctx->dpmaif_net_active = false;
	}
}

static void mtk_md1_teardown_dpmaif_data(struct mtk_md1_boot *ctx)
{
	struct workqueue_struct *wq;
	unsigned long flags;
	bool was_active;

	spin_lock_irqsave(&ctx->lock, flags);
	was_active = ctx->dpmaif_data_active;
	ctx->dpmaif_data_active = false;
	wq = ctx->dpmaif_wq;
	ctx->dpmaif_wq = NULL;
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (was_active)
		mtk_dpmaif_data_stop(&ctx->dpmaif_data);
	if (wq) {
		flush_workqueue(wq);
		destroy_workqueue(wq);
	}
	if (was_active) {
		u32 hw_pit_w = 0U;
		u16 hw_bat_r = 0U, hw_drb_r = 0U;
		u32 q;

		if (ctx->dpmaif_active && ctx->dpmaif.hw_initialized) {
			(void)mtk_dpmaif_plat_read_dl_pit_widx(&ctx->dpmaif,
							       &hw_pit_w);
			(void)mtk_dpmaif_plat_read_dl_bat_ridx(&ctx->dpmaif,
							       false,
							       &hw_bat_r);
		}
		dev_info(ctx->dev,
			 "DPMAIF RX stats: pkts=%llu bytes=%llu drop=%llu err=%llu pit_tmo=%llu refill=%llu pit=(r=%u w=%u hw_w=%u) bat=(r=%u w=%u hw_r=%u) ul=(0x%08x/0x%08x) dl=(0x%08x/0x%08x) pit_mm=%llu\n",
			 ctx->dpmaif_data.rx.rx_packets,
			 ctx->dpmaif_data.rx.rx_bytes,
			 ctx->dpmaif_data.rx.rx_dropped,
			 ctx->dpmaif_data.rx.rx_errors,
			 ctx->dpmaif_data.rx.pit_seq_timeouts,
			 ctx->dpmaif_data.rx.refill_calls,
			 ctx->dpmaif_data.rx.pit_ring.rd_idx,
			 ctx->dpmaif_data.rx.pit_ring.wr_idx, hw_pit_w,
			 ctx->dpmaif_data.rx.bat.ring.rd_idx,
			 ctx->dpmaif_data.rx.bat.ring.wr_idx, hw_bat_r,
			 ctx->dpmaif.ul_l2_isr, ctx->dpmaif.ul_l2_mask,
			 ctx->dpmaif.dl_l2_isr, ctx->dpmaif.dl_l2_mask,
			 ctx->dpmaif_data.rx.pit_seq_mismatches);
		for (q = 0U; q < MTK_DPMAIF_V3_TXQ_NUM; q++) {
			struct mtk_dpmaif_txq_data *txq = &ctx->dpmaif_data.txq[q];

			if (!txq->tx_packets && !txq->tx_done_cnt &&
			    !txq->tx_errors && !txq->tx_dropped)
				continue;
			hw_drb_r = 0U;
			if (ctx->dpmaif_active && ctx->dpmaif.hw_initialized)
				(void)mtk_dpmaif_plat_read_ul_drb_ridx(&ctx->dpmaif,
								       (u8)q,
								       &hw_drb_r);
			dev_info(ctx->dev,
				 "DPMAIF TXQ[%u] stats: pkts=%llu bytes=%llu drbs=%llu done=%llu drop=%llu err=%llu busy=%llu drb=(rel=%u w=%u hw_r=%u)\n",
				 q, txq->tx_packets, txq->tx_bytes,
				 txq->tx_drbs, txq->tx_done_cnt,
				 txq->tx_dropped, txq->tx_errors,
				 txq->tx_busy_cnt, txq->ring.rel_idx,
				 txq->ring.wr_idx, hw_drb_r);
		}
		mtk_dpmaif_data_teardown(&ctx->dpmaif_data);
	}
	memset(&ctx->dpmaif_net_ops, 0, sizeof(ctx->dpmaif_net_ops));
}

static void mtk_md1_teardown_dpmaif(struct mtk_md1_boot *ctx)
{
	/* Drain/disable hardirq before tearing down NAPI dummy_dev or workqueue. */
	if (ctx->dpmaif_active)
		mtk_dpmaif_plat_disable_irq(&ctx->dpmaif);
	mtk_md1_teardown_dpmaif_net(ctx);
	mtk_md1_teardown_dpmaif_data(ctx);
	if (ctx->dpmaif_active) {
		mtk_dpmaif_plat_teardown(&ctx->dpmaif);
		ctx->dpmaif_active = false;
	}
	if (ctx->dpmaif_pdev) {
		put_device(&ctx->dpmaif_pdev->dev);
		ctx->dpmaif_pdev = NULL;
	}
	if (ctx->dpmaif_np) {
		of_node_put(ctx->dpmaif_np);
		ctx->dpmaif_np = NULL;
	}
}

static int mtk_md1_setup_dpmaif_data(struct mtk_md1_boot *ctx)
{
	struct mtk_dpmaif_net_cfg net_cfg;
	struct mtk_dpmaif_data_cfg data_cfg;
	static const struct mtk_dpmaif_data_ops ops = {
		.mem_alloc = mtk_md1_dpmaif_mem_alloc,
		.mem_free = mtk_md1_dpmaif_mem_free,
		.rx_skb_alloc = mtk_md1_dpmaif_rx_skb_alloc,
		.skb_free = mtk_md1_dpmaif_skb_free,
		.rx_skb_set_data = mtk_md1_dpmaif_rx_skb_set_data,
		.rx_frag_alloc = mtk_md1_dpmaif_rx_frag_alloc,
		.rx_frag_free = mtk_md1_dpmaif_rx_frag_free,
		.rx_skb_add_frag = mtk_md1_dpmaif_rx_skb_add_frag,
		.dma_map_rx_skb = mtk_md1_dpmaif_dma_map_rx_skb,
		.dma_unmap_rx_skb = mtk_md1_dpmaif_dma_unmap_rx_skb,
		.dma_map_rx_frag = mtk_md1_dpmaif_dma_map_rx_frag,
		.dma_unmap_rx_frag = mtk_md1_dpmaif_dma_unmap_rx_frag,
		.dma_sync_pit_cpu = mtk_md1_dpmaif_dma_sync_pit_cpu,
		.tx_skb_inspect = mtk_md1_dpmaif_tx_skb_inspect,
		.tx_dma_map_seg = mtk_md1_dpmaif_tx_dma_map_seg,
		.tx_dma_unmap_seg = mtk_md1_dpmaif_tx_dma_unmap_seg,
		.udelay = mtk_md1_dpmaif_udelay,
		.schedule_rx_refill = mtk_md1_dpmaif_schedule_rx_refill,
		.pit_seq_err = mtk_md1_dpmaif_pit_seq_err,
	};
	struct mtk_dpmaif_data_ops ctx_ops;
	u32 q;
	int ret;

	if (!allow_md1_release || !allow_dpmaif_probe)
		return -EPERM;

	if (!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized ||
	    !ctx->dpmaif_pdev)
		return -ENODEV;

	ctx->dpmaif_wq = alloc_workqueue("mtk_dpmaif_wq", WQ_MEM_RECLAIM, 0);
	if (!ctx->dpmaif_wq)
		return -ENOMEM;

	INIT_WORK(&ctx->dpmaif_rx_refill_work, mtk_md1_dpmaif_rx_refill_work_fn);
	for (q = 0U; q < MTK_DPMAIF_V3_TXQ_NUM; q++)
		INIT_WORK(&ctx->dpmaif_tx_work[q],
			  mtk_md1_dpmaif_tx_done_work_fn);

	mtk_dpmaif_net_cfg_init_defaults(&net_cfg, &ctx->dpmaif.cfg);
	mtk_dpmaif_data_cfg_init_defaults(&data_cfg, &ctx->dpmaif.cfg,
					  &net_cfg);
	ctx_ops = ops;
	ctx_ops.priv = ctx;

	ctx->dpmaif_data_active = true;
	ret = mtk_dpmaif_data_init(&ctx->dpmaif_data, &ctx->dpmaif,
				   &ctx->dpmaif_net, allow_md1_release,
				   allow_dpmaif_probe, &data_cfg, &ctx_ops);
	if (ret) {
		ctx->dpmaif_data_active = false;
		destroy_workqueue(ctx->dpmaif_wq);
		ctx->dpmaif_wq = NULL;
		return ret;
	}

	mtk_dpmaif_data_get_net_ops(&ctx->dpmaif_net_ops, &ctx->dpmaif_data);
	return 0;
}

static int mtk_md1_setup_dpmaif_net(struct mtk_md1_boot *ctx)
{
	struct mtk_dpmaif_net_cfg net_cfg;
	int ret;

	if (!allow_md1_release || !allow_dpmaif_probe)
		return -EPERM;

	if (!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized ||
	    !ctx->dpmaif_pdev || !ctx->dpmaif_data_active ||
	    !ctx->dpmaif_data.initialized)
		return -ENODEV;

	mtk_dpmaif_net_cfg_init_defaults(&net_cfg, &ctx->dpmaif.cfg);
	net_cfg.allow_tx = true;
	net_cfg.schedule_napi_on_open = true;
	ctx->dpmaif_net_active = true;
	ret = mtk_dpmaif_net_register(&ctx->dpmaif_net,
				      &ctx->dpmaif_pdev->dev,
				      &ctx->dpmaif,
				      allow_md1_release,
				      allow_dpmaif_probe,
				      &net_cfg, &ctx->dpmaif_net_ops);
	if (ret) {
		ctx->dpmaif_net_active = false;
		return ret;
	}

	ret = mtk_dpmaif_data_start(&ctx->dpmaif_data, allow_md1_release,
				    allow_dpmaif_probe);
	if (ret) {
		mtk_md1_teardown_dpmaif_net(ctx);
		return ret;
	}

	dev_info(ctx->dev,
		 "DPMAIF WWAN netdev & data path registered: links=%u max_links=%u txq=%u depth=%u budget=%u mtu=%u..%u\n",
		 ctx->dpmaif_net.active_links, net_cfg.max_links,
		 net_cfg.txq_num, net_cfg.txq_depth, net_cfg.napi_budget,
		 net_cfg.default_mtu, net_cfg.max_mtu);
	return 0;
}

static int mtk_md1_setup_dpmaif(struct mtk_md1_boot *ctx)
{
	struct mtk_dpmaif_plat_cfg cfg;
	struct mtk_dpmaif_plat_ops ops = {
		.priv = ctx,
		.get_clks = mtk_md1_dpmaif_get_clks,
		.put_clks = mtk_md1_dpmaif_put_clks,
		.enable_clks = mtk_md1_dpmaif_enable_clks,
		.disable_clks = mtk_md1_dpmaif_disable_clks,
		.map_mmio = mtk_md1_dpmaif_map_mmio,
		.unmap_mmio = mtk_md1_dpmaif_unmap_mmio,
		.request_irq = mtk_md1_dpmaif_request_irq,
		.free_irq = mtk_md1_dpmaif_free_irq,
		.enable_irq = mtk_md1_dpmaif_enable_irq,
		.disable_irq = mtk_md1_dpmaif_disable_irq,
		.dma_alloc = mtk_md1_dpmaif_dma_alloc,
		.dma_free = mtk_md1_dpmaif_dma_free,
		.dma_sync_dev = mtk_md1_dpmaif_dma_sync_dev,
		.read32 = mtk_md1_dpmaif_read32,
		.write32 = mtk_md1_dpmaif_write32,
		.udelay = mtk_md1_dpmaif_udelay,
	};
	int ret;

	if (!allow_md1_release || !allow_dpmaif_probe)
		return -EPERM;

	if (!ctx->lk_layout.has_md_bank0_base)
		return -ENODATA;

	ctx->dpmaif_np = of_find_compatible_node(NULL, NULL, "mediatek,dpmaif");
	if (!ctx->dpmaif_np)
		return -ENODEV;

	ctx->dpmaif_pdev = of_find_device_by_node(ctx->dpmaif_np);
	if (!ctx->dpmaif_pdev) {
		ret = -ENODEV;
		goto err_put;
	}

	ret = dma_set_mask_and_coherent(&ctx->dpmaif_pdev->dev,
					DMA_BIT_MASK(MTK_DPMAIF_DMA_MASK_BITS));
	if (ret)
		goto err_put;

	mtk_dpmaif_plat_cfg_init_defaults(&cfg);
	cfg.md_bank0_base = ctx->lk_layout.md_bank0_base;
	of_property_read_u32(ctx->dpmaif_np, "mediatek,dpmaif_ver",
			     &cfg.dpmaif_ver);
	of_property_read_u32(ctx->dpmaif_np, "mediatek,dpmaif_cap",
			     &cfg.dpmaif_cap);
	of_property_read_u32(ctx->dpmaif_np, "hw_reset_ver",
			     &cfg.hw_reset_ver);
	of_property_read_u32(ctx->dpmaif_np, "net_spd_ver", &cfg.net_spd_ver);
	if (of_property_read_u32(ctx->dpmaif_np, "dl_bat_entry_size",
				 &cfg.dl_bat_entry_size))
		cfg.dl_bat_entry_size = MTK_DPMAIF_FALLBACK_BAT_ENTRIES;
	cfg.dl_pit_entry_size = cfg.dl_bat_entry_size * 2U;

	ctx->dpmaif_active = true;
	ret = mtk_dpmaif_plat_probe_setup(&ctx->dpmaif, &cfg, &ops);
	if (ret) {
		ctx->dpmaif_active = false;
		goto err_put;
	}

	dev_info(ctx->dev,
		 "DPMAIF v%u probe setup OK: cap=0x%x rst_ver=%u coda=0x%08x infra=0x%08x irq=(%d,%d) bat=%u pit=%u sta=(0x%x,0x%x,0x%x) l2=(0x%x/0x%x,0x%x/0x%x) pit_seq_end=(0x%08x->0x%08x)\n",
		 cfg.dpmaif_ver, cfg.dpmaif_cap, cfg.hw_reset_ver,
		 ctx->dpmaif.coda_ver, ctx->dpmaif.infra_ctrl_reg,
		 ctx->dpmaif_irq, ctx->dpmaif_irq_aux,
		 cfg.dl_bat_entry_size, cfg.dl_pit_entry_size,
		 ctx->dpmaif.bat_sta2, ctx->dpmaif.frg_sta2,
		 ctx->dpmaif.pit_sta3,
		 ctx->dpmaif.ul_l2_isr, ctx->dpmaif.ul_l2_mask,
		 ctx->dpmaif.dl_l2_isr, ctx->dpmaif.dl_l2_mask,
		 ctx->dpmaif.pit_seq_end_rst, ctx->dpmaif.pit_seq_end_val);
	return 0;

err_put:
	mtk_md1_teardown_dpmaif(ctx);
	return ret;
}

static int mtk_md1_init_ccb_ctrl_smem(struct mtk_md1_boot *ctx)
{
	const struct mtk_md1_smem_entry_info *ccb_ctrl;
	void *va;
	u32 used_bytes = 0;
	int ret;

	if (!ctx->lk_layout.has_nc_layout)
		return -ENODATA;

	ccb_ctrl = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_RAW_CCB_CTRL];
	if (!ccb_ctrl->valid || !ccb_ctrl->ap_phy ||
	    ccb_ctrl->size < MTK_CCCI_CCB_CTRL_USED_SIZE) {
		dev_err(ctx->dev,
			"invalid SMEM_USER_RAW_CCB_CTRL (0x%02x): valid=%d phy=0x%llx sz=0x%x\n",
			MTK_SMEM_USER_RAW_CCB_CTRL, ccb_ctrl->valid,
			(unsigned long long)ccb_ctrl->ap_phy, ccb_ctrl->size);
		return -ENODATA;
	}

	va = memremap((resource_size_t)ccb_ctrl->ap_phy, ccb_ctrl->size,
		      MEMREMAP_WC);
	if (!va)
		return -ENOMEM;

	ret = mtk_ccci_ccb_ctrl_init(va, ccb_ctrl->size, &used_bytes);
	if (!ret)
		wmb(); /* Publish CCB buffer_header descriptors before MD1 release */
	memunmap(va);
	if (ret)
		return ret;

	dev_info(ctx->dev,
		 "CCB ctrl SMEM (0x%02x) init: %u/%u B (20 buffers, guard=0x%08x)\n",
		 MTK_SMEM_USER_RAW_CCB_CTRL, used_bytes, ccb_ctrl->size,
		 MTK_CCCI_CCB_GUARD_INIT);
	return 0;
}

static int mtk_md1_q5_port_start(struct wwan_port *wwan_port)
{
	struct mtk_md1_q5_port *port = wwan_port_get_drvdata(wwan_port);
	struct mtk_md1_boot *ctx;

	if (!allow_md1_release)
		return -EPERM;
	if (!port || !port->ctx)
		return -ENODEV;

	ctx = port->ctx;
	if (READ_ONCE(ctx->q5_tearing_down) || !READ_ONCE(ctx->q5_active))
		return -ENODEV;

	atomic_inc(&port->usage_cnt);
	if (ctx->q5_wq)
		queue_work(ctx->q5_wq, &ctx->q5_rx_work);
	dev_info(ctx->dev,
		 "Q5 WWAN port %s open (rx_ch=%u tx_ch=%u usage=%d preopen_rx=%u rx_pkts=%llu rx_drops=%llu)\n",
		 port->cfg->stock_name, port->cfg->rx_ch, port->cfg->tx_ch,
		 atomic_read(&port->usage_cnt), port->preopen_rx_cnt,
		 port->rx_pkts, port->rx_drop_cnt);
	return 0;
}

static void mtk_md1_q5_port_stop(struct wwan_port *wwan_port)
{
	struct mtk_md1_q5_port *port = wwan_port_get_drvdata(wwan_port);

	if (!port || !port->ctx)
		return;

	if (atomic_dec_return(&port->usage_cnt) < 0)
		atomic_set(&port->usage_cnt, 0);
	dev_info(port->ctx->dev,
		 "Q5 WWAN port %s close (rx_pkts=%llu rx_bytes=%llu tx_pkts=%llu tx_bytes=%llu rx_drops=%llu)\n",
		 port->cfg->stock_name, port->rx_pkts, port->rx_bytes,
		 port->tx_pkts, port->tx_bytes, port->rx_drop_cnt);
}

static int mtk_md1_q5_send_ccif(void *priv)
{
	struct mtk_md1_boot *ctx = priv;
	u32 busy_val;

	if (!allow_md1_release)
		return -EPERM;

	wmb(); /* Publish Q5 TX ring write before ringing H2D_RINGQ5 */
	mutex_lock(&ctx->ccif_send_lock);
	busy_val = readl(ctx->ap_ccif + CCIF_BUSY);
	if (busy_val & BIT(MTK_CCIF_H2D_RINGQ5)) {
		/*
		 * Match beryl-u-oss eccci/hif/ccci_hif_ccif.c:1140-1154
		 * (md_ccif_send): packet is already queued in Q5 TX SMEM and
		 * H2D_RINGQ5 is still latched, so log state and return 0.
		 */
		dev_warn_ratelimited(ctx->dev,
				     "Q5 CCIF ch%u busy: AP(CON=0x%x BUSY=0x%x RCH=0x%x) MD(CON=0x%x BUSY=0x%x RCH=0x%x M0=0x%x M1=0x%x) irq=(%u,%u) wdt=%u rch=0x%x\n",
				     MTK_CCIF_H2D_RINGQ5,
				     readl(ctx->ap_ccif + CCIF_CON), busy_val,
				     readl(ctx->ap_ccif + CCIF_RCHNUM),
				     readl(ctx->md_ccif + CCIF_CON),
				     readl(ctx->md_ccif + CCIF_BUSY),
				     readl(ctx->md_ccif + CCIF_RCHNUM),
				     readl(ctx->md_ccif + CCIF_IRQ0_MASK),
				     readl(ctx->md_ccif + CCIF_IRQ1_MASK),
				     READ_ONCE(ctx->irq0_cnt),
				     READ_ONCE(ctx->irq1_cnt),
				     READ_ONCE(ctx->wdt_irq_cnt),
				     READ_ONCE(ctx->last_rchnum));
		mutex_unlock(&ctx->ccif_send_lock);
		return 0;
	}
	writel(BIT(MTK_CCIF_H2D_RINGQ5), ctx->ap_ccif + CCIF_BUSY);
	wmb(); /* Publish TX ring write before ringing CCIF channel */
	writel(MTK_CCIF_H2D_RINGQ5, ctx->ap_ccif + CCIF_TCHNUM);
	mutex_unlock(&ctx->ccif_send_lock);
	return 0;
}

static bool mtk_md1_q5_is_port_open(void *priv, size_t port_idx)
{
	struct mtk_md1_boot *ctx = priv;

	if (!ctx || port_idx >= MTK_CCCI_Q5_PORT_COUNT)
		return false;

	return atomic_read(&ctx->q5_ports[port_idx].usage_cnt) > 0;
}

static int mtk_md1_q5_deliver_rx(void *priv, size_t port_idx,
				 const u8 *payload, size_t payload_len,
				 bool is_open)
{
	struct mtk_md1_boot *ctx = priv;
	struct mtk_md1_q5_port *port;
	struct sk_buff *skb;

	if (!ctx || port_idx >= MTK_CCCI_Q5_PORT_COUNT)
		return -EINVAL;

	port = &ctx->q5_ports[port_idx];
	if (!port->wwan_port)
		return -ENODEV;

	skb = alloc_skb(payload_len, GFP_KERNEL);
	if (!skb)
		return -ENOMEM;

	if (payload_len)
		skb_put_data(skb, payload, payload_len);
	wwan_port_rx(port->wwan_port, skb);
	if (!is_open)
		dev_info(ctx->dev,
			 "Q5 port %s buffered pre-open rx len=%zu (cnt=%u)\n",
			 port->cfg->stock_name, payload_len,
			 port->preopen_rx_cnt + 1U);
	return 0;
}

static void mtk_md1_q5_init_io(struct mtk_md1_boot *ctx,
			       struct mtk_md1_q5_io *io,
			       struct mtk_md1_q5_port_io_state *states)
{
	size_t i;

	memset(io, 0, sizeof(*io));
	for (i = 0U; i < MTK_CCCI_Q5_PORT_COUNT; i++) {
		states[i].cfg = ctx->q5_ports[i].cfg;
		states[i].open = atomic_read(&ctx->q5_ports[i].usage_cnt) > 0;
		states[i].tx_seq = ctx->q5_ports[i].tx_seq;
		states[i].preopen_rx_cnt = ctx->q5_ports[i].preopen_rx_cnt;
		states[i].rx_pkts = ctx->q5_ports[i].rx_pkts;
		states[i].rx_bytes = ctx->q5_ports[i].rx_bytes;
		states[i].tx_pkts = ctx->q5_ports[i].tx_pkts;
		states[i].tx_bytes = ctx->q5_ports[i].tx_bytes;
		states[i].rx_drop_cnt = ctx->q5_ports[i].rx_drop_cnt;
	}

	io->priv = ctx;
	io->q5_rb = (u8 *)ctx->ccism_va + ctx->q5_off;
	io->q5_span = ctx->q5_span;
	io->rx_pkt_buf = ctx->q5_rx_pkt_buf;
	io->rx_pkt_cap = sizeof(ctx->q5_rx_pkt_buf);
	io->tx_pkt_buf = ctx->q5_tx_pkt_buf;
	io->tx_pkt_cap = sizeof(ctx->q5_tx_pkt_buf);
	io->max_rx_pkts = MD1_Q5_RX_BUDGET;
	io->ports = states;
	io->port_cnt = MTK_CCCI_Q5_PORT_COUNT;
	io->is_port_open = mtk_md1_q5_is_port_open;
	io->deliver_rx = mtk_md1_q5_deliver_rx;
	io->send_q5 = mtk_md1_q5_send_ccif;
}

static void mtk_md1_q5_sync_io_back(struct mtk_md1_boot *ctx,
				    const struct mtk_md1_q5_port_io_state *st)
{
	size_t i;

	/*
	 * TX counters (tx_seq, tx_pkts, tx_bytes) are owned exclusively under
	 * q5_tx_lock by the Q5 TX path; RX work must not clobber them.
	 */
	for (i = 0U; i < MTK_CCCI_Q5_PORT_COUNT; i++) {
		ctx->q5_ports[i].preopen_rx_cnt = st[i].preopen_rx_cnt;
		ctx->q5_ports[i].rx_pkts = st[i].rx_pkts;
		ctx->q5_ports[i].rx_bytes = st[i].rx_bytes;
		ctx->q5_ports[i].rx_drop_cnt = st[i].rx_drop_cnt;
	}
}

static int mtk_md1_q5_port_tx_common(struct wwan_port *wwan_port,
				     struct sk_buff *skb, bool nonblock)
{
	struct mtk_md1_q5_port *port = wwan_port_get_drvdata(wwan_port);
	struct mtk_md1_boot *ctx;
	struct mtk_md1_q5_port_io_state states[MTK_CCCI_Q5_PORT_COUNT];
	struct mtk_md1_q5_io io;
	size_t port_idx;
	u32 attempt;
	int rc;

	if (!allow_md1_release)
		return -EPERM;
	if (!port || !port->ctx || !skb)
		return -ENODEV;

	ctx = port->ctx;
	port_idx = (size_t)(port - ctx->q5_ports);
	if (port_idx >= MTK_CCCI_Q5_PORT_COUNT)
		return -EINVAL;

	rc = skb_linearize(skb);
	if (rc)
		return rc;
	if (!skb->len) {
		consume_skb(skb);
		return 0;
	}

	for (attempt = 0U; attempt < MD1_Q5_TX_RETRY_MAX; attempt++) {
		mutex_lock(&ctx->q5_tx_lock);
		if (READ_ONCE(ctx->q5_tearing_down) ||
		    !READ_ONCE(ctx->q5_active) || !ctx->ccism_va) {
			mutex_unlock(&ctx->q5_tx_lock);
			return -ENODEV;
		}
		mtk_md1_q5_init_io(ctx, &io, states);
		/* Match beryl-u-oss ccci_hif_internal.h:162 (assert_bit=1) */
		rc = mtk_md1_q5_send_payload(&io, port_idx, skb->data, skb->len,
					     true);
		ctx->q5_ports[port_idx].tx_seq = states[port_idx].tx_seq;
		ctx->q5_ports[port_idx].tx_pkts = states[port_idx].tx_pkts;
		ctx->q5_ports[port_idx].tx_bytes = states[port_idx].tx_bytes;
		mutex_unlock(&ctx->q5_tx_lock);

		if (rc == 0) {
			consume_skb(skb);
			return 0;
		}
		if (nonblock || (rc != -ENOSPC && rc != -EAGAIN))
			break;
		usleep_range(500, 1000);
	}

	dev_warn(ctx->dev,
		 "Q5 port %s TX err=%d stage=%d ch=%u len=%u\n",
		 port->cfg->stock_name, rc, io.err_stage, io.err_ch, skb->len);
	return rc;
}

static int mtk_md1_q5_port_tx(struct wwan_port *wwan_port, struct sk_buff *skb)
{
	return mtk_md1_q5_port_tx_common(wwan_port, skb, true);
}

static int mtk_md1_q5_port_tx_blocking(struct wwan_port *wwan_port,
				       struct sk_buff *skb)
{
	return mtk_md1_q5_port_tx_common(wwan_port, skb, false);
}

static const struct wwan_port_ops mtk_md1_q5_wwan_ops = {
	.start = mtk_md1_q5_port_start,
	.stop = mtk_md1_q5_port_stop,
	.tx = mtk_md1_q5_port_tx,
	.tx_blocking = mtk_md1_q5_port_tx_blocking,
};

static void mtk_md1_q5_rx_work_fn(struct work_struct *work)
{
	struct mtk_md1_boot *ctx = container_of(work, struct mtk_md1_boot,
						q5_rx_work);
	struct mtk_md1_q5_port_io_state states[MTK_CCCI_Q5_PORT_COUNT];
	struct mtk_md1_q5_io io;
	u32 handled = 0U;
	int rc;

	if (!allow_md1_release || READ_ONCE(ctx->q5_tearing_down) ||
	    !READ_ONCE(ctx->q5_active) || !ctx->ccism_va)
		return;

	rmb(); /* Observe MD1 Q5 RX ring writes before dequeuing */
	mtk_md1_q5_init_io(ctx, &io, states);
	rc = mtk_md1_q5_drain_rx(&io, &handled);
	mtk_md1_q5_sync_io_back(ctx, states);

	if (io.unhandled_ch_cnt) {
		u16 first_ch = io.ch_seen[0];
		u16 second_ch = (io.unhandled_ch_cnt > 1U) ? io.ch_seen[1] : 0U;
		u16 third_ch = (io.unhandled_ch_cnt > 2U) ? io.ch_seen[2] : 0U;
		u16 fourth_ch = (io.unhandled_ch_cnt > 3U) ? io.ch_seen[3] : 0U;

		dev_warn(ctx->dev,
			 "Q5 RX saw %u unhandled channel pkts (first ch: %u %u %u %u)\n",
			 io.unhandled_ch_cnt, first_ch, second_ch, third_ch,
			 fourth_ch);
	}
	if (rc < 0)
		dev_warn(ctx->dev, "Q5 RX drain err=%d stage=%d ch=%u\n",
			 rc, io.err_stage, io.err_ch);

	if (!READ_ONCE(ctx->q5_tearing_down) &&
	    handled >= MD1_Q5_RX_BUDGET && ctx->q5_wq)
		queue_work(ctx->q5_wq, &ctx->q5_rx_work);
}

static void mtk_md1_aud_push_rx(struct mtk_md1_boot *ctx,
				const u8 *pkt, size_t len)
{
	struct mtk_ccci_aud_pkt *slot;
	u64 rx_no;

	if (!pkt || len < MTK_CCCI_HDR_SIZE || len > MTK_CCCI_AUD_MAX_PKT)
		return;

	mutex_lock(&ctx->aud_lock);
	if (!ctx->aud_rx_ring || ctx->aud_tearing_down) {
		mutex_unlock(&ctx->aud_lock);
		return;
	}
	if (ctx->aud_rx_count >= MTK_CCCI_AUD_RING_SLOTS) {
		ctx->aud_rx_drops++;
		mutex_unlock(&ctx->aud_lock);
		dev_warn_ratelimited(ctx->dev, "ccci_aud RX ring full (drops=%llu)\n",
				     ctx->aud_rx_drops);
		return;
	}

	slot = &ctx->aud_rx_ring[ctx->aud_rx_head];
	slot->len = (u32)len;
	memcpy(slot->data, pkt, len);
	ctx->aud_rx_head = (ctx->aud_rx_head + 1U) % MTK_CCCI_AUD_RING_SLOTS;
	ctx->aud_rx_count++;
	rx_no = ++ctx->aud_rx_pkts;
	mutex_unlock(&ctx->aud_lock);

	wake_up_interruptible(&ctx->aud_wq);

	if (rx_no <= 16U)
		dev_info(ctx->dev,
			 "ccci_aud RX[%llu]: len=%zu w1=0x%08x w2=0x%08x w3=0x%08x\n",
			 rx_no, len,
			 get_unaligned_le32(pkt + 0x04U),
			 get_unaligned_le32(pkt + 0x08U),
			 get_unaligned_le32(pkt + 0x0cU));
	else
		dev_dbg(ctx->dev, "ccci_aud RX[%llu]: len=%zu\n", rx_no, len);
}

static int mtk_md1_q0_send(struct mtk_md1_boot *ctx)
{
	u32 busy_val;

	if (!allow_md1_release)
		return -EPERM;

	wmb(); /* Publish Q0 TX ring write before ringing H2D_RINGQ0 */
	mutex_lock(&ctx->ccif_send_lock);
	busy_val = readl(ctx->ap_ccif + CCIF_BUSY);
	if (busy_val & BIT(MTK_CCIF_H2D_RINGQ0)) {
		mutex_unlock(&ctx->ccif_send_lock);
		return 0;
	}
	writel(BIT(MTK_CCIF_H2D_RINGQ0), ctx->ap_ccif + CCIF_BUSY);
	wmb(); /* Publish BUSY latch before TCHNUM doorbell */
	writel(MTK_CCIF_H2D_RINGQ0, ctx->ap_ccif + CCIF_TCHNUM);
	mutex_unlock(&ctx->ccif_send_lock);
	return 0;
}

static int mtk_md1_aud_open(struct inode *inode, struct file *filp)
{
	return nonseekable_open(inode, filp);
}

static ssize_t mtk_md1_aud_read(struct file *filp, char __user *buf,
				size_t count, loff_t *ppos)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						aud_misc);
	struct mtk_ccci_aud_pkt *slot;
	ssize_t ret;

	if (!count)
		return 0;

	for (;;) {
		mutex_lock(&ctx->aud_lock);
		if (ctx->aud_rx_count > 0U && ctx->aud_rx_ring) {
			slot = &ctx->aud_rx_ring[ctx->aud_rx_tail];
			if (count < slot->len) {
				mutex_unlock(&ctx->aud_lock);
				return -EINVAL;
			}
			ret = (ssize_t)slot->len;
			if (copy_to_user(buf, slot->data, slot->len)) {
				mutex_unlock(&ctx->aud_lock);
				return -EFAULT;
			}
			ctx->aud_rx_tail = (ctx->aud_rx_tail + 1U) %
					   MTK_CCCI_AUD_RING_SLOTS;
			ctx->aud_rx_count--;
			mutex_unlock(&ctx->aud_lock);
			return ret;
		}
		if (READ_ONCE(ctx->aud_tearing_down) ||
		    !READ_ONCE(ctx->post_hs3_active)) {
			mutex_unlock(&ctx->aud_lock);
			return 0;
		}
		mutex_unlock(&ctx->aud_lock);

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(ctx->aud_wq,
			READ_ONCE(ctx->aud_rx_count) > 0U ||
			READ_ONCE(ctx->aud_tearing_down) ||
			!READ_ONCE(ctx->post_hs3_active));
		if (ret)
			return ret;
	}
}

static ssize_t mtk_md1_aud_write(struct file *filp, const char __user *buf,
				 size_t count, loff_t *ppos)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						aud_misc);
	u32 w2, seq;
	u64 tx_no;
	int rc;

	if (count < MTK_CCCI_HDR_SIZE || count > MTK_CCCI_AUD_MAX_PKT)
		return -EINVAL;
	if (!allow_md1_release)
		return -EPERM;

	mutex_lock(&ctx->q0_tx_lock);
	if (READ_ONCE(ctx->aud_tearing_down) ||
	    !READ_ONCE(ctx->post_hs3_active) || !ctx->ccism_va) {
		mutex_unlock(&ctx->q0_tx_lock);
		return -ENODEV;
	}

	if (copy_from_user(ctx->aud_tx_buf, buf, count)) {
		mutex_unlock(&ctx->q0_tx_lock);
		return -EFAULT;
	}

	w2 = get_unaligned_le32(ctx->aud_tx_buf + 0x08U);
	if ((w2 & MTK_CCCI_HDR_CH_MASK) != MTK_CCCI_CH_AUDIO_TX) {
		mutex_unlock(&ctx->q0_tx_lock);
		return -EINVAL;
	}

	seq = ctx->q0_tx_seq & 0x7fffU;
	ctx->q0_tx_seq++;
	w2 = (w2 & MTK_CCCI_HDR_ASSERT_BIT) |
	     (seq << MTK_CCCI_HDR_SEQ_SHIFT) | MTK_CCCI_CH_AUDIO_TX;
	put_unaligned_le32(w2, ctx->aud_tx_buf + 0x08U);

	rc = mtk_ccci_ringbuf_enqueue_tx(ctx->ccism_va,
					 MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
					 ctx->aud_tx_buf, count);
	if (rc) {
		mutex_unlock(&ctx->q0_tx_lock);
		return rc;
	}

	rc = mtk_md1_q0_send(ctx);
	if (rc) {
		mutex_unlock(&ctx->q0_tx_lock);
		return rc;
	}

	tx_no = ++ctx->aud_tx_pkts;
	if (tx_no <= 16U)
		dev_info(ctx->dev,
			 "ccci_aud TX[%llu]: len=%zu seq=%u w1=0x%08x w3=0x%08x\n",
			 tx_no, count, seq,
			 get_unaligned_le32(ctx->aud_tx_buf + 0x04U),
			 get_unaligned_le32(ctx->aud_tx_buf + 0x0cU));
	mutex_unlock(&ctx->q0_tx_lock);
	return (ssize_t)count;
}

static __poll_t mtk_md1_aud_poll(struct file *filp, poll_table *wait)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						aud_misc);
	__poll_t mask = 0;

	poll_wait(filp, &ctx->aud_wq, wait);
	if (READ_ONCE(ctx->aud_tearing_down) ||
	    !READ_ONCE(ctx->post_hs3_active))
		return EPOLLHUP | EPOLLERR;

	mutex_lock(&ctx->aud_lock);
	if (ctx->aud_rx_count > 0U)
		mask |= EPOLLIN | EPOLLRDNORM;
	mutex_unlock(&ctx->aud_lock);
	mask |= EPOLLOUT | EPOLLWRNORM;
	return mask;
}

static long mtk_md1_aud_ioctl(struct file *filp, unsigned int cmd,
			      unsigned long arg)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						aud_misc);
	unsigned int state;

	switch (cmd) {
	case MTK_CCCI_IOC_GET_MD_STATE:
		state = (ctx->hs_ctx.hs3_verified &&
			 READ_ONCE(ctx->post_hs3_active) &&
			 !READ_ONCE(ctx->aud_tearing_down)) ? 2U : 0U;
		return put_user(state, (unsigned int __user *)arg);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations mtk_md1_aud_fops = {
	.owner = THIS_MODULE,
	.open = mtk_md1_aud_open,
	.read = mtk_md1_aud_read,
	.write = mtk_md1_aud_write,
	.poll = mtk_md1_aud_poll,
	.unlocked_ioctl = mtk_md1_aud_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static long mtk_md1_raw_aud_ioctl(struct file *filp, unsigned int cmd,
				  unsigned long arg)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						raw_aud_misc);
	unsigned int val;

	switch (cmd) {
	case MTK_CCCI_IOC_GET_MD_STATE:
		val = (ctx->hs_ctx.hs3_verified &&
		       READ_ONCE(ctx->post_hs3_active) &&
		       !READ_ONCE(ctx->aud_tearing_down)) ? 2U : 0U;
		return put_user(val, (unsigned int __user *)arg);
	case MTK_CCCI_IOC_GET_RAW_AUD_SIZE:
		val = ctx->raw_aud_size;
		return put_user(val, (unsigned int __user *)arg);
	default:
		return -ENOTTY;
	}
}

static int mtk_md1_raw_aud_mmap(struct file *filp, struct vm_area_struct *vma)
{
	struct miscdevice *mdev = filp->private_data;
	struct mtk_md1_boot *ctx = container_of(mdev, struct mtk_md1_boot,
						raw_aud_misc);
	unsigned long map_size = vma->vm_end - vma->vm_start;
	unsigned long avail = PAGE_ALIGN_DOWN(ctx->raw_aud_size);

	if (!ctx->raw_aud_phy || !avail)
		return -ENODEV;
	if (vma->vm_pgoff != 0 || !map_size || map_size > avail)
		return -EINVAL;

	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	return remap_pfn_range(vma, vma->vm_start,
			       PFN_DOWN(ctx->raw_aud_phy),
			       map_size, vma->vm_page_prot);
}

static const struct file_operations mtk_md1_raw_aud_fops = {
	.owner = THIS_MODULE,
	.open = nonseekable_open,
	.mmap = mtk_md1_raw_aud_mmap,
	.unlocked_ioctl = mtk_md1_raw_aud_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static void mtk_md1_teardown_aud_devs(struct mtk_md1_boot *ctx)
{
	mutex_lock(&ctx->aud_lock);
	ctx->aud_tearing_down = true;
	mutex_unlock(&ctx->aud_lock);
	wake_up_interruptible_all(&ctx->aud_wq);

	if (ctx->raw_aud_misc_reg) {
		misc_deregister(&ctx->raw_aud_misc);
		ctx->raw_aud_misc_reg = false;
	}
	if (ctx->aud_misc_reg) {
		misc_deregister(&ctx->aud_misc);
		ctx->aud_misc_reg = false;
	}
	mutex_lock(&ctx->aud_lock);
	kvfree(ctx->aud_rx_ring);
	ctx->aud_rx_ring = NULL;
	ctx->aud_rx_head = 0U;
	ctx->aud_rx_tail = 0U;
	ctx->aud_rx_count = 0U;
	mutex_unlock(&ctx->aud_lock);
}

static int mtk_md1_setup_aud_devs(struct mtk_md1_boot *ctx)
{
	const struct mtk_md1_smem_entry_info *raw_aud;
	u64 nc_base = 0, nc_size = 0;
	bool nc_nomap = false;
	int ret;

	ctx->aud_tearing_down = false;
	ctx->aud_rx_head = 0U;
	ctx->aud_rx_tail = 0U;
	ctx->aud_rx_count = 0U;
	ctx->q0_tx_seq = 0U;
	ctx->aud_rx_ring = kvcalloc(MTK_CCCI_AUD_RING_SLOTS,
				    sizeof(*ctx->aud_rx_ring), GFP_KERNEL);
	if (!ctx->aud_rx_ring)
		return -ENOMEM;

	ctx->aud_misc.minor = MISC_DYNAMIC_MINOR;
	ctx->aud_misc.name = "ccci_aud";
	ctx->aud_misc.fops = &mtk_md1_aud_fops;
	ctx->aud_misc.mode = 0600;
	ctx->aud_misc.parent = ctx->dev;
	ret = misc_register(&ctx->aud_misc);
	if (ret) {
		kvfree(ctx->aud_rx_ring);
		ctx->aud_rx_ring = NULL;
		return ret;
	}
	ctx->aud_misc_reg = true;

	raw_aud = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_RAW_AUDIO];
	if (raw_aud->valid && raw_aud->ap_phy &&
	    raw_aud->size >= MTK_CCCI_AUD_SHM_MIN_SIZE &&
	    PAGE_ALIGNED(raw_aud->ap_phy) &&
	    !mtk_md1_find_smem_reserved_mem("mediatek,ap_md_nc_smem",
					    &nc_base, &nc_size, &nc_nomap) &&
	    nc_nomap && raw_aud->ap_phy >= nc_base &&
	    raw_aud->ap_phy - nc_base <= nc_size &&
	    raw_aud->size <= nc_size - (raw_aud->ap_phy - nc_base)) {
		ctx->raw_aud_phy = raw_aud->ap_phy;
		ctx->raw_aud_size = raw_aud->size;
		ctx->raw_aud_misc.minor = MISC_DYNAMIC_MINOR;
		ctx->raw_aud_misc.name = "ccci_raw_audio";
		ctx->raw_aud_misc.fops = &mtk_md1_raw_aud_fops;
		ctx->raw_aud_misc.mode = 0600;
		ctx->raw_aud_misc.parent = ctx->dev;
		ret = misc_register(&ctx->raw_aud_misc);
		if (!ret) {
			ctx->raw_aud_misc_reg = true;
			dev_info(ctx->dev,
				 "ccci_aud + ccci_raw_audio ready (raw_sz=0x%x)\n",
				 ctx->raw_aud_size);
		} else {
			dev_warn(ctx->dev,
				 "ccci_raw_audio register failed: %d (raw_sz=0x%x)\n",
				 ret, raw_aud->size);
		}
	} else {
		dev_warn(ctx->dev,
			 "ccci_aud ready; SMEM_USER_RAW_AUDIO unavailable (valid=%d sz=0x%x)\n",
			 raw_aud->valid, raw_aud->size);
	}
	return 0;
}

static void mtk_md1_post_hs3_work_fn(struct work_struct *work)
{
	struct mtk_md1_boot *ctx = container_of(work, struct mtk_md1_boot,
						post_hs3_work);
	bool fs_seen = false;
	bool fs_policy_stop = false;
	u32 rpc_handled = 0U, fs_handled = 0U, unhandled_rpc = 0U;
	int rc;

	if (!allow_md1_release || READ_ONCE(ctx->q5_tearing_down) ||
	    !READ_ONCE(ctx->post_hs3_active))
		return;

	if (ctx->ccism_va) {
		for (;;) {
			size_t q0_len = 0U;
			int q0_rc;

			int q0_kind;

			rmb(); /* Observe post-HS3 Q0 writes */
			q0_rc = mtk_ccci_q0_ringbuf_dequeue_ro(
				ctx->ccism_va, MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
				&ctx->ccism_q0_rx_cursor, ctx->post_hs3_q0_buf,
				sizeof(ctx->post_hs3_q0_buf), &q0_len);
			if (q0_rc)
				break;
			q0_kind = mtk_md1_handle_ctrl_msg(
				&ctx->hs_ctx, ctx->post_hs3_q0_buf, q0_len,
				ktime_to_ms(ktime_get_boottime()));
			if (q0_len >= MTK_CCCI_HDR_SIZE) {
				u32 q0_w1 = get_unaligned_le32(
					ctx->post_hs3_q0_buf + 0x04U);
				u32 q0_w2 = get_unaligned_le32(
					ctx->post_hs3_q0_buf + 0x08U);
				u32 q0_w3 = get_unaligned_le32(
					ctx->post_hs3_q0_buf + 0x0cU);
				u16 q0_ch = (u16)(q0_w2 & MTK_CCCI_HDR_CH_MASK);

				if (q0_ch == MTK_CCCI_CH_AUDIO_RX) {
					mtk_md1_aud_push_rx(ctx,
							    ctx->post_hs3_q0_buf,
							    q0_len);
					continue;
				}

				dev_info_ratelimited(ctx->dev,
						     "Q0 post-HS3 ctrl: len=%zu rc=%d kind=%d ch=%u seq=%u msg=0x%08x resv=0x%08x\n",
						     q0_len, q0_kind,
						     ctx->hs_ctx.last_ctrl_kind,
						     q0_ch,
						     (u16)((q0_w2 & MTK_CCCI_HDR_SEQ_MASK) >>
							   MTK_CCCI_HDR_SEQ_SHIFT),
						     q0_w1, q0_w3);
			}
		}
	}

	rc = mtk_md1_ccif_poll_rpc(ctx, &rpc_handled, &fs_seen, &unhandled_rpc);
	if (rc && rc != -EAGAIN)
		dev_warn(ctx->dev, "post-HS3 Q1 RPC err=%d op=0x%x\n",
			 rc, unhandled_rpc);

	rc = mtk_md1_ccif_poll_fs(ctx, &fs_handled, &fs_policy_stop);
	if (rc && rc != -EAGAIN)
		dev_warn(ctx->dev, "post-HS3 Q4 FS err=%d policy_stop=%d\n",
			 rc, fs_policy_stop);

	if (rpc_handled || fs_handled)
		dev_dbg(ctx->dev,
			"post-HS3 handled rpc=%u fs=%u total_rpc=%u total_fs=%u\n",
			rpc_handled, fs_handled, ctx->rpc_handled_cnt,
			ctx->fs_handled_cnt);
}

static void mtk_md1_post_hs3_ee_work_fn(struct work_struct *work)
{
	struct mtk_md1_boot *ctx = container_of(work, struct mtk_md1_boot,
						post_hs3_ee_work);
	u32 irq0_cnt = 0, irq1_cnt = 0, rchnum;

	if (!allow_md1_release)
		return;
	if (atomic_cmpxchg(&ctx->post_hs3_ee_seen, 0, 1) != 0)
		return;

	rchnum = mtk_md1_read_irq_snapshot(ctx, &irq0_cnt, &irq1_cnt);
	mtk_ccci_hs_fsm_step(&ctx->hs_ctx.fsm, MTK_CCCI_FSM_EV_MD_EX,
			     (u64)ktime_to_ms(ktime_get_boottime()));
	dev_warn(ctx->dev,
		 "CCIF exception channel raised post-HS3 (rchnum=0x%08x irq=(%u,%u) wdt=%u AP_BUSY=0x%x MD_RCH=0x%x)\n",
		 rchnum, irq0_cnt, irq1_cnt, READ_ONCE(ctx->wdt_irq_cnt),
		 ctx->ap_ccif ? readl(ctx->ap_ccif + CCIF_BUSY) : 0U,
		 ctx->md_ccif ? readl(ctx->md_ccif + CCIF_RCHNUM) : 0U);
	mtk_md1_dump_ee_and_queues(ctx, "post-hs3-ee");
}

static void mtk_md1_teardown_q5_ports(struct mtk_md1_boot *ctx)
{
	unsigned long flags;
	struct workqueue_struct *q5_wq;
	struct workqueue_struct *post_hs3_wq;
	size_t i;

	spin_lock_irqsave(&ctx->lock, flags);
	ctx->q5_tearing_down = true;
	ctx->q5_active = false;
	ctx->post_hs3_active = false;
	q5_wq = ctx->q5_wq;
	ctx->q5_wq = NULL;
	post_hs3_wq = ctx->post_hs3_wq;
	ctx->post_hs3_wq = NULL;
	spin_unlock_irqrestore(&ctx->lock, flags);

	if (q5_wq) {
		cancel_work_sync(&ctx->q5_rx_work);
		destroy_workqueue(q5_wq);
	}
	if (post_hs3_wq) {
		cancel_work_sync(&ctx->post_hs3_work);
		cancel_work_sync(&ctx->post_hs3_ee_work);
		destroy_workqueue(post_hs3_wq);
	}
	if ((mtk_md1_read_irq_snapshot(ctx, NULL, NULL) & CCIF_EX_CH_MASK) &&
	    atomic_read(&ctx->post_hs3_ee_seen) == 0 && ctx->ccism_va)
		mtk_md1_post_hs3_ee_work_fn(&ctx->post_hs3_ee_work);

	for (i = 0U; i < MTK_CCCI_Q5_PORT_COUNT; i++) {
		struct mtk_md1_q5_port *port = &ctx->q5_ports[i];

		if (port->wwan_port) {
			wwan_remove_port(port->wwan_port);
			port->wwan_port = NULL;
		}
	}

	if (ctx->ccism_va) {
		mtk_md1_teardown_aud_devs(ctx);
		mutex_lock(&ctx->q0_tx_lock);
		memunmap(ctx->ccism_va);
		ctx->ccism_va = NULL;
		mutex_unlock(&ctx->q0_tx_lock);
	} else {
		mtk_md1_teardown_aud_devs(ctx);
	}
}

static int mtk_md1_setup_q5_ports(struct mtk_md1_boot *ctx)
{
	const struct mtk_md1_smem_entry_info *ccism_smem;
	const struct mtk_ccci_q5_port_cfg *cfgs;
	struct device *wwan_parent;
	size_t cfg_cnt = 0U, i;
	u32 q5_off = 0U, q5_rx = 0U, q5_tx = 0U, q5_span;
	unsigned long flags;
	int ret;

	if (!allow_md1_release)
		return -EPERM;

	ccism_smem = &ctx->lk_layout.nc_smem[MTK_SMEM_USER_CCISM_MCU];
	if (!ccism_smem->valid || !ccism_smem->ap_phy ||
	    ccism_smem->size < MTK_CCIF_GEN97_SMEM_TOTAL_SIZE)
		return -ENODATA;

	ret = mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_Q5_IDX, false,
					      &q5_off, &q5_rx, &q5_tx);
	if (ret)
		return ret;
	q5_span = MTK_CCCI_RINGBUF_CTL_LEN + q5_rx + q5_tx;
	if (q5_off > ccism_smem->size || q5_span > ccism_smem->size - q5_off)
		return -EINVAL;

	cfgs = mtk_ccci_q5_port_cfgs(&cfg_cnt);
	if (!cfgs || cfg_cnt != MTK_CCCI_Q5_PORT_COUNT)
		return -EINVAL;

	ctx->ccism_size = ccism_smem->size;
	ctx->ccism_va = memremap((resource_size_t)ccism_smem->ap_phy,
				 ccism_smem->size, MEMREMAP_WC);
	if (!ctx->ccism_va)
		return -ENOMEM;

	ctx->q5_off = q5_off;
	ctx->q5_span = q5_span;
	atomic_set(&ctx->post_hs3_ee_seen, 0);
	INIT_WORK(&ctx->q5_rx_work, mtk_md1_q5_rx_work_fn);
	INIT_WORK(&ctx->post_hs3_work, mtk_md1_post_hs3_work_fn);
	INIT_WORK(&ctx->post_hs3_ee_work, mtk_md1_post_hs3_ee_work_fn);

	ctx->q5_wq = alloc_workqueue("mtk_md1_q5",
				     WQ_UNBOUND | WQ_MEM_RECLAIM | WQ_HIGHPRI,
				     1);
	ctx->post_hs3_wq = alloc_workqueue("mtk_md1_post_hs3",
					   WQ_UNBOUND | WQ_MEM_RECLAIM, 1);
	if (!ctx->q5_wq || !ctx->post_hs3_wq) {
		ret = -ENOMEM;
		goto err_teardown;
	}

	wwan_parent = (allow_dpmaif_probe && ctx->dpmaif_pdev) ?
		      &ctx->dpmaif_pdev->dev : ctx->dev;

	for (i = 0U; i < cfg_cnt; i++) {
		struct mtk_md1_q5_port *port = &ctx->q5_ports[i];
		struct wwan_port_caps caps = {
			.frag_len = MTK_CCCI_DEFAULT_NET_MTU,
			.headroom_len = MTK_CCCI_HDR_SIZE,
		};
		enum wwan_port_type type;

		type = (cfgs[i].id == MTK_CCCI_Q5_PORT_MIPC0) ?
		       WWAN_PORT_MIPC : WWAN_PORT_AT;
		memset(port, 0, sizeof(*port));
		port->ctx = ctx;
		port->cfg = &cfgs[i];
		port->wwan_type = type;
		atomic_set(&port->usage_cnt, 0);

		port->wwan_port = wwan_create_port(wwan_parent, type,
						   &mtk_md1_q5_wwan_ops, &caps,
						   port);
		if (IS_ERR(port->wwan_port)) {
			ret = PTR_ERR(port->wwan_port);
			port->wwan_port = NULL;
			goto err_teardown;
		}
		dev_info(ctx->dev,
			 "Q5 WWAN port registered: %s type=%d rx_ch=%u tx_ch=%u preopen_allow=%d\n",
			 port->cfg->stock_name, type, port->cfg->rx_ch,
			 port->cfg->tx_ch, port->cfg->allow_rx_when_closed);
	}

	ret = mtk_md1_setup_aud_devs(ctx);
	if (ret) {
		dev_err(ctx->dev, "ccci_aud setup failed: %d\n", ret);
		goto err_teardown;
	}

	spin_lock_irqsave(&ctx->lock, flags);
	ctx->q5_tearing_down = false;
	ctx->q5_active = true;
	ctx->post_hs3_active = true;
	spin_unlock_irqrestore(&ctx->lock, flags);

	queue_work(ctx->q5_wq, &ctx->q5_rx_work);
	queue_work(ctx->post_hs3_wq, &ctx->post_hs3_work);
	if (mtk_md1_read_irq_snapshot(ctx, NULL, NULL) & CCIF_EX_CH_MASK)
		queue_work(ctx->post_hs3_wq, &ctx->post_hs3_ee_work);
	flush_work(&ctx->q5_rx_work);

	dev_info(ctx->dev,
		 "Q5 CCIF port bind OK: q=%u off=0x%x span=0x%x (at_rx_pkts=%llu at_preopen=%u mipc_drops=%llu)\n",
		 MTK_CCCI_Q5_IDX, ctx->q5_off, ctx->q5_span,
		 ctx->q5_ports[0].rx_pkts, ctx->q5_ports[0].preopen_rx_cnt,
		 ctx->q5_ports[1].rx_drop_cnt);
	return 0;

err_teardown:
	mtk_md1_teardown_q5_ports(ctx);
	return ret;
}

static void unmap_all_resources(struct mtk_md1_boot *ctx)
{
	mtk_md1_teardown_q5_ports(ctx);
	if (!ctx->fs_summary_logged)
		mtk_md1_log_fs_summary(ctx, "unmap");
	mtk_md1_teardown_dpmaif(ctx);
	mtk_md1_amms_drdi_teardown(ctx);
	mtk_md1_fs_close_all_handles(ctx);
	mtk_md1_scratch_teardown(ctx);
	mtk_md1_real_roots_teardown(ctx);
	mtk_md1_fs_root_teardown(ctx);
	if (ctx->wdt_irq > 0 && ctx->wdt_irq_requested) {
		free_irq(ctx->wdt_irq, ctx);
		ctx->wdt_irq_requested = false;
	}
	ctx->wdt_irq = 0;
	if (ctx->irq0 > 0) {
		free_irq(ctx->irq0, ctx);
		ctx->irq0 = 0;
	}
	if (ctx->irq1 > 0) {
		free_irq(ctx->irq1, ctx);
		ctx->irq1 = 0;
	}
	if (ctx->reg_vmodem) {
		regulator_put(ctx->reg_vmodem);
		ctx->reg_vmodem = NULL;
	}
	if (ctx->reg_vsram) {
		regulator_put(ctx->reg_vsram);
		ctx->reg_vsram = NULL;
	}
	if (ctx->md_ccif) {
		iounmap(ctx->md_ccif);
		ctx->md_ccif = NULL;
	}
	if (ctx->ap_ccif) {
		iounmap(ctx->ap_ccif);
		ctx->ap_ccif = NULL;
	}
	if (ctx->infracfg) {
		iounmap(ctx->infracfg);
		ctx->infracfg = NULL;
	}
	if (ctx->infracfg_ao) {
		iounmap(ctx->infracfg_ao);
		ctx->infracfg_ao = NULL;
	}
	if (ctx->topckgen) {
		iounmap(ctx->topckgen);
		ctx->topckgen = NULL;
	}
	if (ctx->scpsys) {
		iounmap(ctx->scpsys);
		ctx->scpsys = NULL;
	}
}

static int mtk_md1_boot_probe(struct platform_device *pdev)
{
	struct device_node *md_np = NULL, *ccif_np = NULL, *scpsys_np = NULL;
	struct device_node *top_np = NULL, *ifrao_np = NULL, *infr_np = NULL;
	struct mtk_md1_boot *ctx;
	u32 md_gen = 0;
	int ret;

	/*
	 * Interrupted 2026-12-17 #94 run ended in an unexpected reboot at
	 * 16:55:49 (cause unproven). Return before any register write, SMC,
	 * clock, regulator, or power operation unless allow_md1_release=1.
	 */
	if (!allow_md1_release) {
		dev_notice(&pdev->dev,
			   "MD1 release disabled after 2026-12-17 reboot; set allow_md1_release=1 to run probe\n");
		return -EPERM;
	}

	if (fs_scratch_roots && fs_real_roots) {
		dev_err(&pdev->dev,
			"fs_scratch_roots and fs_real_roots cannot both be enabled\n");
		return -EINVAL;
	}

	ctx = devm_kzalloc(&pdev->dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->fs_rx_slots = devm_kzalloc(&pdev->dev, sizeof(*ctx->fs_rx_slots),
					GFP_KERNEL);
	if (!ctx->fs_rx_slots)
		return -ENOMEM;

	ctx->dev = &pdev->dev;
	spin_lock_init(&ctx->lock);
	mutex_init(&ctx->ccif_send_lock);
	mutex_init(&ctx->q5_tx_lock);
	mutex_init(&ctx->aud_lock);
	mutex_init(&ctx->q0_tx_lock);
	init_waitqueue_head(&ctx->hs1_wq);
	init_waitqueue_head(&ctx->aud_wq);
	platform_set_drvdata(pdev, ctx);

	md_np = of_find_compatible_node(NULL, NULL, "mediatek,mddriver");
	ccif_np = of_find_compatible_node(NULL, NULL, "mediatek,ccci_ccif");
	scpsys_np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-scpsys");
	top_np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-topckgen");
	ifrao_np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-infracfg_ao");
	infr_np = of_find_compatible_node(NULL, NULL, "mediatek,infracfg");

	if (!md_np || !ccif_np || !scpsys_np || !top_np || !ifrao_np || !infr_np) {
		dev_err(&pdev->dev, "missing required MT6855 MD1/CCIF DT nodes\n");
		ret = -ENODEV;
		goto out_put_nodes;
	}

	of_property_read_u32(md_np, "mediatek,md_generation", &md_gen);
	if (md_gen != MT6855_MD_GEN_97) {
		dev_err(&pdev->dev, "unexpected md_generation=0x%x\n", md_gen);
		ret = -EINVAL;
		goto out_put_nodes;
	}
	ctx->md_gen = md_gen;
	of_property_read_u32(md_np, "mediatek,md_sub_version", &ctx->md_sub_ver);
	of_property_read_u32(md_np, "mediatek,power_flow_config", &ctx->power_flow_cfg);
	of_property_read_u32(md_np, "mediatek,srclken_o1", &ctx->srclken_o1);
	if (of_property_read_u32(ccif_np, "mediatek,sram_size", &ctx->sram_size))
		ctx->sram_size = CCIF_SRAM_SIZE_DEF;

	ret = parse_lk_layout(&pdev->dev, md_np, &ctx->lk_layout);
	if (ret)
		goto out_put_nodes;

	ctx->scpsys = of_iomap(scpsys_np, 0);
	ctx->topckgen = of_iomap(top_np, 0);
	ctx->infracfg_ao = of_iomap(ifrao_np, 0);
	ctx->infracfg = of_iomap(infr_np, 0);
	ctx->ap_ccif = of_iomap(ccif_np, 0);
	ctx->md_ccif = of_iomap(ccif_np, 1);
	if (!ctx->scpsys || !ctx->topckgen || !ctx->infracfg_ao ||
	    !ctx->infracfg || !ctx->ap_ccif || !ctx->md_ccif) {
		ret = -ENOMEM;
		goto out_unmap;
	}

	check_md_regulators(ctx, md_np);

	unmask_ccif_clocks(ctx);

	ctx->irq0 = of_irq_get(ccif_np, 0);
	ctx->irq1 = of_irq_get(ccif_np, 1);
	if (ctx->irq0 <= 0 || ctx->irq1 <= 0) {
		dev_err(&pdev->dev, "failed to resolve CCIF IRQs (%d, %d)\n",
			ctx->irq0, ctx->irq1);
		ret = -ENODEV;
		ctx->irq0 = 0;
		ctx->irq1 = 0;
		goto out_unmap;
	}

	ret = request_irq(ctx->irq0, mtk_md1_ccif_irq0, 0, "ccif0-ap", ctx);
	if (ret) {
		ctx->irq0 = 0;
		ctx->irq1 = 0;
		goto out_unmap;
	}
	ret = request_irq(ctx->irq1, mtk_md1_ccif_irq1, 0, "ccif0-md", ctx);
	if (ret) {
		ctx->irq1 = 0;
		goto out_unmap;
	}

	ctx->wdt_irq = of_irq_get(md_np, 0);
	if (ctx->wdt_irq > 0) {
		irq_set_irqchip_state(ctx->wdt_irq, IRQCHIP_STATE_PENDING, false);
		ret = request_irq(ctx->wdt_irq, mtk_md1_wdt_irq, 0,
				  "md-wdt", ctx);
		if (ret) {
			dev_warn(&pdev->dev, "failed to claim MD_WDT IRQ %d (%d)\n",
				 ctx->wdt_irq, ret);
			ctx->wdt_irq = 0;
		} else {
			ctx->wdt_irq_requested = true;
		}
	}

	reset_ccif_and_write_nbrt(ctx);

	ret = md_start_platform_and_power_off(ctx);
	if (ret)
		goto out_unmap;

	ret = mtk_md1_init_ccism_and_dbg_smem(ctx);
	if (ret)
		goto out_unmap;

	ret = mtk_md1_init_ccb_ctrl_smem(ctx);
	if (ret)
		goto out_unmap;

	ret = mtk_md1_scratch_init(ctx);
	if (ret)
		goto out_unmap;

	ret = mtk_md1_fs_root_init(ctx);
	if (ret)
		goto out_unmap;

	ret = mtk_md1_real_roots_init(ctx);
	if (ret)
		goto out_unmap;

	mtk_md1_amms_drdi_prepare(ctx);

	/*
	 * Start DPMAIF HW, rings, BAT/FRG pool population, and IRQ before MD1
	 * power-on/release while keeping netdev/data traffic post-HS3:
	 * - GPL ccci_fsm.c:374 -> ccci_hif.c:436-438 (BOOT_WAITING_FOR_HS1)
	 *   calls ccci_hif_start(CCIF_HIF_ID) then ccci_hif_start(DPMAIF_HIF_ID)
	 *   -> dpmaif_start() -> dpmaif_late_init() + ccci_dpmaif_bat_start_v3()
	 *   (ccci_hif_dpmaif_v3.c:3225-3441, dpmaif_bat_v3.c:945-1015) before
	 *   modem_sys1.c:410-428 (power_on + let_md_go).
	 * - Stock ccci_md_all.ko:0xeef0..0xf078 -> ccci_dpmaif.ko:0x12ca8..0x13178
	 *   (dpmaif_start.339 -> dpmaif_late_init.415 0x15324) matches this
	 *   pre-HS1 HW/ring/BAT/IRQ start.
	 * - Netdev registration and live data traffic stay after HS3 because GPL
	 *   ccci_fsm.c:419, port_proxy.c:491-498, and port_net.c:595-598 gate
	 *   all non-FS/RPC ports and ccmni state transitions on READY (HS3).
	 */
	if (allow_dpmaif_probe) {
		ret = mtk_md1_setup_dpmaif(ctx);
		if (ret)
			goto out_unmap;
		ret = mtk_md1_setup_dpmaif_data(ctx);
		if (ret)
			goto out_unmap;
	}

	ret = ensure_md1_power_and_clocks(ctx);
	if (ret) {
		md1_power_off_hw(ctx);
		goto out_unmap;
	}

	ret = release_md1_and_verify_hs1(ctx);
	if (ret) {
		md1_power_off_hw(ctx);
		goto out_unmap;
	}

	if (allow_dpmaif_probe) {
		ret = mtk_md1_setup_dpmaif_net(ctx);
		if (ret) {
			md1_power_off_hw(ctx);
			goto out_unmap;
		}
	} else {
		dev_info(ctx->dev,
			 "DPMAIF probe disabled (allow_dpmaif_probe=0); HS3 ready without DPMAIF setup\n");
	}

	ret = mtk_md1_setup_q5_ports(ctx);
	if (ret) {
		md1_power_off_hw(ctx);
		goto out_unmap;
	}
	goto out_put_nodes;

out_unmap:
	unmap_all_resources(ctx);
out_put_nodes:
	of_node_put(infr_np);
	of_node_put(ifrao_np);
	of_node_put(top_np);
	of_node_put(scpsys_np);
	of_node_put(ccif_np);
	of_node_put(md_np);
	return ret;
}

static void mtk_md1_boot_remove(struct platform_device *pdev)
{
	struct mtk_md1_boot *ctx = platform_get_drvdata(pdev);

	if (ctx) {
		mtk_md1_teardown_q5_ports(ctx);
		mtk_md1_log_fs_summary(ctx, "teardown");
		md1_power_off_hw(ctx);
		unmap_all_resources(ctx);
	}
}

static struct platform_driver mtk_md1_boot_driver = {
	.probe = mtk_md1_boot_probe,
	.remove = mtk_md1_boot_remove,
	.driver = {
		.name = DRV_NAME,
	},
};

static int __init mtk_md1_boot_init(void)
{
	struct device_node *md_np;
	int ret;

	md_np = of_find_compatible_node(NULL, NULL, "mediatek,mddriver");
	if (!md_np)
		return -ENODEV;
	of_node_put(md_np);

	ret = platform_driver_register(&mtk_md1_boot_driver);
	if (ret)
		return ret;

	mtk_md1_boot_pdev = platform_device_register_simple(DRV_NAME, -1, NULL, 0);
	if (IS_ERR(mtk_md1_boot_pdev)) {
		ret = PTR_ERR(mtk_md1_boot_pdev);
		mtk_md1_boot_pdev = NULL;
		platform_driver_unregister(&mtk_md1_boot_driver);
		return ret;
	}

	return 0;
}

static void __exit mtk_md1_boot_exit(void)
{
	platform_device_unregister(mtk_md1_boot_pdev);
	platform_driver_unregister(&mtk_md1_boot_driver);

	if (atomic_read(&mtk_md1_scratch_instances) != 0 ||
	    atomic_read(&mtk_md1_scratch_allocs) != 0) {
		pr_err(DRV_NAME ": scratch FS teardown incomplete on unload (instances=%d allocs=%d)\n",
		       atomic_read(&mtk_md1_scratch_instances),
		       atomic_read(&mtk_md1_scratch_allocs));
		WARN(1, DRV_NAME ": scratch FS resources left behind on module unload\n");
	}
}

module_init(mtk_md1_boot_init);
module_exit(mtk_md1_boot_exit);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 MD1 power/release and CCIF HS1 bring-up driver");
MODULE_LICENSE("GPL");
