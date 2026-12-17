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
#include <linux/bits.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/sizes.h>
#include <linux/spinlock.h>
#include <linux/wait.h>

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
#define MD1_HS1_WAIT_MS			5000U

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
#define CCIF_HS1_MAX_WORDS		16

struct lk_modem_info_v2 {
	__le64 tag_mem_addr;
	__le64 tag_mem_size;
	__le32 version;
	__le32 tag_num;
	__le32 md_enable_bitmap;
} __packed;

struct lk_tag_hdr {
	char name[LK_TAG_NAME_LEN];
	__le32 data_off;
	__le32 data_size;
	__le32 next_off;
} __packed;

struct lk_nc_smem_entry {
	__le64 ap_phy;
	__le64 ap_vir;
	__le32 id;
	__le32 ap_offset;
	__le32 size;
	__le32 flags;
	__le32 valid;
	__le32 md_offset;
} __packed;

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
	u32 sram_size;
	u32 md_gen;
	u32 md_sub_ver;
	u32 power_flow_cfg;
	u32 srclken_o1;
	u32 smem_0d_md_phy;
	u32 smem_0d_size;

	spinlock_t lock;
	wait_queue_head_t hs1_wq;
	u32 irq0_cnt;
	u32 irq1_cnt;
	u32 last_rchnum;
	u32 hs1_sram[CCIF_HS1_MAX_WORDS];
	bool hs1_captured;
};

static struct platform_device *mtk_md1_boot_pdev;

static bool is_hs1_header(const u32 *words)
{
	return words[1] == 0 && words[3] == CCIF_HS1_RESERVED;
}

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

static int parse_lk_smem_0d(struct device *dev, struct device_node *md_np,
			    u32 *md_phy_out, u32 *size_out)
{
	const struct lk_modem_info_v2 *info;
	u64 mem_addr, mem_size;
	u32 ver, tag_num, pos;
	void *tags_va;
	int prop_len = 0;
	int ret, i;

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
	    mem_size < sizeof(struct lk_tag_hdr) || mem_size > SZ_1M) {
		dev_err(dev, "invalid LK tag header: ver=%u num=%u addr=0x%llx sz=0x%llx\n",
			ver, tag_num, mem_addr, mem_size);
		return -EINVAL;
	}

	tags_va = memremap(mem_addr, mem_size, MEMREMAP_WB);
	if (!tags_va)
		return -ENOMEM;

	ret = -ENOENT;
	pos = 0;
	for (i = 0; i < tag_num; i++) {
		const struct lk_tag_hdr *hdr;
		u32 doff, dsz, noff;

		if (pos + sizeof(*hdr) > mem_size) {
			ret = -EFAULT;
			break;
		}
		hdr = tags_va + pos;
		doff = le32_to_cpu(hdr->data_off);
		dsz = le32_to_cpu(hdr->data_size);
		noff = le32_to_cpu(hdr->next_off);

		if (doff + dsz > mem_size || noff > mem_size) {
			ret = -EFAULT;
			break;
		}

		if (strncmp(hdr->name, "nc_smem_layout", LK_TAG_NAME_LEN) == 0) {
			u32 nent = dsz / sizeof(struct lk_nc_smem_entry);
			const struct lk_nc_smem_entry *ent = tags_va + doff;
			u32 j;

			for (j = 0; j < nent; j++) {
				if (le32_to_cpu(ent[j].id) == LK_SMEM_USER_CCISM_RAW &&
				    le32_to_cpu(ent[j].valid)) {
					*md_phy_out = MD_BANK4_NC_BASE +
						      le32_to_cpu(ent[j].md_offset);
					*size_out = le32_to_cpu(ent[j].size);
					ret = 0;
					break;
				}
			}
			break;
		}

		if (noff <= pos)
			break;
		pos = noff;
	}

	memunmap(tags_va);
	if (ret)
		dev_err(dev, "failed to locate nc_smem_layout id=0x%x (%d)\n",
			LK_SMEM_USER_CCISM_RAW, ret);
	return ret;
}

static void snapshot_ccif_sram(struct mtk_md1_boot *ctx, u32 rchnum)
{
	u32 i;

	if (!ctx->hs1_captured || (rchnum & CCIF_HS1_CH_BIT)) {
		for (i = 0; i < CCIF_HS1_MAX_WORDS; i++)
			ctx->hs1_sram[i] = readl(ctx->ap_ccif + CCIF_SRAM_BASE + i * 4);
		if (is_hs1_header(ctx->hs1_sram))
			ctx->hs1_captured = true;
	}
}

static irqreturn_t mtk_md1_ccif_irq0(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	unsigned long flags;
	u32 rchnum;

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	ctx->irq0_cnt++;
	ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx, rchnum);
	if (rchnum & 0xffffU)
		writel(rchnum & 0xffffU, ctx->ap_ccif + CCIF_ACK);
	spin_unlock_irqrestore(&ctx->lock, flags);

	wake_up(&ctx->hs1_wq);
	return IRQ_HANDLED;
}

static irqreturn_t mtk_md1_ccif_irq1(int irq, void *data)
{
	struct mtk_md1_boot *ctx = data;
	unsigned long flags;
	u32 rchnum;

	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	ctx->irq1_cnt++;
	ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx, rchnum);
	if (rchnum & 0x7fff8000U)
		writel(rchnum & 0x7fff8000U, ctx->ap_ccif + CCIF_ACK);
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

static int md_start_platform_and_power_off(struct mtk_md1_boot *ctx)
{
	struct arm_smccc_res res;
	u32 pwr_con, pwr_sta, val;
	int i, ret;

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
	pwr_con = readl(ctx->scpsys + SPM_MD1_PWR_CON);
	pwr_sta = readl(ctx->scpsys + SPM_PWR_STATUS);
	if ((pwr_sta & SPM_PWR_STA_MD1_BIT) || (pwr_con & SPM_MD1_PWR_ACK)) {
		dev_info(ctx->dev, "powering OFF LK-enabled MD1 MTCMOS (con=0x%08x sta=0x%08x)\n",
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
	usleep_range(1000, 2000);
	return 0;
}

static int ensure_md1_power_and_clocks(struct mtk_md1_boot *ctx)
{
	u32 val;
	int ret;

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
	writel(ctx->smem_0d_md_phy, ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_ADDR_OFF);
	writel(ctx->smem_0d_size, ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_SIZE_OFF);
	wmb(); /* Publish nbrt + SMEM 0xd descriptor before MD1 release */

	dev_info(ctx->dev, "ccif_reset done: +0x2f4..+0x2fc = 0x%08x 0x%08x 0x%08x\n",
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_NBRT_OFF),
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_ADDR_OFF),
		 readl(ctx->ap_ccif + CCIF_SRAM_BASE + CCIF_SRAM_SMEM_SIZE_OFF));
}

static int release_md1_and_verify_hs1(struct mtk_md1_boot *ctx)
{
	struct arm_smccc_res res;
	enum mtk_md1_boot_status_class status_cls;
	unsigned long flags;
	u32 sram[CCIF_HS1_MAX_WORDS];
	u32 rchnum, irq0_cnt, irq1_cnt, boot0, boot1, expected;
	int wait_rc;
	bool got_hs1;

	/* md_cd_let_md_go: BL31 writes 1 to MD boot_slave 0x20000024 */
	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_LET_MD_GO, 0, 0, 0, 0, 0, &res);
	dev_info(ctx->dev, "SMC LET_MD_GO: a0=0x%lx status0=0x%lx status1=0x%lx slave=0x%lx\n",
		 res.a0, res.a1, res.a2, res.a3);

	/* Wait for CCIF HS1 interrupt or poll RCHNUM/SRAM */
	wait_rc = wait_event_timeout(ctx->hs1_wq,
				     READ_ONCE(ctx->hs1_captured) ||
				     (readl(ctx->ap_ccif + CCIF_RCHNUM) & CCIF_HS1_CH_BIT),
				     msecs_to_jiffies(MD1_HS1_WAIT_MS));

	/* Also snapshot if HS1 landed before wait or IRQ not triggered */
	spin_lock_irqsave(&ctx->lock, flags);
	rchnum = readl(ctx->ap_ccif + CCIF_RCHNUM);
	if (rchnum)
		ctx->last_rchnum |= rchnum;
	snapshot_ccif_sram(ctx, rchnum ? rchnum : CCIF_HS1_CH_BIT);
	got_hs1 = ctx->hs1_captured;
	memcpy(sram, ctx->hs1_sram, sizeof(sram));
	rchnum = ctx->last_rchnum;
	irq0_cnt = ctx->irq0_cnt;
	irq1_cnt = ctx->irq1_cnt;
	spin_unlock_irqrestore(&ctx->lock, flags);

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, CCCI_SMC_OP_MD1_CTRL,
		      CCCI_SUB_GET_BOOT_STATUS, 0, 0, 0, 0, 0, &res);
	boot0 = (u32)res.a1;
	boot1 = (u32)res.a2;
	expected = mtk_md1_expected_boot_status(ctx->md_gen, ctx->md_sub_ver);
	status_cls = mtk_md1_classify_boot_status(boot0, sram[0], expected);

	dev_info(ctx->dev,
		 "post-release (wait_rc=%d): boot0=0x%08x (exp=0x%08x, %s) boot1=0x%08x irq=(%u,%u) rchnum=0x%08x ex=%d\n",
		 wait_rc, boot0, expected, mtk_md1_boot_status_desc(status_cls),
		 boot1, irq0_cnt, irq1_cnt, rchnum, !!(rchnum & CCIF_EX_CH_MASK));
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
	dev_info(ctx->dev, "HS1 match=%d (data0=0x%08x data1=0x%08x ch_len=0x%08x rsv=0x%08x)\n",
		 got_hs1, sram[0], sram[1], sram[2], sram[3]);

	if (!got_hs1)
		dev_warn(ctx->dev, "CCIF HS1 pattern not observed within %u ms (%s)\n",
			 MD1_HS1_WAIT_MS, mtk_md1_boot_status_desc(status_cls));

	return 0;
}

static void unmap_all_resources(struct mtk_md1_boot *ctx)
{
	if (ctx->irq0 > 0)
		free_irq(ctx->irq0, ctx);
	if (ctx->irq1 > 0)
		free_irq(ctx->irq1, ctx);
	if (ctx->reg_vmodem)
		regulator_put(ctx->reg_vmodem);
	if (ctx->reg_vsram)
		regulator_put(ctx->reg_vsram);
	if (ctx->md_ccif)
		iounmap(ctx->md_ccif);
	if (ctx->ap_ccif)
		iounmap(ctx->ap_ccif);
	if (ctx->infracfg)
		iounmap(ctx->infracfg);
	if (ctx->infracfg_ao)
		iounmap(ctx->infracfg_ao);
	if (ctx->topckgen)
		iounmap(ctx->topckgen);
	if (ctx->scpsys)
		iounmap(ctx->scpsys);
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

	ctx = devm_kzalloc(&pdev->dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dev = &pdev->dev;
	spin_lock_init(&ctx->lock);
	init_waitqueue_head(&ctx->hs1_wq);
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

	ret = parse_lk_smem_0d(&pdev->dev, md_np, &ctx->smem_0d_md_phy, &ctx->smem_0d_size);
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

	reset_ccif_and_write_nbrt(ctx);

	ret = md_start_platform_and_power_off(ctx);
	if (ret)
		goto out_unmap;

	ret = ensure_md1_power_and_clocks(ctx);
	if (ret)
		goto out_unmap;

	ret = release_md1_and_verify_hs1(ctx);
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

	if (ctx)
		unmap_all_resources(ctx);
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
}

module_init(mtk_md1_boot_init);
module_exit(mtk_md1_boot_exit);

MODULE_AUTHOR("Omnipha");
MODULE_DESCRIPTION("MediaTek MT6855 MD1 power/release and CCIF HS1 bring-up driver");
MODULE_LICENSE("GPL");
