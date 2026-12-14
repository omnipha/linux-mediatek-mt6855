// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6855 MFG/GPU power, runtime PM, and DVFS controller (issue #17).
 *
 * Executes the MT6855 AOC/SPM, MT6363 VBUCK5 (VGPU), MT6369 VSRAM_CORE (VSRAM),
 * MFG1/MFG2 MTCMOS, INFRACFG_AO bus-protection, MFG_RPC, MFGPLL, MFG_TOP_CONFIG
 * (CG + HWAPM + HW DCM + AXI QoS), and TF-A gpu_set_rgx_bus_secure SMC
 * sequences recovered from stock mtk_gpufreq_mt6855, mt6363-regulator,
 * mt6369-regulator, and gpueb modules.
 *
 * Exports power and OPP scaling hooks consumed by pvrsrvkm_mt6855.ko and
 * exposes /sys/kernel/mt6855_gpu/ for inspection and governor/OPP control.
 */

#include <linux/arm-smccc.h>
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/soc/mediatek/mt6855-mfg-pwr.h>
#include <linux/sysfs.h>
#include <linux/thermal.h>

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
#define MT6363_RG_BUCK0_EN_CLR		0x0242U
#define MT6363_RG_VBUCK5_VOSEL		0x0251U
#define MT6363_VBUCK5_EN_BIT		BIT(5)

#define MT6369_SID			5U
#define MT6369_RG_VSRAM_CORE_VOSEL	0x1b3eU
#define MT6369_RG_VSRAM_CORE_EN		0x1d07U
#define MT6369_VSRAM_MIN_10UV		40000U	/* 400.00 mV */
#define MT6369_VSRAM_STEP_10UV		625U	/* 6.25 mV */
#define MT6369_VSRAM_MASK		0x7fU

#define VGPU_STEP_10UV			625U	/* 6.25 mV */
#define VSRAM_THRESHOLD_10UV		75000U	/* 750.00 mV */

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
#define INFRA_EMISYS0_SET		0x0c64
#define INFRA_EMISYS0_CLR		0x0c68
#define INFRA_EMISYS0_STA		0x0c6c
#define INFRA_MD0_SET			0x0ca4
#define INFRA_MD0_CLR			0x0ca8
#define INFRA_MD0_STA			0x0cac
#define EMISYS0_MFG1_MASK		(BIT(18) | BIT(19))

#define MT6855_MFG_RPC_BASE		0x13f90000UL
#define MT6855_MFG_RPC_SIZE		0x2000UL
#define MFG_RPC_PWR_CON			0x1034
#define MFG_RPC_SLP_PROT_EN_SET		0x1040
#define MFG_RPC_SLP_PROT_EN_CLR		0x1044
#define MFG_RPC_SLP_PROT_EN_STA		0x1048

#define MT6855_MFG_PLL_BASE		0x13fa0000UL
#define MT6855_MFG_PLL_SIZE		0x1000UL
#define MFGPLL_CON0			0x0008
#define MFGPLL_CON1			0x000c
#define MFGPLL_PWR_CON			0x0014
#define MFGPLL_PCW_CHG			BIT(31)

#define MT6855_MFG_TOP_BASE		0x13fbf000UL
#define MT6855_MFG_TOP_SIZE		0x1000UL
#define MFG_CG_STA			0x0000
#define MFG_CG_SET			0x0004
#define MFG_CG_CLR			0x0008

#define MT6855_RGX_BASE			0x13000000UL
#define MT6855_RGX_SIZE			0x1000UL
#define RGX_CR_CORE_ID			0x0018
#define RGX_CR_CORE_ID_PBVNC		0x0020

/* GPUEB mailbox0 (IPI_ID_GPUFREQ = pin 1, 8 slots = 32 bytes each) */
#define MT6855_GPUEB_MBOX_SRAM_BASE	0x13c5f000UL
#define MT6855_GPUEB_MBOX_SRAM_SIZE	0x1000UL
#define GPUEB_MBOX0_BASE_OFF		0x0d80U
#define GPUEB_GPUFREQ_SEND_OFF		(GPUEB_MBOX0_BASE_OFF + 4U * 4U)  /* slot 4 = +0x10 */
#define GPUEB_GPUFREQ_RECV_OFF		(GPUEB_MBOX0_BASE_OFF + 54U * 4U) /* slot 54 = +0xd8 */

#define MT6855_GPUEB_MBOX_IRQ_BASE	0x13c62000UL
#define MT6855_GPUEB_MBOX_IRQ_SIZE	0x1000UL
#define GPUEB_MBOX0_SEND_STA		0x0000U
#define GPUEB_MBOX0_SET			0x0004U
#define GPUEB_MBOX0_CLR			0x0074U
#define GPUEB_MBOX0_RECV_STA		0x0078U
#define GPUEB_PIN_GPUFREQ_BIT		BIT(1)

#define GPUFREQ_IPI_CMD_GET_FREQ_BY_IDX	1U
#define GPUFREQ_IPI_CMD_POWER_CONTROL	6U
#define GPUFREQ_IPI_CMD_COMMIT		7U
#define GPUFREQ_IPI_CMD_FIX_TARGET_OPP	14U
#define GPUFREQ_TARGET_GPU		1U

#define MTK_SIP_KERNEL_GPUEB_CONTROL	0xc2000530UL

struct mt6855_gpu_opp {
	unsigned int freq_khz;
	unsigned int vgpu_10uv;
	unsigned int vsram_10uv;
	u8 posdiv;
};

/*
 * Signed MT6855 GPU OPP table extracted from stock mtk_gpufreq_mt6855.ko
 * (g_default_gpu, 37 entries, 950 MHz .. 390 MHz, all posdiv=2).
 */
static const struct mt6855_gpu_opp mt6855_gpu_opp_table[] = {
	{ 950000, 80000, 80000, 2 }, /* OPP  0 */
	{ 943000, 79375, 80000, 2 }, /* OPP  1 */
	{ 937000, 78750, 80000, 2 }, /* OPP  2 */
	{ 931000, 78125, 80000, 2 }, /* OPP  3 */
	{ 925000, 77500, 80000, 2 }, /* OPP  4 */
	{ 918000, 76875, 80000, 2 }, /* OPP  5 */
	{ 912000, 76250, 80000, 2 }, /* OPP  6 */
	{ 906000, 75625, 80000, 2 }, /* OPP  7 */
	{ 900000, 75000, 75000, 2 }, /* OPP  8 */
	{ 885000, 74375, 75000, 2 }, /* OPP  9 */
	{ 870000, 73750, 75000, 2 }, /* OPP 10 */
	{ 855000, 73125, 75000, 2 }, /* OPP 11 */
	{ 840000, 72500, 75000, 2 }, /* OPP 12 */
	{ 825000, 71875, 75000, 2 }, /* OPP 13 */
	{ 810000, 71250, 75000, 2 }, /* OPP 14 */
	{ 795000, 70625, 75000, 2 }, /* OPP 15 */
	{ 780000, 70000, 75000, 2 }, /* OPP 16 */
	{ 765000, 69375, 75000, 2 }, /* OPP 17 */
	{ 750000, 68750, 75000, 2 }, /* OPP 18 */
	{ 735000, 68125, 75000, 2 }, /* OPP 19 */
	{ 720000, 67500, 75000, 2 }, /* OPP 20 */
	{ 705000, 66875, 75000, 2 }, /* OPP 21 */
	{ 690000, 66250, 75000, 2 }, /* OPP 22 */
	{ 675000, 65625, 75000, 2 }, /* OPP 23 */
	{ 660000, 65000, 75000, 2 }, /* OPP 24 */
	{ 637000, 65000, 75000, 2 }, /* OPP 25 */
	{ 615000, 65000, 75000, 2 }, /* OPP 26 */
	{ 592000, 64375, 75000, 2 }, /* OPP 27 */
	{ 570000, 64375, 75000, 2 }, /* OPP 28 */
	{ 547000, 64375, 75000, 2 }, /* OPP 29 */
	{ 525000, 63750, 75000, 2 }, /* OPP 30 */
	{ 502000, 63750, 75000, 2 }, /* OPP 31 (Preloader/LK boot default) */
	{ 480000, 63750, 75000, 2 }, /* OPP 32 */
	{ 457000, 63125, 75000, 2 }, /* OPP 33 */
	{ 435000, 63125, 75000, 2 }, /* OPP 34 */
	{ 412000, 63125, 75000, 2 }, /* OPP 35 */
	{ 390000, 62500, 75000, 2 }, /* OPP 36 */
};

#define MT6855_GPU_OPP_NUM	ARRAY_SIZE(mt6855_gpu_opp_table)
#define MT6855_GPU_DEFAULT_OPP	31 /* 502 MHz (matches LK CON1=0x02134ec5) */

/*
 * Thermal cooling states -> minimum allowed OPP index (max frequency ceiling):
 *   state 0: OPP  0 (950 MHz, unclamped)
 *   state 1: OPP 20 (720 MHz)
 *   state 2: OPP 32 (480 MHz)
 *   state 3: OPP 36 (390 MHz)
 */
static const int mt6855_gpu_cool_opps[] = { 0, 20, 32, 36 };
#define MT6855_GPU_COOL_MAX_STATE	(ARRAY_SIZE(mt6855_gpu_cool_opps) - 1)

static unsigned int step_limit = 9;
module_param(step_limit, uint, 0444);
MODULE_PARM_DESC(step_limit, "Last power-on step to execute (1..9, default 9)");

static bool do_rgx_read = true;
module_param(do_rgx_read, bool, 0444);
MODULE_PARM_DESC(do_rgx_read, "Read RGX CORE_ID__PBVNC at 0x13000020 after power-on");

static int init_opp = MT6855_GPU_DEFAULT_OPP;
module_param(init_opp, int, 0444);
MODULE_PARM_DESC(init_opp, "Initial GPU OPP index (0=950MHz .. 36=390MHz, default 31=502MHz)");

static bool use_gpueb = true;
module_param(use_gpueb, bool, 0444);
MODULE_PARM_DESC(use_gpueb, "Use GPUEB RV33 mailbox IPI for full voltage+clock DVFS (default true)");

struct mt6855_mfg_state {
	void __iomem *pmif;
	void __iomem *sleep;
	void __iomem *infra;
	void __iomem *rpc;
	void __iomem *pll;
	void __iomem *top;
	void __iomem *eb_sram;
	void __iomem *eb_irq;
	struct kobject *kobj;
	struct thermal_cooling_device *cdev;
	struct mutex lock;
	bool gpueb_alive;
	bool hw_powered;
	int power_count;
	int cur_opp;
	int thermal_min_opp;
	unsigned long thermal_state;
	unsigned long thermal_clamp_count;
	unsigned int cur_freq_khz;
	unsigned int cur_vgpu_10uv;
	unsigned int cur_vsram_10uv;
	unsigned int vsram_floor_10uv;
	enum mt6855_gpu_governor governor;
	unsigned long dvfs_count;
	unsigned long power_on_count;
	unsigned long power_off_count;
	mt6855_mfg_dvfs_cb_t dvfs_cb;
};

static struct mt6855_mfg_state g_mfg = {
	.lock = __MUTEX_INITIALIZER(g_mfg.lock),
	.cur_opp = MT6855_GPU_DEFAULT_OPP,
	.governor = MT6855_GPU_GOV_ONDEMAND,
};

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

static u32 mt6855_calc_pcw(unsigned int freq_khz, u8 posdiv)
{
	u64 f_100k = freq_khz / 100U;
	u64 vco_q14 = (f_100k << posdiv) << 14;
	u64 tmp = div_u64(vco_q14, 26U);

	return (u32)div_u64(tmp + 5U, 10U);
}

static unsigned int mt6855_decode_mfgpll_khz(u32 con1)
{
	u64 pcw = con1 & 0x3fffffU;
	u32 posdiv = (con1 >> 24) & 0x7U;
	u64 f_100k = (((pcw * 260ULL) + 130ULL) >> 14) >> posdiv;

	return (unsigned int)(f_100k * 100ULL);
}

static int mt6855_gpueb_ipi_locked(const u32 tx[8], u32 rx[8])
{
	u32 sta;
	int i, ret;

	if (!g_mfg.eb_sram || !g_mfg.eb_irq)
		return -ENODEV;

	/* Clear any stale recv bit for pin 1 */
	if (readl(g_mfg.eb_irq + GPUEB_MBOX0_RECV_STA) & GPUEB_PIN_GPUFREQ_BIT)
		writel(GPUEB_PIN_GPUFREQ_BIT, g_mfg.eb_irq + GPUEB_MBOX0_CLR);

	/* Wait until previous send on pin 1 is idle */
	ret = readl_poll_timeout(g_mfg.eb_irq + GPUEB_MBOX0_SEND_STA, sta,
				 !(sta & GPUEB_PIN_GPUFREQ_BIT), 10, 50000);
	if (ret)
		return -EBUSY;

	for (i = 0; i < 8; i++)
		writel(tx[i], g_mfg.eb_sram + GPUEB_GPUFREQ_SEND_OFF + i * 4);
	wmb();

	/* Ring GPUEB doorbell for IPI_ID_GPUFREQ (pin 1) */
	writel(GPUEB_PIN_GPUFREQ_BIT, g_mfg.eb_irq + GPUEB_MBOX0_SET);

	/* Wait for GPUEB reply on pin 1 (up to 100 ms) */
	ret = readl_poll_timeout(g_mfg.eb_irq + GPUEB_MBOX0_RECV_STA, sta,
				 (sta & GPUEB_PIN_GPUFREQ_BIT), 20, 100000);
	if (ret)
		return -ETIMEDOUT;

	rmb();
	for (i = 0; i < 8; i++)
		rx[i] = readl(g_mfg.eb_sram + GPUEB_GPUFREQ_RECV_OFF + i * 4);

	/* Acknowledge reply */
	writel(GPUEB_PIN_GPUFREQ_BIT, g_mfg.eb_irq + GPUEB_MBOX0_CLR);
	return 0;
}

static void mt6855_gpueb_probe_locked(void)
{
	u32 tx[8] = { GPUFREQ_IPI_CMD_GET_FREQ_BY_IDX, GPUFREQ_TARGET_GPU, 0 };
	u32 rx[8] = {};
	int ret;

	if (!use_gpueb)
		return;

	ret = mt6855_gpueb_ipi_locked(tx, rx);
	if (ret) {
		pr_info("mt6855-mfg-pwr: GPUEB IPI probe returned %d (using AP direct MFGPLL)\n", ret);
		g_mfg.gpueb_alive = false;
		return;
	}

	pr_info("mt6855-mfg-pwr: GPUEB IPI ALIVE! GET_FREQ(OPP 0) rx=[0x%x, 0x%x, %u, 0x%x]\n",
		rx[0], rx[1], rx[2], rx[3]);
	g_mfg.gpueb_alive = (rx[2] >= 300000 && rx[2] <= 1200000);
}

static int mt6855_set_vgpu_locked(unsigned int target_10uv)
{
	u8 vosel = (u8)(target_10uv / VGPU_STEP_10UV);
	unsigned int old_10uv = g_mfg.cur_vgpu_10uv;
	unsigned int diff;
	int ret;

	ret = mt6855_spmi_write8(g_mfg.pmif, MT6363_SID,
				 MT6363_RG_VBUCK5_VOSEL, vosel);
	if (ret)
		return ret;

	diff = (target_10uv > old_10uv) ? (target_10uv - old_10uv) :
					  (old_10uv - target_10uv);
	/* Conservative ramp delay: up 12.5 mV/us, down 6.25 mV/us + margin */
	udelay(diff / 625U + 25U);
	g_mfg.cur_vgpu_10uv = vosel * VGPU_STEP_10UV;
	return 0;
}

static int mt6855_set_vsram_locked(unsigned int target_10uv)
{
	u8 old_reg = 0, new_sel, new_reg;
	unsigned int clamped = max(target_10uv, g_mfg.vsram_floor_10uv);
	int ret;

	if (clamped < MT6369_VSRAM_MIN_10UV)
		clamped = MT6369_VSRAM_MIN_10UV;

	new_sel = (u8)((clamped - MT6369_VSRAM_MIN_10UV) / MT6369_VSRAM_STEP_10UV);
	if (new_sel > MT6369_VSRAM_MASK)
		new_sel = MT6369_VSRAM_MASK;

	ret = mt6855_spmi_read8(g_mfg.pmif, MT6369_SID,
				MT6369_RG_VSRAM_CORE_VOSEL, &old_reg);
	if (ret)
		return ret;

	new_reg = (old_reg & ~MT6369_VSRAM_MASK) | new_sel;
	if (new_reg != old_reg) {
		ret = mt6855_spmi_write8(g_mfg.pmif, MT6369_SID,
					 MT6369_RG_VSRAM_CORE_VOSEL, new_reg);
		if (ret)
			return ret;
		udelay(50);
	}
	g_mfg.cur_vsram_10uv = MT6369_VSRAM_MIN_10UV + new_sel * MT6369_VSRAM_STEP_10UV;
	return 0;
}

/*
 * Safe two-step VGPU/VSRAM scaling matching stock __gpufreq_volt_scale_gpu():
 * keeps VSRAM >= VGPU and |VSRAM - VGPU| within buck-SRAM delta bounds.
 */
static int mt6855_scale_volt_locked(unsigned int target_vgpu,
				    unsigned int target_vsram)
{
	unsigned int cur_vgpu = g_mfg.cur_vgpu_10uv;
	unsigned int cur_vsram = g_mfg.cur_vsram_10uv;
	int ret;

	target_vsram = max(target_vsram, g_mfg.vsram_floor_10uv);

	if (target_vgpu > cur_vgpu) {
		if (target_vsram > cur_vsram) {
			if (cur_vgpu < VSRAM_THRESHOLD_10UV) {
				ret = mt6855_set_vgpu_locked(VSRAM_THRESHOLD_10UV);
				if (ret)
					return ret;
			}
			ret = mt6855_set_vsram_locked(target_vsram);
			if (ret)
				return ret;
		}
		return mt6855_set_vgpu_locked(target_vgpu);
	}

	if (target_vgpu < cur_vgpu) {
		if (target_vsram < cur_vsram) {
			if (cur_vgpu > VSRAM_THRESHOLD_10UV) {
				ret = mt6855_set_vgpu_locked(VSRAM_THRESHOLD_10UV);
				if (ret)
					return ret;
			}
			ret = mt6855_set_vsram_locked(target_vsram);
			if (ret)
				return ret;
		}
		return mt6855_set_vgpu_locked(target_vgpu);
	}

	if (target_vsram != cur_vsram)
		return mt6855_set_vsram_locked(target_vsram);

	return 0;
}

/*
 * Program MFGPLL to target frequency matching stock __gpufreq_freq_scale_gpu():
 * park clock mux off MFGPLL (MFG_RPC+0x1034 bit 4 = 0), write MFGPLL_CON1 with
 * PCW_CHG (bit 31), wait 25 us for PLL lock, unpark clock mux (bit 4 = 1).
 */
static int mt6855_scale_freq_locked(unsigned int target_khz, u8 posdiv)
{
	u32 pcw = mt6855_calc_pcw(target_khz, posdiv);
	u32 con1 = (pcw & 0x3fffffU) | (((u32)posdiv & 0x7U) << 24) | MFGPLL_PCW_CHG;
	u32 val, rb_con1;
	unsigned int rb_khz;

	/* Park GPU clock onto 26 MHz ref */
	val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
	writel(val & ~BIT(4), g_mfg.rpc + MFG_RPC_PWR_CON);

	/* Reprogram MFGPLL PCW + POSDIV with CHG strobe */
	writel(con1, g_mfg.pll + MFGPLL_CON1);
	udelay(25);

	/* Unpark GPU clock back onto MFGPLL */
	val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
	writel(val | BIT(4), g_mfg.rpc + MFG_RPC_PWR_CON);

	rb_con1 = readl(g_mfg.pll + MFGPLL_CON1);
	rb_khz = mt6855_decode_mfgpll_khz(rb_con1);
	g_mfg.cur_freq_khz = rb_khz;

	if (rb_khz != target_khz)
		pr_warn("mt6855-mfg-pwr: MFGPLL readback %u kHz != target %u kHz (CON1=0x%08x)\n",
			rb_khz, target_khz, rb_con1);

	return 0;
}

static int mt6855_aoc_control_locked(bool on)
{
	u32 val;
	int ret;

	val = readl(g_mfg.sleep + SLEEP_AOC_REQ);
	if (!(val & BIT(0))) {
		writel(val | BIT(0), g_mfg.sleep + SLEEP_AOC_REQ);
		ret = readl_poll_timeout(g_mfg.sleep + SLEEP_AOC_REQ, val,
					 val & BIT(0), 10, 50000);
		if (ret) {
			pr_err("mt6855-mfg-pwr: SPM_SEMA_M4 acquire timeout (0x%08x)\n", val);
			return ret;
		}
	}

	if (on) {
		/* Clear AOC ISO (bit 9) then AOC LATCH (bit 10) */
		writel(readl(g_mfg.sleep + SLEEP_PWR_STA_MFG) & ~BIT(9),
		       g_mfg.sleep + SLEEP_PWR_STA_MFG);
		writel(readl(g_mfg.sleep + SLEEP_PWR_STA_MFG) & ~BIT(10),
		       g_mfg.sleep + SLEEP_PWR_STA_MFG);
	} else {
		/* Set AOC LATCH (bit 10) then AOC ISO (bit 9) */
		writel(readl(g_mfg.sleep + SLEEP_PWR_STA_MFG) | BIT(10),
		       g_mfg.sleep + SLEEP_PWR_STA_MFG);
		writel(readl(g_mfg.sleep + SLEEP_PWR_STA_MFG) | BIT(9),
		       g_mfg.sleep + SLEEP_PWR_STA_MFG);
	}

	/* Release SPM_SEMA_M4 (write 1 to toggle bit 0 back to 0) */
	val = readl(g_mfg.sleep + SLEEP_AOC_REQ);
	if (val & BIT(0)) {
		writel(val | BIT(0), g_mfg.sleep + SLEEP_AOC_REQ);
		ret = readl_poll_timeout(g_mfg.sleep + SLEEP_AOC_REQ, val,
					 !(val & BIT(0)), 10, 50000);
		if (ret)
			pr_warn("mt6855-mfg-pwr: SPM_SEMA_M4 release timeout (0x%08x)\n", val);
	}

	return 0;
}

static int mt6855_mtcmos_on(void __iomem *sleep, u32 offs, const char *name)
{
	u32 val;
	int ret;

	val = readl(sleep + offs);

	val |= PWR_ON_BIT;
	writel(val, sleep + offs);
	val |= PWR_ON_2ND_BIT;
	writel(val, sleep + offs);

	ret = readl_poll_timeout(sleep + offs, val,
				 (val & PWR_ACK_MASK) == PWR_ACK_MASK,
				 10, 50000);
	if (ret) {
		pr_err("mt6855-mfg-pwr: %s PWR_ACK on timeout (val=0x%08x)\n", name, val);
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
		pr_err("mt6855-mfg-pwr: %s SRAM_PDN_ACK on timeout (val=0x%08x)\n", name, val);
		return ret;
	}

	return 0;
}

static int mt6855_mtcmos_off(void __iomem *sleep, u32 offs, const char *name)
{
	u32 val;
	int ret;

	val = readl(sleep + offs);
	if (!(val & PWR_ACK_MASK))
		return 0;

	val |= PWR_SRAM_PDN_BIT;
	writel(val, sleep + offs);
	ret = readl_poll_timeout(sleep + offs, val,
				 (val & PWR_SRAM_PDN_ACK_BIT),
				 10, 50000);
	if (ret) {
		pr_err("mt6855-mfg-pwr: %s SRAM_PDN_ACK off timeout (val=0x%08x)\n", name, val);
		return ret;
	}

	val |= PWR_ISO_BIT;
	writel(val, sleep + offs);
	val |= PWR_CLK_DIS_BIT;
	writel(val, sleep + offs);
	val &= ~PWR_RST_B_BIT;
	writel(val, sleep + offs);

	val &= ~PWR_ON_BIT;
	writel(val, sleep + offs);
	val &= ~PWR_ON_2ND_BIT;
	writel(val, sleep + offs);

	ret = readl_poll_timeout(sleep + offs, val,
				 !(val & PWR_ACK_MASK),
				 10, 50000);
	if (ret) {
		pr_err("mt6855-mfg-pwr: %s PWR_ACK off timeout (val=0x%08x)\n", name, val);
		return ret;
	}

	return 0;
}

static int mt6855_mfg_power_on_locked(bool verbose)
{
	const struct mt6855_gpu_opp *opp = &mt6855_gpu_opp_table[g_mfg.cur_opp];
	struct arm_smccc_res smc_res = {};
	u8 buck_en = 0, vosel = 0, vsram_reg = 0;
	u32 val;
	int ret;

	if (g_mfg.hw_powered)
		return 0;

	if (g_mfg.gpueb_alive) {
		u32 tx[8] = { GPUFREQ_IPI_CMD_POWER_CONTROL, 0, 1 };
		u32 rx[8] = {};

		ret = mt6855_gpueb_ipi_locked(tx, rx);
		if (!ret && (int)rx[2] >= 0) {
			u32 tx_opp[8] = { GPUFREQ_IPI_CMD_COMMIT, GPUFREQ_TARGET_GPU, (u32)g_mfg.cur_opp };
			u32 rx_opp[8] = {};

			mt6855_gpueb_ipi_locked(tx_opp, rx_opp);
			mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
			mt6855_spmi_read8(g_mfg.pmif, MT6369_SID, MT6369_RG_VSRAM_CORE_VOSEL, &vsram_reg);
			g_mfg.cur_vgpu_10uv = vosel * VGPU_STEP_10UV;
			g_mfg.cur_vsram_10uv = MT6369_VSRAM_MIN_10UV +
					       (vsram_reg & MT6369_VSRAM_MASK) * MT6369_VSRAM_STEP_10UV;
			g_mfg.cur_freq_khz = mt6855_decode_mfgpll_khz(readl(g_mfg.pll + MFGPLL_CON1));
			g_mfg.hw_powered = true;
			g_mfg.power_on_count++;
			if (verbose)
				pr_info("mt6855-mfg-pwr: GPUEB powered ON (ret=%d, OPP %d: %u kHz, VGPU=%u.%02u mV, VSRAM=%u.%02u mV)\n",
					(int)rx[2], g_mfg.cur_opp, g_mfg.cur_freq_khz,
					g_mfg.cur_vgpu_10uv / 100, g_mfg.cur_vgpu_10uv % 100,
					g_mfg.cur_vsram_10uv / 100, g_mfg.cur_vsram_10uv % 100);
			return 0;
		}
		pr_warn("mt6855-mfg-pwr: GPUEB POWER_ON failed (ret=%d rx2=%d), falling back to AP\n",
			ret, (int)rx[2]);
		g_mfg.gpueb_alive = false;
	}

	/* Step 1: AOC ISO/LATCH clear */
	if (step_limit >= 1) {
		ret = mt6855_aoc_control_locked(true);
		if (ret)
			return ret;
	}

	/* Step 0: Read current PMIC voltages, set VSRAM/VGPU for cur_opp, enable VBUCK5 */
	ret = mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_BUCK0_EN, &buck_en);
	if (!ret)
		ret = mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
	if (!ret)
		ret = mt6855_spmi_read8(g_mfg.pmif, MT6369_SID, MT6369_RG_VSRAM_CORE_VOSEL, &vsram_reg);
	if (ret) {
		pr_err("mt6855-mfg-pwr: SPMI read failed: %d\n", ret);
		return ret;
	}

	g_mfg.cur_vgpu_10uv = vosel * VGPU_STEP_10UV;
	g_mfg.cur_vsram_10uv = MT6369_VSRAM_MIN_10UV +
			       (vsram_reg & MT6369_VSRAM_MASK) * MT6369_VSRAM_STEP_10UV;
	if (!g_mfg.vsram_floor_10uv)
		g_mfg.vsram_floor_10uv = max(g_mfg.cur_vsram_10uv, VSRAM_THRESHOLD_10UV);

	if (verbose)
		pr_info("mt6855-mfg-pwr: PMIC before: BUCK0_EN=0x%02x VBUCK5=0x%02x (%u.%02u mV) VSRAM_CORE=0x%02x (%u.%02u mV)\n",
			buck_en, vosel, g_mfg.cur_vgpu_10uv / 100, g_mfg.cur_vgpu_10uv % 100,
			vsram_reg, g_mfg.cur_vsram_10uv / 100, g_mfg.cur_vsram_10uv % 100);

	ret = mt6855_scale_volt_locked(opp->vgpu_10uv, opp->vsram_10uv);
	if (ret) {
		pr_err("mt6855-mfg-pwr: voltage setup failed: %d\n", ret);
		return ret;
	}

	if (!(buck_en & MT6363_VBUCK5_EN_BIT)) {
		ret = mt6855_spmi_write8(g_mfg.pmif, MT6363_SID,
					 MT6363_RG_BUCK0_EN_SET,
					 MT6363_VBUCK5_EN_BIT);
		if (ret) {
			pr_err("mt6855-mfg-pwr: VBUCK5 enable failed: %d\n", ret);
			return ret;
		}
		usleep_range(500, 1000);
	}

	/* Step 2: MTCMOS MFG1 + INFRACFG_AO bus-protection clear */
	if (step_limit >= 2) {
		ret = mt6855_mtcmos_on(g_mfg.sleep, SLEEP_MFG1_PWR_CON, "MFG1");
		if (ret)
			return ret;

		writel(BIT(3), g_mfg.infra + INFRA_MD0_CLR);
		writel(BIT(2), g_mfg.infra + INFRA_MD0_CLR);
		writel(EMISYS0_MFG1_MASK, g_mfg.infra + INFRA_EMISYS0_CLR);
		writel(BIT(1), g_mfg.infra + INFRA_MD0_CLR);
		writel(BIT(0), g_mfg.infra + INFRA_MD0_CLR);
		udelay(10);
	}

	/* Step 3: MTCMOS MFG2 if in cold reset */
	if (step_limit >= 3) {
		val = readl(g_mfg.sleep + SLEEP_MFG2_PWR_CON);
		if (val & PWR_ISO_BIT) {
			ret = mt6855_mtcmos_on(g_mfg.sleep, SLEEP_MFG2_PWR_CON, "MFG2");
			if (ret)
				return ret;
		}
	}

	/* Step 4: MFG_RPC sleep-protect clear & clock mux setup */
	if (step_limit >= 4) {
		writel(GENMASK(19, 16), g_mfg.rpc + MFG_RPC_SLP_PROT_EN_CLR);
		udelay(10);
		writel(GENMASK(3, 0), g_mfg.rpc + MFG_RPC_SLP_PROT_EN_CLR);
		udelay(10);

		val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
		val |= BIT(5);
		writel(val, g_mfg.rpc + MFG_RPC_PWR_CON);
		val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
		val &= ~(BIT(4) | BIT(0));
		writel(val, g_mfg.rpc + MFG_RPC_PWR_CON);
	}

	/* Step 5: Enable MFGPLL at cur_opp frequency + ungate BG3D clock gate */
	if (step_limit >= 5) {
		u32 pcw = mt6855_calc_pcw(opp->freq_khz, opp->posdiv);
		u32 con1 = (pcw & 0x3fffffU) | (((u32)opp->posdiv & 0x7U) << 24) | MFGPLL_PCW_CHG;

		writel(readl(g_mfg.pll + MFGPLL_PWR_CON) | BIT(0), g_mfg.pll + MFGPLL_PWR_CON);
		udelay(2);
		writel(readl(g_mfg.pll + MFGPLL_PWR_CON) & ~BIT(1), g_mfg.pll + MFGPLL_PWR_CON);
		udelay(2);
		writel(con1, g_mfg.pll + MFGPLL_CON1);
		writel(readl(g_mfg.pll + MFGPLL_CON0) | BIT(0), g_mfg.pll + MFGPLL_CON0);
		udelay(30);

		/* Switch MFG clock mux onto locked MFGPLL */
		val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
		writel(val | BIT(4), g_mfg.rpc + MFG_RPC_PWR_CON);

		g_mfg.cur_freq_khz = mt6855_decode_mfgpll_khz(readl(g_mfg.pll + MFGPLL_CON1));

		/* Ungate BG3D clock gate */
		writel(BIT(0), g_mfg.top + MFG_CG_CLR);
	}

	/* Step 6: HWAPM core-switch sequence (MFG_TOP_CONFIG 0xc00..0xc34) */
	if (step_limit >= 6) {
		writel(0x01a80000, g_mfg.top + 0xc10);
		writel(0x00080010, g_mfg.top + 0xc14);
		writel(0x00100008, g_mfg.top + 0xc18);
		writel(0x00b800c8, g_mfg.top + 0xc1c);
		writel(0x00b000c0, g_mfg.top + 0xc20);
		writel(0x00c000c8, g_mfg.top + 0xc24);
		writel(0x00b000b8, g_mfg.top + 0xc28);
		writel(0x00d000d0, g_mfg.top + 0xc2c);
		writel(0x00d000d0, g_mfg.top + 0xc30);
		writel(0x00d00000, g_mfg.top + 0xc34);
		writel(0x9004001b, g_mfg.top + 0xc00);
		writel(0x8004001b, g_mfg.top + 0xc00);
	}

	/* Step 7: HW DCM + AXI QoS transaction config */
	if (step_limit >= 7) {
		val = readl(g_mfg.top + 0x10) | 0x803f;
		writel(val, g_mfg.top + 0x10);
		val = readl(g_mfg.top + 0x20) | 0x02800000;
		writel(val, g_mfg.top + 0x20);
		val = (readl(g_mfg.top + 0xb0) & 0xffdf9aff) | 0x6000;
		writel(val, g_mfg.top + 0xb0);

		writel(0x1818f783, g_mfg.top + 0x8a0);
		writel(0x1818f783, g_mfg.top + 0x8b0);
		writel(0x00000000, g_mfg.top + 0x700);
		writel(0xa0000020, g_mfg.top + 0x704);
		writel(0xa0000020, g_mfg.top + 0x708);
		writel(0x00400400, g_mfg.top + 0x70c);
		writel(0x00000000, g_mfg.top + 0x710);
		writel(0x00000000, g_mfg.top + 0x714);
		writel(0x00000000, g_mfg.top + 0x718);
		writel(0x00000000, g_mfg.top + 0x71c);
		writel(0x00000000, g_mfg.top + 0x720);
		writel(0x00000000, g_mfg.top + 0x724);
	}

	/* Step 8: TF-A RGX bus security SMC */
	if (step_limit >= 8)
		arm_smccc_smc(MTK_SIP_KERNEL_GPUEB_CONTROL, 1, 0, 0, 0, 0, 0, 0, &smc_res);

	g_mfg.hw_powered = true;
	g_mfg.power_on_count++;

	if (verbose)
		pr_info("mt6855-mfg-pwr: powered ON (OPP %d: %u kHz, VGPU=%u.%02u mV, VSRAM=%u.%02u mV, SMC a0=0x%lx)\n",
			g_mfg.cur_opp, g_mfg.cur_freq_khz,
			g_mfg.cur_vgpu_10uv / 100, g_mfg.cur_vgpu_10uv % 100,
			g_mfg.cur_vsram_10uv / 100, g_mfg.cur_vsram_10uv % 100,
			smc_res.a0);

	return 0;
}

static int mt6855_mfg_power_off_locked(bool verbose)
{
	u32 val;
	int ret;

	if (!g_mfg.hw_powered)
		return 0;

	if (g_mfg.gpueb_alive) {
		u32 tx[8] = { GPUFREQ_IPI_CMD_POWER_CONTROL, 0, 0 };
		u32 rx[8] = {};

		ret = mt6855_gpueb_ipi_locked(tx, rx);
		if (!ret && (int)rx[2] >= 0) {
			g_mfg.hw_powered = false;
			g_mfg.power_off_count++;
			if (verbose)
				pr_info("mt6855-mfg-pwr: GPUEB powered OFF (ret=%d, MFG1=0x%08x MFG2=0x%08x)\n",
					(int)rx[2],
					readl(g_mfg.sleep + SLEEP_MFG1_PWR_CON),
					readl(g_mfg.sleep + SLEEP_MFG2_PWR_CON));
			return 0;
		}
		pr_warn("mt6855-mfg-pwr: GPUEB POWER_OFF failed (ret=%d rx2=%d), falling back to AP\n",
			ret, (int)rx[2]);
		g_mfg.gpueb_alive = false;
	}

	/* 1. Park MFG clock mux off MFGPLL and clear RPC power request bits */
	val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
	writel(val & ~BIT(4), g_mfg.rpc + MFG_RPC_PWR_CON);
	val = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
	writel(val & ~BIT(5), g_mfg.rpc + MFG_RPC_PWR_CON);

	/* 2. Gate BG3D clock and power down MFGPLL */
	writel(BIT(0), g_mfg.top + MFG_CG_SET);
	writel(readl(g_mfg.pll + MFGPLL_CON0) & ~BIT(0), g_mfg.pll + MFGPLL_CON0);
	udelay(2);
	writel(readl(g_mfg.pll + MFGPLL_PWR_CON) | BIT(1), g_mfg.pll + MFGPLL_PWR_CON);
	udelay(2);
	writel(readl(g_mfg.pll + MFGPLL_PWR_CON) & ~BIT(0), g_mfg.pll + MFGPLL_PWR_CON);

	/* 3. Enable MFG_RPC AXI sleep protection */
	writel(GENMASK(3, 0), g_mfg.rpc + MFG_RPC_SLP_PROT_EN_SET);
	udelay(10);
	writel(GENMASK(19, 16), g_mfg.rpc + MFG_RPC_SLP_PROT_EN_SET);
	udelay(10);

	/* 4. Enable INFRACFG_AO bus protection (forward order) */
	writel(BIT(0), g_mfg.infra + INFRA_MD0_SET);
	readl_poll_timeout(g_mfg.infra + INFRA_MD0_STA, val, val & BIT(0), 10, 10000);
	writel(BIT(1), g_mfg.infra + INFRA_MD0_SET);
	readl_poll_timeout(g_mfg.infra + INFRA_MD0_STA, val, val & BIT(1), 10, 10000);
	writel(EMISYS0_MFG1_MASK, g_mfg.infra + INFRA_EMISYS0_SET);
	readl_poll_timeout(g_mfg.infra + INFRA_EMISYS0_STA, val,
			   (val & EMISYS0_MFG1_MASK) == EMISYS0_MFG1_MASK, 10, 10000);
	writel(BIT(2), g_mfg.infra + INFRA_MD0_SET);
	readl_poll_timeout(g_mfg.infra + INFRA_MD0_STA, val, val & BIT(2), 10, 10000);
	writel(BIT(3), g_mfg.infra + INFRA_MD0_SET);
	readl_poll_timeout(g_mfg.infra + INFRA_MD0_STA, val, val & BIT(3), 10, 10000);

	/* 5. Power off MFG2 (if not already gated by HWAPM) and MFG1 MTCMOS */
	mt6855_mtcmos_off(g_mfg.sleep, SLEEP_MFG2_PWR_CON, "MFG2");
	ret = mt6855_mtcmos_off(g_mfg.sleep, SLEEP_MFG1_PWR_CON, "MFG1");
	if (ret)
		pr_warn("mt6855-mfg-pwr: MFG1 power-off returned %d\n", ret);

	/* 6. Disable MT6363 VBUCK5 */
	ret = mt6855_spmi_write8(g_mfg.pmif, MT6363_SID,
				 MT6363_RG_BUCK0_EN_CLR,
				 MT6363_VBUCK5_EN_BIT);
	if (ret)
		pr_warn("mt6855-mfg-pwr: VBUCK5 disable failed: %d\n", ret);

	/* 7. AOC LATCH/ISO set */
	mt6855_aoc_control_locked(false);

	g_mfg.hw_powered = false;
	g_mfg.power_off_count++;

	if (verbose)
		pr_info("mt6855-mfg-pwr: powered OFF (MFG1=0x%08x MFG2=0x%08x f30=0x%08x)\n",
			readl(g_mfg.sleep + SLEEP_MFG1_PWR_CON),
			readl(g_mfg.sleep + SLEEP_MFG2_PWR_CON),
			readl(g_mfg.sleep + SLEEP_PWR_STA_MFG));

	return 0;
}

int mt6855_mfg_power_control(bool on)
{
	int ret = 0;

	mutex_lock(&g_mfg.lock);
	if (on) {
		g_mfg.power_count++;
		if (!g_mfg.hw_powered)
			ret = mt6855_mfg_power_on_locked(false);
	} else {
		if (g_mfg.power_count > 0)
			g_mfg.power_count--;
		if (g_mfg.power_count == 0 && g_mfg.hw_powered)
			ret = mt6855_mfg_power_off_locked(false);
	}
	mutex_unlock(&g_mfg.lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6855_mfg_power_control);

int mt6855_mfg_set_opp(int oppidx)
{
	const struct mt6855_gpu_opp *opp;
	unsigned int old_freq;
	int ret = 0;

	if (oppidx < 0 || oppidx >= (int)MT6855_GPU_OPP_NUM)
		return -EINVAL;

	mutex_lock(&g_mfg.lock);
	if (oppidx < g_mfg.thermal_min_opp)
		oppidx = g_mfg.thermal_min_opp;
	opp = &mt6855_gpu_opp_table[oppidx];

	if (!g_mfg.hw_powered) {
		/* Record desired OPP; it will be applied on next power-on */
		g_mfg.cur_opp = oppidx;
		g_mfg.cur_freq_khz = opp->freq_khz;
		mutex_unlock(&g_mfg.lock);
		return 0;
	}

	if (oppidx == g_mfg.cur_opp && g_mfg.cur_freq_khz == opp->freq_khz) {
		mutex_unlock(&g_mfg.lock);
		return 0;
	}

	if (g_mfg.gpueb_alive) {
		u32 tx[8] = { GPUFREQ_IPI_CMD_COMMIT, GPUFREQ_TARGET_GPU, (u32)oppidx };
		u32 rx[8] = {};
		u8 vosel = 0, vsram_reg = 0;

		ret = mt6855_gpueb_ipi_locked(tx, rx);
		if (!ret && (int)rx[2] == 0) {
			mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
			mt6855_spmi_read8(g_mfg.pmif, MT6369_SID, MT6369_RG_VSRAM_CORE_VOSEL, &vsram_reg);
			g_mfg.cur_vgpu_10uv = vosel * VGPU_STEP_10UV;
			g_mfg.cur_vsram_10uv = MT6369_VSRAM_MIN_10UV +
					       (vsram_reg & MT6369_VSRAM_MASK) * MT6369_VSRAM_STEP_10UV;
			g_mfg.cur_freq_khz = mt6855_decode_mfgpll_khz(readl(g_mfg.pll + MFGPLL_CON1));
			g_mfg.cur_opp = oppidx;
			g_mfg.dvfs_count++;
			mutex_unlock(&g_mfg.lock);
			return 0;
		}
		pr_warn("mt6855-mfg-pwr: GPUEB COMMIT(%d) failed (ret=%d rx2=%d)\n",
			oppidx, ret, (int)rx[2]);
		mutex_unlock(&g_mfg.lock);
		return ret ? ret : -EIO;
	}

	old_freq = g_mfg.cur_freq_khz;

	if (opp->freq_khz > old_freq) {
		/* Scaling UP: voltage first, then frequency */
		ret = mt6855_scale_volt_locked(opp->vgpu_10uv, opp->vsram_10uv);
		if (!ret)
			ret = mt6855_scale_freq_locked(opp->freq_khz, opp->posdiv);
	} else {
		/* Scaling DOWN: frequency first, then voltage */
		ret = mt6855_scale_freq_locked(opp->freq_khz, opp->posdiv);
		if (!ret)
			ret = mt6855_scale_volt_locked(opp->vgpu_10uv, opp->vsram_10uv);
	}

	if (!ret) {
		g_mfg.cur_opp = oppidx;
		g_mfg.dvfs_count++;
	}

	mutex_unlock(&g_mfg.lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6855_mfg_set_opp);

int mt6855_mfg_get_cur_opp(void)
{
	return READ_ONCE(g_mfg.cur_opp);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_cur_opp);

int mt6855_mfg_get_opp_count(void)
{
	return (int)MT6855_GPU_OPP_NUM;
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_opp_count);

int mt6855_mfg_get_thermal_min_opp(void)
{
	return READ_ONCE(g_mfg.thermal_min_opp);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_thermal_min_opp);

unsigned int mt6855_mfg_get_cur_freq_khz(void)
{
	return READ_ONCE(g_mfg.cur_freq_khz);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_cur_freq_khz);

unsigned int mt6855_mfg_get_opp_freq_khz(int oppidx)
{
	if (oppidx < 0 || oppidx >= (int)MT6855_GPU_OPP_NUM)
		return 0;
	return mt6855_gpu_opp_table[oppidx].freq_khz;
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_opp_freq_khz);

unsigned int mt6855_mfg_get_cur_volt_10uv(void)
{
	return READ_ONCE(g_mfg.cur_vgpu_10uv);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_cur_volt_10uv);

unsigned int mt6855_mfg_get_cur_vsram_10uv(void)
{
	return READ_ONCE(g_mfg.cur_vsram_10uv);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_cur_vsram_10uv);

bool mt6855_mfg_is_powered(void)
{
	return READ_ONCE(g_mfg.hw_powered);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_is_powered);

enum mt6855_gpu_governor mt6855_mfg_get_governor(void)
{
	return READ_ONCE(g_mfg.governor);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_get_governor);

void mt6855_mfg_register_dvfs_cb(mt6855_mfg_dvfs_cb_t cb)
{
	mutex_lock(&g_mfg.lock);
	g_mfg.dvfs_cb = cb;
	mutex_unlock(&g_mfg.lock);
}
EXPORT_SYMBOL_GPL(mt6855_mfg_register_dvfs_cb);

/* --- Thermal cooling device (clamps max GPU frequency on LVTS trips) --- */

#if IS_REACHABLE(CONFIG_THERMAL)
static int mt6855_mfg_cdev_get_max_state(struct thermal_cooling_device *cdev,
					 unsigned long *state)
{
	*state = MT6855_GPU_COOL_MAX_STATE;
	return 0;
}

static int mt6855_mfg_cdev_get_cur_state(struct thermal_cooling_device *cdev,
					 unsigned long *state)
{
	*state = READ_ONCE(g_mfg.thermal_state);
	return 0;
}

static int mt6855_mfg_cdev_set_cur_state(struct thermal_cooling_device *cdev,
					 unsigned long state)
{
	mt6855_mfg_dvfs_cb_t cb = NULL;
	unsigned long old_state;
	bool need_clamp = false;
	int min_opp;

	if (state > MT6855_GPU_COOL_MAX_STATE)
		return -EINVAL;

	min_opp = mt6855_gpu_cool_opps[state];

	mutex_lock(&g_mfg.lock);
	old_state = g_mfg.thermal_state;
	g_mfg.thermal_state = state;
	g_mfg.thermal_min_opp = min_opp;

	if (old_state != state) {
		g_mfg.thermal_clamp_count++;
		pr_info("mt6855-mfg-pwr: thermal cooling state %lu -> %lu (max %u kHz, OPP >= %d)\n",
			old_state, state, mt6855_gpu_opp_table[min_opp].freq_khz, min_opp);
	}

	if (g_mfg.cur_opp < min_opp) {
		if (g_mfg.hw_powered) {
			cb = g_mfg.dvfs_cb;
			need_clamp = true;
		} else {
			g_mfg.cur_opp = min_opp;
			g_mfg.cur_freq_khz = mt6855_gpu_opp_table[min_opp].freq_khz;
		}
	}
	mutex_unlock(&g_mfg.lock);

	if (need_clamp) {
		int ret = cb ? cb(min_opp) : mt6855_mfg_set_opp(min_opp);

		if (ret)
			pr_warn("mt6855-mfg-pwr: thermal clamp to OPP %d (%u kHz) returned %d\n",
				min_opp, mt6855_gpu_opp_table[min_opp].freq_khz, ret);
	}

	return 0;
}

static const struct thermal_cooling_device_ops mt6855_mfg_cdev_ops = {
	.get_max_state = mt6855_mfg_cdev_get_max_state,
	.get_cur_state = mt6855_mfg_cdev_get_cur_state,
	.set_cur_state = mt6855_mfg_cdev_set_cur_state,
};

static void mt6855_mfg_register_cdev(void)
{
	struct device_node *gpu_np;

	gpu_np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-gpu");
	if (gpu_np) {
		g_mfg.cdev = thermal_of_cooling_device_register(
			gpu_np, 0, "mt6855-gpu", &g_mfg, &mt6855_mfg_cdev_ops);
		of_node_put(gpu_np);
	} else {
		g_mfg.cdev = thermal_cooling_device_register(
			"mt6855-gpu", &g_mfg, &mt6855_mfg_cdev_ops);
	}

	if (IS_ERR(g_mfg.cdev)) {
		pr_warn("mt6855-mfg-pwr: thermal cooling device register failed: %ld\n",
			PTR_ERR(g_mfg.cdev));
		g_mfg.cdev = NULL;
	} else {
		pr_info("mt6855-mfg-pwr: registered thermal cooling device 'mt6855-gpu' (states 0..%zu: 950/720/480/390 MHz)\n",
			MT6855_GPU_COOL_MAX_STATE);
	}
}

static void mt6855_mfg_unregister_cdev(void)
{
	if (g_mfg.cdev) {
		thermal_cooling_device_unregister(g_mfg.cdev);
		g_mfg.cdev = NULL;
	}
}
#else
static inline void mt6855_mfg_register_cdev(void) {}
static inline void mt6855_mfg_unregister_cdev(void) {}
#endif

/* --- sysfs interface (/sys/kernel/mt6855_gpu/) --- */

static ssize_t opp_table_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	ssize_t len = 0;
	int i;

	for (i = 0; i < (int)MT6855_GPU_OPP_NUM; i++) {
		const struct mt6855_gpu_opp *o = &mt6855_gpu_opp_table[i];

		len += sysfs_emit_at(buf, len, "%2d: %6u kHz  vgpu=%u.%02u mV  vsram=%u.%02u mV%s\n",
				     i, o->freq_khz,
				     o->vgpu_10uv / 100, o->vgpu_10uv % 100,
				     o->vsram_10uv / 100, o->vsram_10uv % 100,
				     (i == g_mfg.cur_opp) ? " *" : "");
	}
	return len;
}

static ssize_t cur_opp_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", mt6855_mfg_get_cur_opp());
}

static ssize_t cur_freq_khz_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", mt6855_mfg_get_cur_freq_khz());
}

static ssize_t cur_vgpu_uv_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", mt6855_mfg_get_cur_volt_10uv() * 10U);
}

static ssize_t cur_vsram_uv_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%u\n", mt6855_mfg_get_cur_vsram_10uv() * 10U);
}

static ssize_t target_opp_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n",
			  g_mfg.governor == MT6855_GPU_GOV_USERSPACE ? g_mfg.cur_opp : -1);
}

static ssize_t target_opp_store(struct kobject *kobj, struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	mt6855_mfg_dvfs_cb_t cb;
	int val, ret;

	ret = kstrtoint(buf, 0, &val);
	if (ret)
		return ret;

	if (val == -1) {
		mutex_lock(&g_mfg.lock);
		g_mfg.governor = MT6855_GPU_GOV_ONDEMAND;
		mutex_unlock(&g_mfg.lock);
		return count;
	}

	if (val < 0 || val >= (int)MT6855_GPU_OPP_NUM)
		return -EINVAL;

	mutex_lock(&g_mfg.lock);
	g_mfg.governor = MT6855_GPU_GOV_USERSPACE;
	cb = g_mfg.dvfs_cb;
	mutex_unlock(&g_mfg.lock);

	if (cb)
		ret = cb(val);
	else
		ret = mt6855_mfg_set_opp(val);

	return ret ? ret : count;
}

static ssize_t governor_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n",
			  g_mfg.governor == MT6855_GPU_GOV_ONDEMAND ? "ondemand" : "userspace");
}

static ssize_t governor_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	mutex_lock(&g_mfg.lock);
	if (sysfs_streq(buf, "ondemand"))
		g_mfg.governor = MT6855_GPU_GOV_ONDEMAND;
	else if (sysfs_streq(buf, "userspace"))
		g_mfg.governor = MT6855_GPU_GOV_USERSPACE;
	else {
		mutex_unlock(&g_mfg.lock);
		return -EINVAL;
	}
	mutex_unlock(&g_mfg.lock);
	return count;
}

static ssize_t power_state_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	u8 buck_en = 0, vosel = 0, vsram_reg = 0;
	u32 mfg1, mfg2, f30, f3c, con1 = 0, rpc_con = 0, cg_sta = 0;
	unsigned int hw_khz = 0;
	ssize_t len;

	mutex_lock(&g_mfg.lock);
	mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_BUCK0_EN, &buck_en);
	mt6855_spmi_read8(g_mfg.pmif, MT6363_SID, MT6363_RG_VBUCK5_VOSEL, &vosel);
	mt6855_spmi_read8(g_mfg.pmif, MT6369_SID, MT6369_RG_VSRAM_CORE_VOSEL, &vsram_reg);
	mfg1 = readl(g_mfg.sleep + SLEEP_MFG1_PWR_CON);
	mfg2 = readl(g_mfg.sleep + SLEEP_MFG2_PWR_CON);
	f30 = readl(g_mfg.sleep + SLEEP_PWR_STA_MFG);
	f3c = readl(g_mfg.sleep + SLEEP_PWR_STA_MFG01);
	if (g_mfg.hw_powered) {
		con1 = readl(g_mfg.pll + MFGPLL_CON1);
		hw_khz = mt6855_decode_mfgpll_khz(con1);
		rpc_con = readl(g_mfg.rpc + MFG_RPC_PWR_CON);
		cg_sta = readl(g_mfg.top + MFG_CG_STA);
	}
	len = sysfs_emit(buf,
			 "gpueb_alive: %d\n"
			 "hw_powered: %d\n"
			 "power_count: %d\n"
			 "power_on_count: %lu\n"
			 "power_off_count: %lu\n"
			 "dvfs_count: %lu\n"
			 "thermal_state: %lu (min_opp=%d, max=%u kHz, changes=%lu)\n"
			 "governor: %s\n"
			 "cur_opp: %d (%u kHz, hw=%u kHz, CON1=0x%08x)\n"
			 "vbuck5: en=%d vosel=0x%02x (%u.%02u mV)\n"
			 "vsram_core: reg=0x%02x (%u.%02u mV)\n"
			 "mfg1_pwr_con: 0x%08x (%s)\n"
			 "mfg2_pwr_con: 0x%08x (%s)\n"
			 "sleep_f30: 0x%08x sleep_f3c: 0x%08x\n"
			 "mfg_rpc_con: 0x%08x mfg_cg_sta: 0x%08x\n",
			 g_mfg.gpueb_alive ? 1 : 0,
			 g_mfg.hw_powered ? 1 : 0,
			 g_mfg.power_count,
			 g_mfg.power_on_count,
			 g_mfg.power_off_count,
			 g_mfg.dvfs_count,
			 g_mfg.thermal_state, g_mfg.thermal_min_opp,
			 mt6855_gpu_opp_table[g_mfg.thermal_min_opp].freq_khz,
			 g_mfg.thermal_clamp_count,
			 g_mfg.governor == MT6855_GPU_GOV_ONDEMAND ? "ondemand" : "userspace",
			 g_mfg.cur_opp, g_mfg.cur_freq_khz, hw_khz, con1,
			 !!(buck_en & MT6363_VBUCK5_EN_BIT), vosel,
			 (vosel * VGPU_STEP_10UV) / 100, (vosel * VGPU_STEP_10UV) % 100,
			 vsram_reg,
			 (MT6369_VSRAM_MIN_10UV + (vsram_reg & MT6369_VSRAM_MASK) * MT6369_VSRAM_STEP_10UV) / 100,
			 (MT6369_VSRAM_MIN_10UV + (vsram_reg & MT6369_VSRAM_MASK) * MT6369_VSRAM_STEP_10UV) % 100,
			 mfg1, (mfg1 & PWR_ACK_MASK) == PWR_ACK_MASK ? "ON" : "OFF",
			 mfg2, (mfg2 & PWR_ACK_MASK) == PWR_ACK_MASK ? "ON" : "OFF (HWAPM/gated)",
			 f30, f3c, rpc_con, cg_sta);
	mutex_unlock(&g_mfg.lock);
	return len;
}

static ssize_t force_power_store(struct kobject *kobj, struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	bool on;
	int ret;

	ret = kstrtobool(buf, &on);
	if (ret)
		return ret;

	mutex_lock(&g_mfg.lock);
	if (on) {
		g_mfg.power_count = max(g_mfg.power_count, 1);
		ret = mt6855_mfg_power_on_locked(true);
	} else {
		g_mfg.power_count = 0;
		ret = mt6855_mfg_power_off_locked(true);
	}
	mutex_unlock(&g_mfg.lock);
	return ret ? ret : count;
}

static ssize_t thermal_state_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lu\n", READ_ONCE(g_mfg.thermal_state));
}

static ssize_t thermal_max_freq_khz_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	int min_opp = READ_ONCE(g_mfg.thermal_min_opp);

	return sysfs_emit(buf, "%u\n", mt6855_gpu_opp_table[min_opp].freq_khz);
}

static struct kobj_attribute attr_opp_table = __ATTR_RO(opp_table);
static struct kobj_attribute attr_cur_opp = __ATTR_RO(cur_opp);
static struct kobj_attribute attr_cur_freq_khz = __ATTR_RO(cur_freq_khz);
static struct kobj_attribute attr_cur_vgpu_uv = __ATTR_RO(cur_vgpu_uv);
static struct kobj_attribute attr_cur_vsram_uv = __ATTR_RO(cur_vsram_uv);
static struct kobj_attribute attr_target_opp = __ATTR_RW(target_opp);
static struct kobj_attribute attr_governor = __ATTR_RW(governor);
static struct kobj_attribute attr_power_state = __ATTR_RO(power_state);
static struct kobj_attribute attr_force_power = __ATTR_WO(force_power);
static struct kobj_attribute attr_thermal_state = __ATTR_RO(thermal_state);
static struct kobj_attribute attr_thermal_max_freq_khz = __ATTR_RO(thermal_max_freq_khz);

static struct attribute *mt6855_gpu_attrs[] = {
	&attr_opp_table.attr,
	&attr_cur_opp.attr,
	&attr_cur_freq_khz.attr,
	&attr_cur_vgpu_uv.attr,
	&attr_cur_vsram_uv.attr,
	&attr_target_opp.attr,
	&attr_governor.attr,
	&attr_power_state.attr,
	&attr_force_power.attr,
	&attr_thermal_state.attr,
	&attr_thermal_max_freq_khz.attr,
	NULL,
};

static const struct attribute_group mt6855_gpu_attr_group = {
	.attrs = mt6855_gpu_attrs,
};

static int __init mt6855_mfg_pwr_init(void)
{
	void __iomem *rgx = NULL;
	int ret = 0;

	if (init_opp < 0 || init_opp >= (int)MT6855_GPU_OPP_NUM)
		init_opp = MT6855_GPU_DEFAULT_OPP;

	g_mfg.pmif = ioremap(MT6855_PMIF_BASE, MT6855_PMIF_SIZE);
	g_mfg.sleep = ioremap(MT6855_SLEEP_BASE, MT6855_SLEEP_SIZE);
	g_mfg.infra = ioremap(MT6855_INFRACFG_AO_BASE, MT6855_INFRACFG_AO_SIZE);
	g_mfg.rpc = ioremap(MT6855_MFG_RPC_BASE, MT6855_MFG_RPC_SIZE);
	g_mfg.pll = ioremap(MT6855_MFG_PLL_BASE, MT6855_MFG_PLL_SIZE);
	g_mfg.top = ioremap(MT6855_MFG_TOP_BASE, MT6855_MFG_TOP_SIZE);
	g_mfg.eb_sram = ioremap(MT6855_GPUEB_MBOX_SRAM_BASE, MT6855_GPUEB_MBOX_SRAM_SIZE);
	g_mfg.eb_irq = ioremap(MT6855_GPUEB_MBOX_IRQ_BASE, MT6855_GPUEB_MBOX_IRQ_SIZE);
	if (!g_mfg.pmif || !g_mfg.sleep || !g_mfg.infra ||
	    !g_mfg.rpc || !g_mfg.pll || !g_mfg.top) {
		ret = -ENOMEM;
		goto err_unmap;
	}

	mutex_lock(&g_mfg.lock);
	g_mfg.cur_opp = init_opp;
	g_mfg.power_count = 0;
	mt6855_gpueb_probe_locked();
	ret = mt6855_mfg_power_on_locked(true);
	mutex_unlock(&g_mfg.lock);
	if (ret)
		goto err_unmap;

	/* Step 9: Read RGX CORE_ID__PBVNC (0x13000020) and CORE_ID (0x13000018) */
	if (step_limit >= 9 && do_rgx_read) {
		u64 pbvnc;
		u32 core_id;

		rgx = ioremap(MT6855_RGX_BASE, MT6855_RGX_SIZE);
		if (rgx) {
			core_id = readl(rgx + RGX_CR_CORE_ID);
			pbvnc = readq(rgx + RGX_CR_CORE_ID_PBVNC);
			pr_info("mt6855-mfg-pwr: step9 RGX CORE_ID=0x%08x PBVNC=0x%016llx (%u.%u.%u.%u)\n",
				core_id, pbvnc,
				(unsigned int)((pbvnc >> 48) & 0xffff),
				(unsigned int)((pbvnc >> 32) & 0xffff),
				(unsigned int)((pbvnc >> 16) & 0xffff),
				(unsigned int)(pbvnc & 0xffff));
			iounmap(rgx);
		}
	}

	g_mfg.kobj = kobject_create_and_add("mt6855_gpu", kernel_kobj);
	if (g_mfg.kobj) {
		ret = sysfs_create_group(g_mfg.kobj, &mt6855_gpu_attr_group);
		if (ret) {
			kobject_put(g_mfg.kobj);
			g_mfg.kobj = NULL;
			pr_warn("mt6855-mfg-pwr: sysfs group create failed: %d\n", ret);
		}
	}

	mt6855_mfg_register_cdev();

	return 0;

err_unmap:
	if (g_mfg.eb_irq)
		iounmap(g_mfg.eb_irq);
	if (g_mfg.eb_sram)
		iounmap(g_mfg.eb_sram);
	if (g_mfg.top)
		iounmap(g_mfg.top);
	if (g_mfg.pll)
		iounmap(g_mfg.pll);
	if (g_mfg.rpc)
		iounmap(g_mfg.rpc);
	if (g_mfg.infra)
		iounmap(g_mfg.infra);
	if (g_mfg.sleep)
		iounmap(g_mfg.sleep);
	if (g_mfg.pmif)
		iounmap(g_mfg.pmif);
	return ret;
}

static void __exit mt6855_mfg_pwr_exit(void)
{
	mt6855_mfg_unregister_cdev();
	if (g_mfg.kobj) {
		sysfs_remove_group(g_mfg.kobj, &mt6855_gpu_attr_group);
		kobject_put(g_mfg.kobj);
		g_mfg.kobj = NULL;
	}
	if (g_mfg.eb_irq)
		iounmap(g_mfg.eb_irq);
	if (g_mfg.eb_sram)
		iounmap(g_mfg.eb_sram);
	if (g_mfg.top)
		iounmap(g_mfg.top);
	if (g_mfg.pll)
		iounmap(g_mfg.pll);
	if (g_mfg.rpc)
		iounmap(g_mfg.rpc);
	if (g_mfg.infra)
		iounmap(g_mfg.infra);
	if (g_mfg.sleep)
		iounmap(g_mfg.sleep);
	if (g_mfg.pmif)
		iounmap(g_mfg.pmif);
	pr_info("mt6855-mfg-pwr: unloaded\n");
}

module_init(mt6855_mfg_pwr_init);
module_exit(mt6855_mfg_pwr_exit);

MODULE_DESCRIPTION("MediaTek MT6855 MFG/GPU power, runtime PM, and DVFS controller");
MODULE_LICENSE("GPL");
