// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 MFG/GPU power-on bring-up module (Route C1, issue #17).
 *
 * Executes the MT6855 MFG1/MFG2 MTCMOS, INFRACFG_AO bus-protection clear,
 * MFG_RPC, MFG_TOP_CONFIG (CG + HWAPM + HW DCM + AXI QoS), and TF-A
 * gpu_set_rgx_bus_secure SMC sequence recovered from stock mtk_gpufreq_mt6855
 * and gpueb modules, then reads RGX CORE_ID__PBVNC (0x13000020).
 *
 * Built as a manually-loaded module (not auto-probed at boot) so display/deck
 * boot path remains untouched.
 */

#include <linux/arm-smccc.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>

#define MT6855_PMIF_BASE		0x1c804000UL
#define MT6855_PMIF_SIZE		0x1000UL
#define PMIF_SWINF_2_ACC		0x0880
#define PMIF_SWINF_2_WDATA		0x0884
#define PMIF_SWINF_2_RDATA		0x0894
#define PMIF_SWINF_2_VLD_CLR		0x08a4
#define PMIF_SWINF_2_STA		0x08a8
#define PMIF_SWINF_IDLE			0x0
#define PMIF_SWINF_WFVLDCLR		0x6
#define PMIF_CMD_EXT_REG_LONG		3U
#define MT6363_SID			4U
#define MT6363_RG_BUCK0_EN		0x0240U
#define MT6363_RG_BUCK0_EN_SET		0x0241U
#define MT6363_RG_VBUCK5_VOSEL		0x0251U
#define MT6363_VBUCK5_EN_BIT		BIT(5)

#define MT6855_SLEEP_BASE		0x1c001000UL
#define MT6855_SLEEP_SIZE		0x1000UL
#define SLEEP_AOC_REQ			0x06ac
#define SLEEP_MFG1_PWR_CON		0x0ebc
#define SLEEP_MFG2_PWR_CON		0x0ec0
#define SLEEP_PWR_STA_MFG		0x0f30
#define SLEEP_PWR_STA_MFG01		0x0f3c

#define PWR_RST_B_BIT			BIT(0)
#define PWR_ISO_BIT			BIT(1)
#define PWR_ON_BIT			BIT(2)
#define PWR_ON_2ND_BIT			BIT(3)
#define PWR_CLK_DIS_BIT			BIT(4)
#define PWR_SRAM_PDN_BIT		BIT(8)
#define PWR_SRAM_PDN_ACK_BIT		BIT(12)
#define PWR_ACK_MASK			GENMASK(31, 30)

#define MT6855_INFRACFG_AO_BASE		0x10001000UL
#define MT6855_INFRACFG_AO_SIZE		0x1000UL
#define INFRA_EMISYS0_CLR		0x0c68
#define INFRA_EMISYS0_STA		0x0c6c
#define INFRA_MD0_CLR			0x0ca8
#define INFRA_MD0_STA			0x0cac
#define EMISYS0_MFG1_MASK		(BIT(18) | BIT(19))

#define MT6855_MFG_RPC_BASE		0x13f90000UL
#define MT6855_MFG_RPC_SIZE		0x2000UL
#define MFG_RPC_PWR_CON			0x1034
#define MFG_RPC_SLP_PROT_EN_SET		0x1040
#define MFG_RPC_SLP_PROT_EN_CLR		0x1044
#define MFG_RPC_SLP_PROT_EN_STA		0x1048
#define MFG_RPC_SLP_PROT_MASK		(GENMASK(19, 16) | GENMASK(3, 0))

#define MT6855_MFG_PLL_BASE		0x13fa0000UL
#define MT6855_MFG_PLL_SIZE		0x1000UL
#define MFGPLL_CON0			0x0008
#define MFGPLL_CON1			0x000c
#define MFGPLL_PWR_CON			0x0014

#define MT6855_MFG_TOP_BASE		0x13fbf000UL
#define MT6855_MFG_TOP_SIZE		0x1000UL
#define MFG_CG_STA			0x0000
#define MFG_CG_CLR			0x0008

#define MT6855_RGX_BASE			0x13000000UL
#define MT6855_RGX_SIZE			0x1000UL
#define RGX_CR_CORE_ID			0x0018
#define RGX_CR_CORE_ID_PBVNC		0x0020

#define MTK_SIP_KERNEL_GPUEB_CONTROL	0xc2000530UL

static unsigned int step_limit = 9;
module_param(step_limit, uint, 0444);
MODULE_PARM_DESC(step_limit, "Last power-on step to execute (1..9, default 9)");

static bool do_rgx_read = true;
module_param(do_rgx_read, bool, 0444);
MODULE_PARM_DESC(do_rgx_read, "Read RGX CORE_ID__PBVNC at 0x13000020 after power-on");

static int mt6855_pmif_wait_idle(void __iomem *pmif)
{
	u32 sta;
	int i;

	for (i = 0; i < 1000; i++) {
		sta = readl(pmif + PMIF_SWINF_2_STA);
		switch ((sta >> 1) & 0x7) {
		case PMIF_SWINF_WFVLDCLR:
			writel(1, pmif + PMIF_SWINF_2_VLD_CLR);
			break;
		case PMIF_SWINF_IDLE:
			return 0;
		default:
			break;
		}
		udelay(10);
	}
	return -ETIMEDOUT;
}

static int mt6855_spmi_read8(void __iomem *pmif, u8 sid, u16 addr, u8 *val)
{
	u32 sta, cmd;
	int ret;

	ret = mt6855_pmif_wait_idle(pmif);
	if (ret)
		return ret;

	cmd = (PMIF_CMD_EXT_REG_LONG << 30) | ((u32)sid << 24) | addr;
	writel(cmd, pmif + PMIF_SWINF_2_ACC);

	ret = readl_poll_timeout(pmif + PMIF_SWINF_2_STA, sta,
				 ((sta >> 1) & 0x7) == PMIF_SWINF_WFVLDCLR,
				 10, 10000);
	if (ret)
		return ret;

	*val = readl(pmif + PMIF_SWINF_2_RDATA) & 0xff;
	writel(1, pmif + PMIF_SWINF_2_VLD_CLR);
	return 0;
}

static int mt6855_spmi_write8(void __iomem *pmif, u8 sid, u16 addr, u8 val)
{
	u32 cmd;
	int ret;

	ret = mt6855_pmif_wait_idle(pmif);
	if (ret)
		return ret;

	writel(val, pmif + PMIF_SWINF_2_WDATA);
	cmd = (PMIF_CMD_EXT_REG_LONG << 30) | BIT(29) | ((u32)sid << 24) | addr;
	writel(cmd, pmif + PMIF_SWINF_2_ACC);
	return mt6855_pmif_wait_idle(pmif);
}

static int mt6855_mtcmos_on(void __iomem *sleep, u32 offs, const char *name)
{
	u32 val;
	int ret;

	val = readl(sleep + offs);
	pr_info("mt6855-mfg-pwr: %s before=0x%08x\n", name, val);

	val |= PWR_ON_BIT;
	writel(val, sleep + offs);
	val |= PWR_ON_2ND_BIT;
	writel(val, sleep + offs);

	ret = readl_poll_timeout(sleep + offs, val,
				 (val & PWR_ACK_MASK) == PWR_ACK_MASK,
				 10, 50000);
	if (ret) {
		pr_err("mt6855-mfg-pwr: %s PWR_ACK timeout (val=0x%08x)\n", name, val);
		return ret;
	}

	val &= ~PWR_CLK_DIS_BIT;
	writel(val, sleep + offs);
	val &= ~PWR_ISO_BIT;
	writel(val, sleep + offs);
	val |= PWR_RST_B_BIT;
	writel(val, sleep + offs);

	val &= ~PWR_SRAM_PDN_BIT;
	writel(val, sleep + offs);

	ret = readl_poll_timeout(sleep + offs, val,
				 !(val & PWR_SRAM_PDN_ACK_BIT),
				 10, 50000);
	if (ret) {
		pr_err("mt6855-mfg-pwr: %s SRAM_PDN_ACK timeout (val=0x%08x)\n", name, val);
		return ret;
	}

	pr_info("mt6855-mfg-pwr: %s on=0x%08x\n", name, readl(sleep + offs));
	return 0;
}

static int __init mt6855_mfg_pwr_init(void)
{
	void __iomem *pmif = NULL;
	void __iomem *sleep = NULL;
	void __iomem *infra = NULL;
	void __iomem *rpc = NULL;
	void __iomem *pll = NULL;
	void __iomem *top = NULL;
	void __iomem *rgx = NULL;
	struct arm_smccc_res smc_res;
	u8 buck_en = 0, vosel = 0;
	u32 val;
	int ret = 0;

	pmif = ioremap(MT6855_PMIF_BASE, MT6855_PMIF_SIZE);
	sleep = ioremap(MT6855_SLEEP_BASE, MT6855_SLEEP_SIZE);
	infra = ioremap(MT6855_INFRACFG_AO_BASE, MT6855_INFRACFG_AO_SIZE);
	rpc = ioremap(MT6855_MFG_RPC_BASE, MT6855_MFG_RPC_SIZE);
	pll = ioremap(MT6855_MFG_PLL_BASE, MT6855_MFG_PLL_SIZE);
	top = ioremap(MT6855_MFG_TOP_BASE, MT6855_MFG_TOP_SIZE);
	if (!pmif || !sleep || !infra || !rpc || !pll || !top) {
		ret = -ENOMEM;
		goto out;
	}

	/*
	 * Step 1: __gpufreq_aoc_control(POWER_ON) — acquire SPM_SEMA_M4
	 * (SLEEP+0x6ac bit 0), clear MFG AOC ISO (bit 9) and LATCH (bit 10)
	 * in SLEEP+0xf30 (SPM_SOC_BUCK_ISO_CON), then release SPM_SEMA_M4.
	 * Must run BEFORE powering MFG1 / issuing any GPU AXI transactions.
	 */
	if (step_limit >= 1) {
		u32 f30_before = readl(sleep + SLEEP_PWR_STA_MFG);

		val = readl(sleep + SLEEP_AOC_REQ);
		pr_info("mt6855-mfg-pwr: step1 AOC before: sema=0x%08x f30=0x%08x\n",
			val, f30_before);
		if (!(val & BIT(0))) {
			writel(val | BIT(0), sleep + SLEEP_AOC_REQ);
			ret = readl_poll_timeout(sleep + SLEEP_AOC_REQ, val,
						 val & BIT(0), 10, 50000);
			if (ret) {
				pr_err("mt6855-mfg-pwr: step1 SPM_SEMA_M4 acquire timeout (0x%08x)\n",
				       val);
				goto out;
			}
		}

		/* Clear AOC ISO (bit 9) then AOC LATCH (bit 10) */
		writel(readl(sleep + SLEEP_PWR_STA_MFG) & ~BIT(9),
		       sleep + SLEEP_PWR_STA_MFG);
		writel(readl(sleep + SLEEP_PWR_STA_MFG) & ~BIT(10),
		       sleep + SLEEP_PWR_STA_MFG);

		/* Release SPM_SEMA_M4 (write 1 to toggle bit 0 back to 0) */
		val = readl(sleep + SLEEP_AOC_REQ);
		if (val & BIT(0)) {
			writel(val | BIT(0), sleep + SLEEP_AOC_REQ);
			ret = readl_poll_timeout(sleep + SLEEP_AOC_REQ, val,
						 !(val & BIT(0)), 10, 50000);
			if (ret)
				pr_warn("mt6855-mfg-pwr: step1 SPM_SEMA_M4 release timeout (0x%08x)\n",
					val);
		}
		pr_info("mt6855-mfg-pwr: step1 AOC after: sema=0x%08x f30=0x%08x\n",
			readl(sleep + SLEEP_AOC_REQ),
			readl(sleep + SLEEP_PWR_STA_MFG));
	}

	/* Step 0: Set VGPU >= 650 mV (480 MHz OPP needs 637.5 mV) & enable MT6363 VBUCK5 */
	ret = mt6855_spmi_read8(pmif, MT6363_SID, MT6363_RG_BUCK0_EN, &buck_en);
	if (!ret)
		ret = mt6855_spmi_read8(pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
	if (ret) {
		pr_err("mt6855-mfg-pwr: step0 SPMI read failed: %d\n", ret);
		goto out;
	}
	pr_info("mt6855-mfg-pwr: step0 MT6363 BUCK0_EN=0x%02x VBUCK5_VOSEL=0x%02x (%u.%02u mV)\n",
		buck_en, vosel, (vosel * 625) / 100, (vosel * 625) % 100);
	if (vosel < 0x68) {
		ret = mt6855_spmi_write8(pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, 0x68);
		if (ret) {
			pr_err("mt6855-mfg-pwr: step0 VBUCK5 VOSEL write failed: %d\n", ret);
			goto out;
		}
		mt6855_spmi_read8(pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
		pr_info("mt6855-mfg-pwr: step0 VBUCK5_VOSEL raised to 0x%02x (%u.%02u mV)\n",
			vosel, (vosel * 625) / 100, (vosel * 625) % 100);
	}
	if (!(buck_en & MT6363_VBUCK5_EN_BIT)) {
		ret = mt6855_spmi_write8(pmif, MT6363_SID, MT6363_RG_BUCK0_EN_SET,
					 MT6363_VBUCK5_EN_BIT);
		if (ret) {
			pr_err("mt6855-mfg-pwr: step0 VBUCK5 enable failed: %d\n", ret);
			goto out;
		}
		usleep_range(1000, 2000);
		mt6855_spmi_read8(pmif, MT6363_SID, MT6363_RG_BUCK0_EN, &buck_en);
		pr_info("mt6855-mfg-pwr: step0 MT6363 BUCK0_EN after=0x%02x\n", buck_en);
	}

	/* Step 2: MTCMOS MFG1 + INFRACFG_AO bus-protection clear */
	if (step_limit >= 2) {
		ret = mt6855_mtcmos_on(sleep, SLEEP_MFG1_PWR_CON, "MFG1");
		if (ret)
			goto out;

		writel(BIT(3), infra + INFRA_MD0_CLR);
		writel(BIT(2), infra + INFRA_MD0_CLR);
		writel(EMISYS0_MFG1_MASK, infra + INFRA_EMISYS0_CLR);
		writel(BIT(1), infra + INFRA_MD0_CLR);
		writel(BIT(0), infra + INFRA_MD0_CLR);
		udelay(10);

		pr_info("mt6855-mfg-pwr: step2 EMISYS0_STA=0x%08x MD0_STA=0x%08x MFG01_STA=0x%08x\n",
			readl(infra + INFRA_EMISYS0_STA),
			readl(infra + INFRA_MD0_STA),
			readl(sleep + SLEEP_PWR_STA_MFG01));
	}

	/*
	 * Step 3: MTCMOS MFG2 — only power on manually if still in cold reset
	 * (PWR_ISO=1, PWR_RST_B=0). Once HWAPM (Step 6) is armed, HWAPM owns
	 * MFG2 shader-core auto-sleep and software must not fight it.
	 */
	if (step_limit >= 3) {
		val = readl(sleep + SLEEP_MFG2_PWR_CON);
		if (val & PWR_ISO_BIT) {
			ret = mt6855_mtcmos_on(sleep, SLEEP_MFG2_PWR_CON, "MFG2");
			if (ret)
				goto out;
		} else {
			pr_info("mt6855-mfg-pwr: step3 MFG2 already released to HWAPM (0x%08x)\n",
				val);
		}
		pr_info("mt6855-mfg-pwr: step3 MFG01_STA=0x%08x\n",
			readl(sleep + SLEEP_PWR_STA_MFG01));
	}

	/* Step 4: MFG_RPC sleep-protect clear (0x13f91044) & clock mux (0x13f91034) */
	if (step_limit >= 4) {
		pr_info("mt6855-mfg-pwr: step4 MFG_RPC SLP_PROT before set=0x%08x sta=0x%08x\n",
			readl(rpc + MFG_RPC_SLP_PROT_EN_SET),
			readl(rpc + MFG_RPC_SLP_PROT_EN_STA));
		writel(GENMASK(19, 16), rpc + MFG_RPC_SLP_PROT_EN_CLR);
		udelay(10);
		writel(GENMASK(3, 0), rpc + MFG_RPC_SLP_PROT_EN_CLR);
		udelay(10);
		pr_info("mt6855-mfg-pwr: step4 MFG_RPC SLP_PROT after  set=0x%08x sta=0x%08x\n",
			readl(rpc + MFG_RPC_SLP_PROT_EN_SET),
			readl(rpc + MFG_RPC_SLP_PROT_EN_STA));

		val = readl(rpc + MFG_RPC_PWR_CON);
		pr_info("mt6855-mfg-pwr: step4 MFG_RPC+0x1034 before=0x%08x\n", val);
		val |= BIT(5);
		writel(val, rpc + MFG_RPC_PWR_CON);
		val = readl(rpc + MFG_RPC_PWR_CON);
		val |= BIT(4);
		val &= ~BIT(0);
		writel(val, rpc + MFG_RPC_PWR_CON);
		pr_info("mt6855-mfg-pwr: step4 MFG_RPC+0x1034 after=0x%08x\n",
			readl(rpc + MFG_RPC_PWR_CON));
	}

	/* Step 5: Enable MFGPLL (480 MHz) + ungate MFG_TOP_CONFIG BG3D clock gate */
	if (step_limit >= 5) {
		pr_info("mt6855-mfg-pwr: step5 MFGPLL before CON0=0x%08x CON1=0x%08x PWR=0x%08x\n",
			readl(pll + MFGPLL_CON0), readl(pll + MFGPLL_CON1),
			readl(pll + MFGPLL_PWR_CON));
		writel(readl(pll + MFGPLL_PWR_CON) | BIT(0), pll + MFGPLL_PWR_CON);
		udelay(2);
		writel(readl(pll + MFGPLL_PWR_CON) & ~BIT(1), pll + MFGPLL_PWR_CON);
		udelay(2);
		writel(readl(pll + MFGPLL_CON0) | BIT(0), pll + MFGPLL_CON0);
		udelay(30);
		pr_info("mt6855-mfg-pwr: step5 MFGPLL after  CON0=0x%08x CON1=0x%08x PWR=0x%08x\n",
			readl(pll + MFGPLL_CON0), readl(pll + MFGPLL_CON1),
			readl(pll + MFGPLL_PWR_CON));

		pr_info("mt6855-mfg-pwr: step5 MFG_CG_STA before=0x%08x\n",
			readl(top + MFG_CG_STA));
		writel(BIT(0), top + MFG_CG_CLR);
		pr_info("mt6855-mfg-pwr: step5 MFG_CG_STA after=0x%08x\n",
			readl(top + MFG_CG_STA));
	}

	/* Step 6: HWAPM core-switch sequence (MFG_TOP_CONFIG 0xc00..0xc34) */
	if (step_limit >= 6) {
		writel(0x01a80000, top + 0xc10);
		writel(0x00080010, top + 0xc14);
		writel(0x00100008, top + 0xc18);
		writel(0x00b800c8, top + 0xc1c);
		writel(0x00b000c0, top + 0xc20);
		writel(0x00c000c8, top + 0xc24);
		writel(0x00b000b8, top + 0xc28);
		writel(0x00d000d0, top + 0xc2c);
		writel(0x00d000d0, top + 0xc30);
		writel(0x00d00000, top + 0xc34);
		writel(0x9004001b, top + 0xc00);
		writel(0x8004001b, top + 0xc00);
		pr_info("mt6855-mfg-pwr: step6 HWAPM armed (0xc00=0x%08x)\n",
			readl(top + 0xc00));
	}

	/* Step 7: HW DCM + AXI QoS transaction config */
	if (step_limit >= 7) {
		val = readl(top + 0x10) | 0x803f;
		writel(val, top + 0x10);
		val = readl(top + 0x20) | 0x02800000;
		writel(val, top + 0x20);
		val = (readl(top + 0xb0) & 0xffdf9aff) | 0x6000;
		writel(val, top + 0xb0);

		writel(0x1818f783, top + 0x8a0);
		writel(0x1818f783, top + 0x8b0);
		writel(0x00000000, top + 0x700);
		writel(0xa0000020, top + 0x704);
		writel(0xa0000020, top + 0x708);
		writel(0x00400400, top + 0x70c);
		writel(0x00000000, top + 0x710);
		writel(0x00000000, top + 0x714);
		writel(0x00000000, top + 0x718);
		writel(0x00000000, top + 0x71c);
		writel(0x00000000, top + 0x720);
		writel(0x00000000, top + 0x724);
		pr_info("mt6855-mfg-pwr: step7 HW DCM & AXI QoS programmed\n");
	}

	/* Step 8: TF-A RGX bus security SMC (gpueb.ko gpu_set_rgx_bus_secure) */
	if (step_limit >= 8) {
		arm_smccc_smc(MTK_SIP_KERNEL_GPUEB_CONTROL, 1, 0, 0, 0, 0, 0, 0, &smc_res);
		pr_info("mt6855-mfg-pwr: step8 SMC 0xc2000530(1) -> a0=0x%lx a1=0x%lx\n",
			smc_res.a0, smc_res.a1);
	}

	/* Step 9: Read RGX CORE_ID__PBVNC (0x13000020) and CORE_ID (0x13000018) */
	if (step_limit >= 9 && do_rgx_read) {
		u64 pbvnc;
		u32 core_id;

		rgx = ioremap(MT6855_RGX_BASE, MT6855_RGX_SIZE);
		if (!rgx) {
			ret = -ENOMEM;
			goto out;
		}
		core_id = readl(rgx + RGX_CR_CORE_ID);
		pbvnc = readq(rgx + RGX_CR_CORE_ID_PBVNC);
		pr_info("mt6855-mfg-pwr: step9 RGX CORE_ID=0x%08x PBVNC=0x%016llx (%u.%u.%u.%u)\n",
			core_id, pbvnc,
			(unsigned int)((pbvnc >> 48) & 0xffff),
			(unsigned int)((pbvnc >> 32) & 0xffff),
			(unsigned int)((pbvnc >> 16) & 0xffff),
			(unsigned int)(pbvnc & 0xffff));
	}

out:
	if (rgx)
		iounmap(rgx);
	if (top)
		iounmap(top);
	if (pll)
		iounmap(pll);
	if (rpc)
		iounmap(rpc);
	if (infra)
		iounmap(infra);
	if (sleep)
		iounmap(sleep);
	if (pmif)
		iounmap(pmif);
	return ret;
}

static void __exit mt6855_mfg_pwr_exit(void)
{
	pr_info("mt6855-mfg-pwr: unloaded (MFG domains left powered for GPU driver)\n");
}

module_init(mt6855_mfg_pwr_init);
module_exit(mt6855_mfg_pwr_exit);

MODULE_DESCRIPTION("MediaTek MT6855 MFG/GPU power-on bring-up helper");
MODULE_LICENSE("GPL");
