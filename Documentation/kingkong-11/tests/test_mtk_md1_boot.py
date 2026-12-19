#!/usr/bin/env python3
"""Host unit tests for MT6855 MD1 boot / CCIF HS1 driver constants and tag parsing."""

import pathlib
import re
import shutil
import struct
import subprocess
import tempfile
import unittest

REPO = pathlib.Path(__file__).resolve().parents[3]
DRV = REPO / "drivers/soc/mediatek/mtk-md1-boot.c"


def parse_nc_smem_0d(buf: bytes):
    """Mirror parse_lk_smem_0d() tag walk over LK ccci_tag_mem buffer."""
    pos = 0
    for _ in range(64):
        if pos + 76 > len(buf):
            return None
        name = buf[pos : pos + 64].split(b"\x00", 1)[0].decode("ascii", errors="replace")
        doff, dsz, noff = struct.unpack_from("<III", buf, pos + 64)
        if doff + dsz > len(buf) or noff > len(buf):
            return None
        if name == "nc_smem_layout":
            for off in range(doff, doff + (dsz // 40) * 40, 40):
                _ap_phy, _ap_vir, uid, _ap_off, size, _flags, valid, md_off = struct.unpack_from(
                    "<QQIIIIII", buf, off
                )
                if uid == 0x0D and valid:
                    return (0x40000000 + md_off, size)
            return None
        if noff <= pos:
            return None
        pos = noff
    return None


def is_hs1_header(words):
    """Mirror is_hs1_header(): data[1] == 0 and reserved == 0x5555ffff."""
    return len(words) >= 4 and words[1] == 0 and words[3] == 0x5555FFFF


class TestMtkMd1Boot(unittest.TestCase):
    def test_kconfig_and_driver_constants(self):
        src = DRV.read_text()
        self.assertIn("0xc2000505U", src)
        self.assertIn("0x7274626eU", src)
        self.assertIn("0x5555ffffU", src)
        self.assertIn("0x54430007U", src)
        self.assertIn("0x5443000cU", src)
        self.assertIn("0x5443000fU", src)
        self.assertIn("0x54430012U", src)
        self.assertIn("0x53310000U", src)
        self.assertIn("0x533100ffU", src)
        self.assertIn("0x0b160001U", src)
        self.assertIn("BIT(26)", src)
        self.assertIn("0xc64", src)
        self.assertIn("0xc68", src)
        self.assertIn("(BIT(16) | BIT(17))", src)
        self.assertIn("0x020", src)
        self.assertIn("0x024", src)

    def test_allow_md1_release_guard_and_kconfig_default_n(self):
        src = DRV.read_text()
        kcfg = (REPO / "drivers/soc/mediatek/Kconfig").read_text()
        self.assertIn("config MTK_MD1_BOOT", kcfg)
        kcfg_block = kcfg.split("config MTK_MD1_BOOT", 1)[1].split("endmenu", 1)[0]
        self.assertIn("\tdefault n\n", kcfg_block)

        self.assertIn("static bool allow_md1_release;", src)
        self.assertIn("module_param(allow_md1_release, bool, 0444);", src)
        probe_body = src.split("mtk_md1_boot_probe(struct platform_device *pdev)", 1)[1]
        guard_pos = probe_body.find("if (!allow_md1_release)")
        self.assertGreater(guard_pos, -1)
        self.assertIn("return -EPERM;", probe_body[guard_pos : guard_pos + 300])
        ordered_ops = (
            "devm_kzalloc",
            "parse_lk_layout",
            "of_iomap",
            "check_md_regulators",
            "unmask_ccif_clocks",
            "request_irq",
            "reset_ccif_and_write_nbrt",
            "md_start_platform_and_power_off",
            "mtk_md1_init_ccism_and_dbg_smem",
            "ensure_md1_power_and_clocks",
            "release_md1_and_verify_hs1",
        )
        prev = guard_pos
        for op in ordered_ops:
            pos = probe_body.find(op)
            self.assertGreater(pos, guard_pos, f"{op} must follow guard")
            self.assertGreater(pos, prev, f"{op} out of release sequence order")
            prev = pos

        for fn in (
            "mtk_md1_init_ccism_and_dbg_smem",
            "mtk_md1_ccif_wait_hs1",
            "mtk_md1_ccif_send_hs2",
            "mtk_md1_ccif_send_q",
            "mtk_md1_ccif_poll_rpc",
            "mtk_md1_ccif_poll_fs",
            "mtk_md1_ccif_wait_ctrl_msg",
            "release_md1_and_verify_hs1",
            "mtk_md1_setup_q5_ports",
            "mtk_md1_q5_port_start",
            "mtk_md1_q5_port_tx_common",
        ):
            fn_body = src.split(f"{fn}(", 1)[1].split("\n}\n", 1)[0]
            self.assertIn("if (!allow_md1_release)", fn_body)
            self.assertIn("return -EPERM;", fn_body)

        self.assertIn("mtk_md1_dump_ee_and_queues", src)
        self.assertIn("mtk_ccci_ccism_ringbuf_init_gen97", src)
        self.assertIn("mtk_ccci_parse_ee_smem", src)

        self.assertIn("static bool allow_dpmaif_probe;", src)
        self.assertIn("module_param(allow_dpmaif_probe, bool, 0444);", src)
        roots_pos = probe_body.find("mtk_md1_real_roots_init")
        pwr_pos = probe_body.find("ensure_md1_power_and_clocks")
        rel_pos = probe_body.find("release_md1_and_verify_hs1")
        dpmaif_setup_pos = probe_body.find("mtk_md1_setup_dpmaif")
        self.assertGreater(dpmaif_setup_pos, roots_pos)
        self.assertLess(dpmaif_setup_pos, pwr_pos)
        dpmaif_fn = src.split("mtk_md1_setup_dpmaif(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", dpmaif_fn)
        self.assertIn("return -EPERM;", dpmaif_fn)

        dpmaif_data_pos = probe_body.find("mtk_md1_setup_dpmaif_data")
        self.assertGreater(dpmaif_data_pos, dpmaif_setup_pos)
        self.assertLess(dpmaif_data_pos, pwr_pos)
        dpmaif_data_fn = src.split("mtk_md1_setup_dpmaif_data(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", dpmaif_data_fn)
        self.assertIn("return -EPERM;", dpmaif_data_fn)
        self.assertIn("!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized", dpmaif_data_fn)

        dpmaif_net_pos = probe_body.find("mtk_md1_setup_dpmaif_net")
        self.assertGreater(dpmaif_net_pos, rel_pos)
        dpmaif_net_fn = src.split("mtk_md1_setup_dpmaif_net(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release || !allow_dpmaif_probe)", dpmaif_net_fn)
        self.assertIn("!ctx->dpmaif_active || !ctx->dpmaif.hw_initialized", dpmaif_net_fn)
        self.assertIn("!ctx->dpmaif_data_active", dpmaif_net_fn)
        self.assertIn("!ctx->dpmaif_data.initialized", dpmaif_net_fn)
        self.assertIn("net_cfg.schedule_napi_on_open = true;", dpmaif_net_fn)

        self.assertIn("static bool fs_scratch_roots;", src)
        self.assertIn("module_param(fs_scratch_roots, bool, 0444);", src)
        scratch_init_fn = src.split("mtk_md1_scratch_init(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release)", scratch_init_fn)
        self.assertIn("return -EPERM;", scratch_init_fn)
        self.assertIn("if (!fs_scratch_roots && !fs_real_roots)", scratch_init_fn)
        poll_fs_fn = src.split("mtk_md1_ccif_poll_fs(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("fs_real_roots && ctx->real_roots_active", poll_fs_fn)
        self.assertIn("ctx->scratch_fs : NULL", poll_fs_fn)
        unmap_fn = src.split("unmap_all_resources(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_scratch_teardown", unmap_fn)
        exit_fn = src.split("mtk_md1_boot_exit(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_scratch_instances", exit_fn)
        self.assertIn("mtk_md1_scratch_allocs", exit_fn)
        self.assertIn("WARN(", exit_fn)

        self.assertIn("static bool fs_real_roots;", src)
        self.assertIn("module_param(fs_real_roots, bool, 0444);", src)
        real_init_fn = src.split("mtk_md1_real_roots_init(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!allow_md1_release)", real_init_fn)
        self.assertIn("return -EPERM;", real_init_fn)
        self.assertIn("if (!fs_real_roots)", real_init_fn)
        self.assertIn("if (fs_scratch_roots)", real_init_fn)
        self.assertIn("mtk_md1_real_roots_teardown", unmap_fn)
        self.assertIn("if (fs_scratch_roots && fs_real_roots)", probe_body)

        td_fn = src.split("mtk_md1_teardown_dpmaif(", 1)[1].split("\n}\n", 1)[0]
        p_dis = td_fn.find("mtk_dpmaif_plat_disable_irq")
        p_net = td_fn.find("mtk_md1_teardown_dpmaif_net")
        p_data = td_fn.find("mtk_md1_teardown_dpmaif_data")
        p_plat = td_fn.find("mtk_dpmaif_plat_teardown")
        self.assertGreater(p_dis, -1)
        self.assertGreater(p_net, p_dis)
        self.assertGreater(p_data, p_net)
        self.assertGreater(p_plat, p_data)

    def test_c_boot_status_helpers(self):
        src = DRV.read_text()
        macros = "\n".join(
            line
            for line in src.splitlines()
            if line.startswith("#define MD_BOOT_STATUS_")
        )
        m = re.search(
            r"(enum mtk_md1_boot_status_class \{.*?return \"HS0 bootrom fail\";\n\t\}\n\})",
            src,
            re.S,
        )
        self.assertIsNotNone(m, "Failed to extract boot status helper block")
        cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        self.assertIsNotNone(cc, "Need a host C compiler to execute C helpers")

        harness = f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
{macros}
{m.group(1)}
int main(void) {{
    u32 exp97 = mtk_md1_expected_boot_status(0x1899, 0);
    assert(exp97 == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6295, 0) == 0x54430007U);
    assert(mtk_md1_expected_boot_status(6295, 1) == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6298, 0) == 0x5443000cU);
    assert(mtk_md1_expected_boot_status(6298, 1) == 0x5443000fU);
    assert(mtk_md1_expected_boot_status(6299, 0) == 0x54430012U);

    assert(mtk_md1_classify_boot_status(0x5443000cU, 0, exp97) == MD1_STATUS_EXPECTED_POST_BROM);
    assert(mtk_md1_classify_boot_status(0x53310000U, 0, exp97) == MD1_STATUS_S1_PROGRESS);
    assert(mtk_md1_classify_boot_status(0x533100ffU, 0, exp97) == MD1_STATUS_S1_PROGRESS);
    assert(mtk_md1_classify_boot_status(0x53310100U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0x54430007U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0x53320000U, 0, exp97) == MD1_STATUS_BROM_FAIL);
    assert(mtk_md1_classify_boot_status(0U, 0U, exp97) == MD1_STATUS_POWERON_FAIL);
    assert(mtk_md1_classify_boot_status(0U, 1U, exp97) == MD1_STATUS_ZERO_WITH_SRAM);
    assert(mtk_md1_boot_status_desc(MD1_STATUS_EXPECTED_POST_BROM)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_S1_PROGRESS)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_ZERO_WITH_SRAM)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_POWERON_FAIL)[0] != '\\0');
    assert(mtk_md1_boot_status_desc(MD1_STATUS_BROM_FAIL)[0] != '\\0');
    return 0;
}}
"""
        with tempfile.TemporaryDirectory() as td:
            c_path = pathlib.Path(td) / "test_helpers.c"
            bin_path = pathlib.Path(td) / "test_helpers"
            c_path.write_text(harness)
            subprocess.run([cc, "-Wall", "-Wextra", "-Werror", str(c_path), "-o", str(bin_path)], check=True)
            subprocess.run([str(bin_path)], check=True)

    def test_parse_nc_smem_0d_valid(self):
        buf = bytearray(512)
        struct.pack_into("<64sIII", buf, 0, b"udc_en", 76, 4, 80)
        struct.pack_into("<I", buf, 76, 0)
        struct.pack_into("<64sIII", buf, 80, b"nc_smem_layout", 156, 80, 236)
        struct.pack_into("<QQIIIIII", buf, 156, 0x8E000000, 0, 0x1F, 0, 0x10000, 0, 1, 0)
        struct.pack_into("<QQIIIIII", buf, 196, 0x8E010800, 0, 0x0D, 0x10800, 0x3800, 0, 1, 0x10800)
        self.assertEqual(parse_nc_smem_0d(bytes(buf)), (0x40010800, 0x3800))

    def test_hs1_header_matcher(self):
        self.assertTrue(is_hs1_header([0x00000001, 0x00000000, 0x00000000, 0x5555FFFF]))
        self.assertFalse(is_hs1_header([0x00000001, 0x000000AC, 0x0000000F, 0x5555FFFF]))
        self.assertFalse(is_hs1_header([0x00000001, 0x00000000, 0x00000000, 0x12345678]))

    def test_modem_info_v2_raw_le(self):
        raw = bytes.fromhex(
            "00006fbf00000000 c017000000000000 03000000 1b000000 01000000"
        )
        addr, sz, ver, num, bm = struct.unpack("<QQIII", raw)
        self.assertEqual((addr, sz, ver, num, bm), (0xBF6F0000, 0x17C0, 3, 27, 1))

    def test_release_error_propagation_and_cleanup(self):
        src = DRV.read_text()
        rel_body = src.split("static int release_md1_and_verify_hs1(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (hs_rc) {", rel_body)
        self.assertIn("return hs_rc;", rel_body)
        self.assertIn("hs2_sent=%d (sram=%u smem=%u) hs3=%d", rel_body)

        wait_body = src.split("static int mtk_md1_ccif_wait_ctrl_msg(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("CCIF_EX_CH_MASK", wait_body)
        self.assertIn("irq1_cnt", wait_body)
        self.assertIn("return rc;", wait_body)

        probe_body = src.split("static int mtk_md1_boot_probe(", 1)[1].split("\n}\n", 1)[0]
        after_rel = probe_body.split("ret = release_md1_and_verify_hs1(ctx);", 1)[1]
        self.assertIn("if (ret) {", after_rel.split("goto out_put_nodes;", 1)[0])
        self.assertIn("goto out_unmap;", after_rel.split("goto out_put_nodes;", 1)[0])

    def test_dpmaif_pre_hs1_order_and_teardown(self):
        src = DRV.read_text()
        probe_body = src.split("static int mtk_md1_boot_probe(", 1)[1].split("\n}\n", 1)[0]
        m_flow = re.search(
            r"(/\*\n\s*\* Start DPMAIF HW.*?goto out_put_nodes;)",
            probe_body,
            re.S,
        )
        self.assertIsNotNone(m_flow, "Failed to extract DPMAIF/release sequence")
        flow_c = m_flow.group(1)

        td_fn = src.split("static void mtk_md1_teardown_dpmaif(", 1)[1].split("\n}\n", 1)[0]
        td_body = td_fn.split("{\n", 1)[1]

        cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        self.assertIsNotNone(cc, "Need a host C compiler to execute DPMAIF order tests")

        harness = f"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

enum step_id {{
    STEP_SETUP_DPMAIF = 1,
    STEP_SETUP_DATA,
    STEP_ENSURE_POWER,
    STEP_RELEASE_HS1,
    STEP_SETUP_NET,
    STEP_SETUP_Q5,
    STEP_POWER_OFF_HW,
    STEP_TD_Q5,
    STEP_DISABLE_IRQ,
    STEP_TD_NET,
    STEP_TD_DATA,
    STEP_TD_PLAT,
    STEP_UNMAP_REST,
}};

struct mtk_dpmaif_plat_state {{
    bool hw_initialized;
}};

struct fake_pdev {{ int dev; }};
static struct fake_pdev fake_dpmaif_pdev;

struct mtk_md1_boot {{
    int dev_dummy;
    int *dev;
    bool dpmaif_active;
    bool dpmaif_data_active;
    bool dpmaif_net_active;
    bool q5_active;
    struct mtk_dpmaif_plat_state dpmaif;
    struct fake_pdev *dpmaif_pdev;
    void *dpmaif_np;
    int fail_at;
    int seq[32];
    int nseq;
}};

static bool allow_dpmaif_probe = false;

static void record(struct mtk_md1_boot *ctx, int s) {{
    assert(ctx->nseq < 32);
    ctx->seq[ctx->nseq++] = s;
}}

#define dev_info(dev, fmt, ...) ((void)(dev))

static int mtk_md1_setup_dpmaif(struct mtk_md1_boot *ctx) {{
    record(ctx, STEP_SETUP_DPMAIF);
    if (ctx->fail_at == STEP_SETUP_DPMAIF)
        return -2;
    ctx->dpmaif_active = true;
    ctx->dpmaif.hw_initialized = true;
    ctx->dpmaif_pdev = &fake_dpmaif_pdev;
    ctx->dpmaif_np = (void *)0x2;
    return 0;
}}

static int mtk_md1_setup_dpmaif_data(struct mtk_md1_boot *ctx) {{
    assert(ctx->dpmaif_active && ctx->dpmaif.hw_initialized);
    record(ctx, STEP_SETUP_DATA);
    if (ctx->fail_at == STEP_SETUP_DATA)
        return -12;
    ctx->dpmaif_data_active = true;
    return 0;
}}

static int ensure_md1_power_and_clocks(struct mtk_md1_boot *ctx) {{
    record(ctx, STEP_ENSURE_POWER);
    if (ctx->fail_at == STEP_ENSURE_POWER)
        return -110;
    return 0;
}}

static int release_md1_and_verify_hs1(struct mtk_md1_boot *ctx) {{
    record(ctx, STEP_RELEASE_HS1);
    if (ctx->fail_at == STEP_RELEASE_HS1)
        return -71;
    return 0;
}}

static int mtk_md1_setup_dpmaif_net(struct mtk_md1_boot *ctx) {{
    assert(ctx->dpmaif_active && ctx->dpmaif_data_active);
    record(ctx, STEP_SETUP_NET);
    if (ctx->fail_at == STEP_SETUP_NET)
        return -19;
    ctx->dpmaif_net_active = true;
    return 0;
}}

static int mtk_md1_setup_q5_ports(struct mtk_md1_boot *ctx) {{
    record(ctx, STEP_SETUP_Q5);
    if (ctx->fail_at == STEP_SETUP_Q5)
        return -12;
    ctx->q5_active = true;
    return 0;
}}

static int md1_power_off_hw(struct mtk_md1_boot *ctx) {{
    record(ctx, STEP_POWER_OFF_HW);
    return 0;
}}

static void mtk_dpmaif_plat_disable_irq(struct mtk_dpmaif_plat_state *st) {{
    struct mtk_md1_boot *ctx = (struct mtk_md1_boot *)((char *)st - __builtin_offsetof(struct mtk_md1_boot, dpmaif));
    record(ctx, STEP_DISABLE_IRQ);
}}

static void mtk_md1_teardown_dpmaif_net(struct mtk_md1_boot *ctx) {{
    if (ctx->dpmaif_net_active) {{
        record(ctx, STEP_TD_NET);
        ctx->dpmaif_net_active = false;
    }}
}}

static void mtk_md1_teardown_dpmaif_data(struct mtk_md1_boot *ctx) {{
    if (ctx->dpmaif_data_active) {{
        record(ctx, STEP_TD_DATA);
        ctx->dpmaif_data_active = false;
    }}
}}

static void mtk_dpmaif_plat_teardown(struct mtk_dpmaif_plat_state *st) {{
    struct mtk_md1_boot *ctx = (struct mtk_md1_boot *)((char *)st - __builtin_offsetof(struct mtk_md1_boot, dpmaif));
    record(ctx, STEP_TD_PLAT);
    st->hw_initialized = false;
}}

static void put_device(void *p) {{ (void)p; }}
static void of_node_put(void *p) {{ (void)p; }}

static void mtk_md1_teardown_dpmaif(struct mtk_md1_boot *ctx) {{
{td_body}
}}

static void mtk_md1_teardown_q5_ports(struct mtk_md1_boot *ctx) {{
    if (ctx->q5_active) {{
        record(ctx, STEP_TD_Q5);
        ctx->q5_active = false;
    }}
}}

static void unmap_all_resources(struct mtk_md1_boot *ctx) {{
    mtk_md1_teardown_q5_ports(ctx);
    mtk_md1_teardown_dpmaif(ctx);
    record(ctx, STEP_UNMAP_REST);
}}

static int run_flow(struct mtk_md1_boot *ctx) {{
    int ret = 0;
{flow_c}
out_unmap:
    unmap_all_resources(ctx);
out_put_nodes:
    return ret;
}}

static void check_seq(const struct mtk_md1_boot *ctx, const int *exp, int n) {{
    assert(ctx->nseq == n);
    for (int i = 0; i < n; i++)
        assert(ctx->seq[i] == exp[i]);
}}

int main(void) {{
    struct mtk_md1_boot ctx;

    /* 1. Default allow_dpmaif_probe=0: zero DPMAIF setup on success, Q5 still up */
    allow_dpmaif_probe = false;
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    assert(run_flow(&ctx) == 0);
    {{
        const int exp[] = {{ STEP_ENSURE_POWER, STEP_RELEASE_HS1, STEP_SETUP_Q5 }};
        check_seq(&ctx, exp, 3);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active && ctx.q5_active);

    /* 2. Default allow_dpmaif_probe=0: release failure cleans up without DPMAIF */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_RELEASE_HS1;
    assert(run_flow(&ctx) == -71);
    {{
        const int exp[] = {{
            STEP_ENSURE_POWER, STEP_RELEASE_HS1, STEP_POWER_OFF_HW, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 4);
    }}

    /* 3. allow_dpmaif_probe=1: HW/rings/BAT/IRQ before release, netdev + Q5 after HS3 */
    allow_dpmaif_probe = true;
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    assert(run_flow(&ctx) == 0);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_ENSURE_POWER,
            STEP_RELEASE_HS1, STEP_SETUP_NET, STEP_SETUP_Q5
        }};
        check_seq(&ctx, exp, 6);
    }}
    assert(ctx.dpmaif_active && ctx.dpmaif_data_active && ctx.dpmaif_net_active && ctx.q5_active);
    /* Remove path: power_off_hw then Q5 teardown then reverse DPMAIF teardown */
    ctx.nseq = 0;
    md1_power_off_hw(&ctx);
    unmap_all_resources(&ctx);
    {{
        const int exp[] = {{
            STEP_POWER_OFF_HW, STEP_TD_Q5, STEP_DISABLE_IRQ, STEP_TD_NET,
            STEP_TD_DATA, STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 7);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active && !ctx.q5_active);

    /* 4. Failure at STEP_SETUP_DPMAIF: no power/release/data/net */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_SETUP_DPMAIF;
    assert(run_flow(&ctx) == -2);
    {{
        const int exp[] = {{ STEP_SETUP_DPMAIF, STEP_UNMAP_REST }};
        check_seq(&ctx, exp, 2);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active);

    /* 5. Failure at STEP_SETUP_DATA: tears down DPMAIF plat before release */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_SETUP_DATA;
    assert(run_flow(&ctx) == -12);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_DISABLE_IRQ,
            STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 5);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active);

    /* 6. Failure at STEP_ENSURE_POWER: power_off + reverse DPMAIF teardown */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_ENSURE_POWER;
    assert(run_flow(&ctx) == -110);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_ENSURE_POWER,
            STEP_POWER_OFF_HW, STEP_DISABLE_IRQ, STEP_TD_DATA,
            STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 8);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active);

    /* 7. Failure at STEP_RELEASE_HS1: no netdev, power_off + reverse teardown */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_RELEASE_HS1;
    assert(run_flow(&ctx) == -71);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_ENSURE_POWER,
            STEP_RELEASE_HS1, STEP_POWER_OFF_HW, STEP_DISABLE_IRQ,
            STEP_TD_DATA, STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 9);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active);

    /* 8. Failure at STEP_SETUP_NET: power_off + full reverse teardown */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_SETUP_NET;
    assert(run_flow(&ctx) == -19);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_ENSURE_POWER,
            STEP_RELEASE_HS1, STEP_SETUP_NET, STEP_POWER_OFF_HW,
            STEP_DISABLE_IRQ, STEP_TD_DATA, STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 10);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active && !ctx.q5_active);

    /* 9. Failure at STEP_SETUP_Q5: power_off + full reverse DPMAIF teardown */
    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &ctx.dev_dummy;
    ctx.fail_at = STEP_SETUP_Q5;
    assert(run_flow(&ctx) == -12);
    {{
        const int exp[] = {{
            STEP_SETUP_DPMAIF, STEP_SETUP_DATA, STEP_ENSURE_POWER,
            STEP_RELEASE_HS1, STEP_SETUP_NET, STEP_SETUP_Q5,
            STEP_POWER_OFF_HW, STEP_DISABLE_IRQ, STEP_TD_NET,
            STEP_TD_DATA, STEP_TD_PLAT, STEP_UNMAP_REST
        }};
        check_seq(&ctx, exp, 12);
    }}
    assert(!ctx.dpmaif_active && !ctx.dpmaif_data_active && !ctx.dpmaif_net_active && !ctx.q5_active);

    return 0;
}}
"""
        with tempfile.TemporaryDirectory() as td:
            c_path = pathlib.Path(td) / "test_dpmaif_order.c"
            bin_path = pathlib.Path(td) / "test_dpmaif_order"
            c_path.write_text(harness)
            subprocess.run(
                [cc, "-Wall", "-Wextra", "-Werror", str(c_path), "-o", str(bin_path)],
                check=True,
            )
            subprocess.run([str(bin_path)], check=True)


RE_INTEGRATION_TYPES = (
    r"/\* BEGIN_HOST_TESTABLE_HS_INTEGRATION \*/(.*?)"
    r"/\* END_HOST_TESTABLE_HS_INTEGRATION \*/"
)
RE_INTEGRATION_FUNCS = (
    r"/\* BEGIN_HOST_TESTABLE_HS_INTEGRATION_FUNCS \*/(.*?)"
    r"/\* END_HOST_TESTABLE_HS_INTEGRATION_FUNCS \*/"
)

SHIM_TYPES_H = """#ifndef _SHIM_LINUX_TYPES_H
#define _SHIM_LINUX_TYPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;
typedef uint32_t __le32;
typedef uint64_t __le64;
#ifndef __packed
#define __packed __attribute__((__packed__))
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#endif
#define cpu_to_le32(x) ((__le32)(uint32_t)(x))
#define le32_to_cpu(x) ((uint32_t)(x))
#define le64_to_cpu(x) ((uint64_t)(x))
#endif
"""

SHIM_ERRNO_H = """#ifndef _SHIM_LINUX_ERRNO_H
#define _SHIM_LINUX_ERRNO_H
#define EPERM 1
#define ENOENT 2
#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define ENODEV 19
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define EBADMSG 74
#define EOPNOTSUPP 95
#define ETIMEDOUT 110
#define EALREADY 114
#define ENODATA 61
#endif
"""

SHIM_UNALIGNED_H = """#ifndef _SHIM_LINUX_UNALIGNED_H
#define _SHIM_LINUX_UNALIGNED_H
#include <stdint.h>
#include <string.h>
static inline uint16_t get_unaligned_le16(const void *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline uint32_t get_unaligned_le32(const void *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline uint64_t get_unaligned_le64(const void *p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}
static inline void put_unaligned_le32(uint32_t val, void *p)
{
    memcpy(p, &val, sizeof(val));
}
static inline void put_unaligned_le64(uint64_t val, void *p)
{
    memcpy(p, &val, sizeof(val));
}
#endif
"""

INTEGRATION_HARNESS_C = r"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/unaligned.h>
#include "mtk-ccci-hs.h"

{TYPES_BLOCK}

{FUNCS_BLOCK}

struct synth_ccif_env {
	u64 now_ms;
	u64 hs1_advance_ms;
	u64 ctrl_advance_ms[4];
	int hs1_rc;
	u8 hs1_pkt[MTK_CCCI_HS1_FULL_SIZE];
	size_t hs1_len;
	int send_hs2_rc;
	u8 sent_sram[MTK_CCCI_HS2_V2_PKT_SIZE];
	size_t sent_sram_len;
	u8 sent_smem[MTK_CCCI_SMEM_RUNTIME_AP_SIZE];
	size_t sent_smem_len;
	u8 ctrl_pkts[4][MTK_CCCI_HDR_SIZE];
	size_t ctrl_lens[4];
	int ctrl_rcs[4];
	size_t ctrl_count;
	size_t ctrl_idx;
	u32 now_calls;
	u32 wait_hs1_calls;
	u32 send_hs2_calls;
	u32 wait_ctrl_calls;
};

static u64 synth_now_ms(void *priv)
{
	struct synth_ccif_env *env = priv;

	env->now_calls++;
	return env->now_ms;
}

static int synth_wait_hs1(void *priv, void *buf, size_t cap, size_t *out_len,
			  u32 timeout_ms)
{
	struct synth_ccif_env *env = priv;

	(void)timeout_ms;
	env->wait_hs1_calls++;
	env->now_ms += env->hs1_advance_ms;
	if (env->hs1_rc != 0)
		return env->hs1_rc;
	if (cap < env->hs1_len)
		return -ENOSPC;
	memcpy(buf, env->hs1_pkt, env->hs1_len);
	*out_len = env->hs1_len;
	return 0;
}

static int synth_send_hs2(void *priv, const struct mtk_md1_lk_layout *layout,
			  const void *sram_pkt, size_t sram_len,
			  const void *smem_tlv, size_t smem_len)
{
	struct synth_ccif_env *env = priv;

	(void)layout;
	env->send_hs2_calls++;
	if (env->send_hs2_rc != 0)
		return env->send_hs2_rc;
	assert(sram_len <= sizeof(env->sent_sram));
	assert(smem_len <= sizeof(env->sent_smem));
	memcpy(env->sent_sram, sram_pkt, sram_len);
	env->sent_sram_len = sram_len;
	memcpy(env->sent_smem, smem_tlv, smem_len);
	env->sent_smem_len = smem_len;
	return 0;
}

static int synth_wait_ctrl(void *priv, void *buf, size_t cap, size_t *out_len,
			   u32 timeout_ms)
{
	struct synth_ccif_env *env = priv;
	size_t idx;

	(void)timeout_ms;
	env->wait_ctrl_calls++;
	if (env->ctrl_idx >= env->ctrl_count)
		return -ETIMEDOUT;
	idx = env->ctrl_idx++;
	env->now_ms += env->ctrl_advance_ms[idx];
	if (env->ctrl_rcs[idx] != 0)
		return env->ctrl_rcs[idx];
	if (cap < env->ctrl_lens[idx])
		return -ENOSPC;
	memcpy(buf, env->ctrl_pkts[idx], env->ctrl_lens[idx]);
	*out_len = env->ctrl_lens[idx];
	return 0;
}

static void write_ccci_hdr_le(u8 *dst, u32 d0, u32 d1, u16 ch, u16 seq,
			      bool assert_bit, u32 rsv)
{
	u32 w2 = (u32)ch | (((u32)seq & 0x7fffU) << 16) |
		 (assert_bit ? 0x80000000U : 0U);

	put_unaligned_le32(d0, dst + 0x00);
	put_unaligned_le32(d1, dst + 0x04);
	put_unaligned_le32(w2, dst + 0x08);
	put_unaligned_le32(rsv, dst + 0x0c);
}

static void build_synth_hs1(u8 *buf, const u8 *feats, u32 head_pat,
			    u32 tail_pat)
{
	memset(buf, 0, MTK_CCCI_HS1_FULL_SIZE);
	write_ccci_hdr_le(buf, 0x10203040U, MTK_CCCI_MSG_MD_INIT_START_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 7U, false,
			  MTK_CCCI_CHK_ID_HS1);
	put_unaligned_le32(head_pat, buf + 16U);
	if (feats)
		memcpy(buf + 20U, feats, MTK_CCCI_FEATURE_COUNT);
	put_unaligned_le32(tail_pat, buf + 20U + MTK_CCCI_FEATURE_COUNT);
}

static void put_lk_tag(u8 *buf, u32 pos, const char *name, u32 doff, u32 dsz,
		       u32 noff)
{
	memset(buf + pos, 0, MD1_LK_TAG_HDR_BYTES);
	strncpy((char *)(buf + pos), name, MD1_LK_TAG_NAME_MAX - 1U);
	put_unaligned_le32(doff, buf + pos + MD1_LK_TAG_NAME_MAX);
	put_unaligned_le32(dsz, buf + pos + MD1_LK_TAG_NAME_MAX + 4U);
	put_unaligned_le32(noff, buf + pos + MD1_LK_TAG_NAME_MAX + 8U);
}

static void put_smem_ent(u8 *dst, u64 ap_phy, u32 uid, u32 sz, u32 valid,
			 u32 md_off)
{
	memset(dst, 0, MD1_LK_SMEM_ENTRY_BYTES);
	memcpy(dst + 0x00, &ap_phy, sizeof(ap_phy));
	put_unaligned_le32(uid, dst + 0x10);
	put_unaligned_le32(sz, dst + 0x18);
	put_unaligned_le32(valid, dst + 0x20);
	put_unaligned_le32(md_off, dst + 0x24);
}

static void build_synth_lk_tags(u8 *tag_buf, bool include_0e, u32 size_0e)
{
	u8 *ent;
	u32 nent = 0;

	memset(tag_buf, 0, 2048);
	/* Tag 0: md_bank0_base (u64) at +76, next at +84 */
	put_lk_tag(tag_buf, 0, "md_bank0_base", 76, 8, 84);
	{
		u64 bank0 = 0xd0000000ULL;
		memcpy(tag_buf + 76, &bank0, sizeof(bank0));
	}
	/* Tag 1: md1_smem_cache_offset (u32) at +160, next at +164 */
	put_lk_tag(tag_buf, 84, "md1_smem_cache_offset", 160, 4, 164);
	put_unaligned_le32(0x08000000U, tag_buf + 160);

	/* Tag 2: nc_smem_layout at +240 */
	ent = tag_buf + 240;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e010000ULL, MTK_SMEM_USER_RAW_MDCCCI_DBG,
		     0x800U, 1U, 0x10000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e010800ULL, MTK_SMEM_USER_RAW_MDSS_DBG,
		     0x3800U, 1U, 0x10800U);
	nent++;
	if (include_0e) {
		put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
			     0x8e01e800ULL, MTK_SMEM_USER_RAW_RUNTIME_DATA,
			     size_0e, 1U, 0x1e800U);
		nent++;
	}
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e028000ULL, MTK_SMEM_USER_RAW_CCB_CTRL,
		     0x1000U, 1U, 0x28000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e029000ULL, MTK_SMEM_USER_RAW_NETD,
		     0x2000U, 1U, 0x29000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e02b000ULL, MTK_SMEM_USER_RAW_USB,
		     0x1000U, 1U, 0x2b000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e02c000ULL, MTK_SMEM_USER_RAW_AUDIO,
		     0xd000U, 1U, 0x2c000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e039000ULL, MTK_SMEM_USER_CCISM_MCU,
		     0xb4400U, 1U, 0x39000U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e0ed400ULL, MTK_SMEM_USER_CCISM_MCU_EXP,
		     0x1e400U, 1U, 0xed400U);
	nent++;
	put_smem_ent(ent + nent * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e110000ULL, MTK_SMEM_USER_MD_DRDI,
		     0x10000U, 1U, 0x110000U);
	nent++;

	put_lk_tag(tag_buf, 164, "nc_smem_layout", 240,
		   nent * MD1_LK_SMEM_ENTRY_BYTES,
		   240 + nent * MD1_LK_SMEM_ENTRY_BYTES);
}

static void add_full_synth_runtime_fields(struct mtk_md1_lk_layout *layout)
{
	layout->has_booting_start_id = true;
	layout->booting_start_id = 0x5a000001U;
	layout->boot_attributes = 1U;
	layout->has_sbp_code = true;
	layout->sbp_code = 0x123U;
	layout->wm_id = 0x45U;
	layout->has_sib_size = true;
	layout->sib_size = 0x800000U;
	layout->has_bank0_size = true;
	layout->bank0_size = 0x0ae00000U;
	layout->has_bank4_c = true;
	layout->bank4_c_ap_phy = 0x8a000000ULL;
	layout->bank4_c_md_phy = 0x48000000U;
	layout->bank4_c_size = 0x02960000U;
	layout->c_smem[MTK_SMEM_USER_CCB_DHL].md_view_phy = 0x48880000U;
	layout->c_smem[MTK_SMEM_USER_CCB_DHL].size = 0x2080000U;
	layout->c_smem[MTK_SMEM_USER_CCB_DHL].valid = true;
	layout->c_smem[MTK_SMEM_USER_RAW_MD_CONSYS].md_view_phy = 0x48000000U;
	layout->c_smem[MTK_SMEM_USER_RAW_MD_CONSYS].size = 0x180000U;
	layout->c_smem[MTK_SMEM_USER_RAW_MD_CONSYS].valid = true;
	layout->c_smem[MTK_SMEM_USER_MD_NVRAM_CACHE].md_view_phy = 0x48180000U;
	layout->c_smem[MTK_SMEM_USER_MD_NVRAM_CACHE].size = 0x700000U;
	layout->c_smem[MTK_SMEM_USER_MD_NVRAM_CACHE].valid = true;
	layout->c_smem[MTK_SMEM_USER_RAW_USIP].md_view_phy = 0x4a900000U;
	layout->c_smem[MTK_SMEM_USER_RAW_USIP].size = 0x60000U;
	layout->c_smem[MTK_SMEM_USER_RAW_USIP].valid = true;
	layout->has_unix_time = true;
	layout->unix_sec = 1797535200ULL;
	layout->tz_min = 60U;
	layout->has_random_seed = true;
	layout->random_seed = 0xcafebabeU;
}

static void init_default_ops(struct synth_ccif_env *env,
			     struct mtk_md1_ccif_ops *ops)
{
	memset(ops, 0, sizeof(*ops));
	ops->priv = env;
	ops->boot_timeout_ms = 5000U;
	ops->now_ms = synth_now_ms;
	ops->wait_hs1 = synth_wait_hs1;
	ops->send_hs2 = synth_send_hs2;
	ops->wait_ctrl_msg = synth_wait_ctrl;
}

static void test_default_off(void)
{
	struct mtk_md1_hs_ctx hs;
	struct mtk_md1_lk_layout layout;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	memset(&hs, 0, sizeof(hs));
	memset(&layout, 0, sizeof(layout));
	memset(&env, 0, sizeof(env));
	init_default_ops(&env, &ops);

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, false) == -EPERM);
	assert(env.now_calls == 0);
	assert(env.wait_hs1_calls == 0);
	assert(env.send_hs2_calls == 0);
	assert(env.wait_ctrl_calls == 0);
	assert(!hs.hs1_parsed && !hs.hs2_sent && !hs.hs3_verified);
}

static void test_malformed_hs1(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	add_full_synth_runtime_fields(&layout);
	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;

	/* Bad tail pattern -> -EBADMSG */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			0xdeadbeefU);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EBADMSG);
	assert(!hs.hs1_parsed && !hs.hs2_built && !hs.hs2_sent);
	assert(env.send_hs2_calls == 0 && env.wait_ctrl_calls == 0);

	/* Wrong message ID (MD_EX instead of HS1) -> -EPROTO + EXCEPTION state */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	write_ccci_hdr_le(env.hs1_pkt, 0x45584350U, MTK_CCCI_MSG_MD_EX,
			  MTK_CCCI_CH_CONTROL_RX, 1U, true, 0U);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EPROTO);
	assert(hs.fsm.state == MTK_CCCI_HS_EXCEPTION);
	assert(hs.fsm.fail_reason == MTK_CCCI_FAIL_EE);
	assert(env.send_hs2_calls == 0);

	/* Truncated buffer (32 B) -> -EINVAL */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = 32U;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EINVAL);
	assert(env.send_hs2_calls == 0);
}

static void test_valid_hs2_hs3(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	add_full_synth_runtime_fields(&layout);

	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_EXCEPTION_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCB_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_DT_NETD_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_DT_USB_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AP_CCMNI_MTU] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AUDIO_RAW_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_MULTI_MD_MPU] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCISM_SMEM_EXP] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_MD_CONSYS_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_NVRAM_CACHE_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AMMS_DRDI_COPY] = MTK_CCCI_FEAT_MUST_SUPPORT;

	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 100ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 250ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x22446688U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 9U, false, 0x00010002U);

	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs1_parsed && hs.hs2_built && hs.hs2_sent && hs.hs3_verified);
	assert(hs.fsm.state == MTK_CCCI_HS_READY);
	assert(hs.hs3.boot_ready_id == 0x00010002U);
	assert(hs.hs3.data0 == 0x22446688U);
	assert(env.send_hs2_calls == 1U);
	assert(env.sent_sram_len == MTK_CCCI_HS2_V2_1_PKT_SIZE);
	assert(get_unaligned_le32(env.sent_sram + 0x04) == MTK_CCCI_HS2_V2_1_PKT_SIZE);
	assert(get_unaligned_le32(env.sent_sram + 0x0c) == MTK_CCCI_CHK_ID_HS1);
	assert(get_unaligned_le32(env.sent_sram + 0x10) == MTK_CCCI_AP_FEATURE_PATTERN);
	assert(env.sent_smem_len > 0);
}

static void test_timeouts(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	add_full_synth_runtime_fields(&layout);
	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;

	/* HS1 timeout */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 5000ULL;
	env.hs1_rc = -ETIMEDOUT;
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ETIMEDOUT);
	assert(hs.fsm.state == MTK_CCCI_HS_EXCEPTION);
	assert(hs.fsm.fail_reason == MTK_CCCI_FAIL_HS1_TIMEOUT);
	assert(env.send_hs2_calls == 0);

	/* HS3 timeout after HS2 TX */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 200ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 4800ULL;
	env.ctrl_rcs[0] = -ETIMEDOUT;
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ETIMEDOUT);
	assert(hs.hs1_parsed && hs.hs2_built && hs.hs2_sent && !hs.hs3_verified);
	assert(hs.fsm.state == MTK_CCCI_HS_EXCEPTION);
	assert(hs.fsm.fail_reason == MTK_CCCI_FAIL_HS2_TIMEOUT);

	/* MD_EX during HS3 followed by EX_REC_OK timeout */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 200ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 2U;
	env.ctrl_advance_ms[0] = 100ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x45584350U, MTK_CCCI_MSG_MD_EX,
			  MTK_CCCI_CH_CONTROL_RX, 2U, true, 0U);
	env.ctrl_advance_ms[1] = 10000ULL;
	env.ctrl_rcs[1] = -ETIMEDOUT;
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ETIMEDOUT);
	assert(hs.fsm.state == MTK_CCCI_HS_EXCEPTION);
	assert(hs.fsm.fail_reason == MTK_CCCI_FAIL_EX_REC_OK_TIMEOUT);

	/* Aligned GPL 30000 ms boot timeout (ops.boot_timeout_ms = 0) */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 200ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 2U;
	env.ctrl_advance_ms[0] = 29799ULL;
	env.ctrl_rcs[0] = -EAGAIN;
	env.ctrl_advance_ms[1] = 1ULL;
	env.ctrl_rcs[1] = -ETIMEDOUT;
	init_default_ops(&env, &ops);
	ops.boot_timeout_ms = 0U; /* keep MTK_CCCI_BOOT_TIMEOUT_MS (30000) */
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ETIMEDOUT);
	assert(hs.fsm.boot_timeout_ms == MTK_CCCI_BOOT_TIMEOUT_MS);
	assert(hs.fsm.state == MTK_CCCI_HS_EXCEPTION);
	assert(hs.fsm.fail_reason == MTK_CCCI_FAIL_HS2_TIMEOUT);
}

static void test_insufficient_layout_and_unknowns(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	/* Missing 0x0e runtime SMEM in LK tags -> -ENODATA, HS2 TX disabled */
	build_synth_lk_tags(tag_buf, false, 0U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;

	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(hs.hs1_parsed && !hs.hs2_built && !hs.hs2_sent);
	assert(hs.unknowns.missing_runtime_smem_0e);
	assert(env.send_hs2_calls == 0);

	/* Undersized 0x0e (< 0x1000) -> -ENODATA */
	build_synth_lk_tags(tag_buf, true, 0x400U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(hs.unknowns.missing_runtime_smem_0e);
	assert(env.send_hs2_calls == 0);

	/* Realistic LK parse with unknown booting_start_id / sbp_code / c_smem */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_MISC_SBP_ID] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_MULTI_MD_MPU] = MTK_CCCI_FEAT_MUST_SUPPORT;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(hs.unknowns.missing_booting_start_id);
	assert(hs.unknowns.missing_sbp_code);
	assert(hs.unknowns.missing_c_smem_range);
	assert(!hs.hs2_built && !hs.hs2_sent && env.send_hs2_calls == 0);

	/* Legacy 16 B HS1 without feature query -> HS2 disabled (-EINVAL) */
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	write_ccci_hdr_le(env.hs1_pkt, 0x1122U, MTK_CCCI_MSG_MD_INIT_START_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 3U, false, MTK_CCCI_CHK_ID_HS1);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EINVAL);
	assert(hs.hs1_parsed && !hs.hs1.has_feature_query);
	assert(hs.unknowns.missing_hs1_feature_query);
	assert(!hs.hs2_built && env.send_hs2_calls == 0);
}

static void test_q0_ring_unknown_disables_hs3(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3,
					   &layout) == 0);
	/* Only NC SMEM features backed by documented nc_smem_layout */
	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_EXCEPTION_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_DT_NETD_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_DT_USB_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AP_CCMNI_MTU] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AUDIO_RAW_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCISM_SMEM_EXP] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_AMMS_DRDI_COPY] = MTK_CCCI_FEAT_MUST_SUPPORT;

	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	init_default_ops(&env, &ops);
	ops.wait_ctrl_msg = NULL;

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EOPNOTSUPP);
	assert(hs.hs1_parsed && hs.hs2_built && hs.hs2_sent);
	assert(!hs.hs3_verified && hs.unknowns.ccism_q0_ring_unknown);
	assert(env.send_hs2_calls == 1U);
	assert(env.sent_sram_len == MTK_CCCI_HS2_V2_PKT_SIZE);
}

struct synth_q0_env {
	struct synth_ccif_env base;
	u8 *q0_buf;
	size_t q0_len;
	u32 cursor;
	u8 *snapshot;
	u32 init_ccism_calls;
	int init_ccism_rc;
};

static int synth_init_ccism(void *priv, const struct mtk_md1_lk_layout *layout)
{
	struct synth_q0_env *qenv = priv;

	(void)layout;
	qenv->init_ccism_calls++;
	if (qenv->init_ccism_rc)
		return qenv->init_ccism_rc;
	return mtk_ccci_ccism_ringbuf_init_gen97(qenv->q0_buf, qenv->q0_len,
						 false, NULL);
}

static int synth_q0_wait_ctrl(void *priv, void *buf, size_t cap,
			      size_t *out_len, u32 timeout_ms)
{
	struct synth_q0_env *qenv = priv;

	(void)timeout_ms;
	qenv->base.wait_ctrl_calls++;
	qenv->base.now_ms += 10ULL;
	return mtk_ccci_q0_ringbuf_dequeue_ro(qenv->q0_buf, qenv->q0_len,
					      &qenv->cursor, buf, cap,
					      out_len);
}

static void q0_write_hs3_pkt_into_ring(u8 *q0_buf, u32 start_pos, size_t pkt_sz)
{
	u8 pkt[128];
	u8 rec[160];
	u32 rec_len = (u32)((pkt_sz + 16U + 7U) & ~7U);
	u32 end_pos;
	u32 i;

	assert(pkt_sz >= MTK_CCCI_HDR_SIZE && pkt_sz <= sizeof(pkt));
	assert(rec_len <= sizeof(rec));
	memset(pkt, 0x5a, pkt_sz);
	write_ccci_hdr_le(pkt, 0x55667788U, MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0xabcdef01U);
	put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, rec + 0x00);
	put_unaligned_le32((u32)pkt_sz, rec + 0x04);
	memcpy(rec + 0x08, pkt, pkt_sz);
	if (rec_len > pkt_sz + 16U)
		memset(rec + 0x08 + pkt_sz, 0, rec_len - (pkt_sz + 16U));
	put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, rec + rec_len - 8U);
	put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, rec + rec_len - 4U);

	for (i = 0; i < rec_len; i++)
		q0_buf[0x20 + ((start_pos + i) % MTK_CCIF_GEN97_Q0_RX_SIZE)] = rec[i];

	put_unaligned_le32(start_pos, q0_buf + 0x08);
	end_pos = (start_pos + rec_len) % MTK_CCIF_GEN97_Q0_RX_SIZE;
	put_unaligned_le32(end_pos, q0_buf + 0x0c);
}

static void q0_build_gen97_hs3_ring(u8 *q0_buf, size_t q0_len, u32 start_pos)
{
	memset(q0_buf, 0, q0_len);
	put_unaligned_le32(MTK_CCCI_RB_HDR_MAGIC, q0_buf + 0x00);
	put_unaligned_le32(MTK_CCCI_RB_HDR_MAGIC, q0_buf + 0x04);
	put_unaligned_le32(MTK_CCIF_GEN97_Q0_RX_SIZE, q0_buf + 0x10);
	put_unaligned_le32(MTK_CCIF_GEN97_Q0_TX_SIZE, q0_buf + 0x1c);
	put_unaligned_le32(MTK_CCCI_RB_FTR_MAGIC, q0_buf + q0_len - 8U);
	put_unaligned_le32(MTK_CCCI_RB_FTR_MAGIC, q0_buf + q0_len - 4U);
	q0_write_hs3_pkt_into_ring(q0_buf, start_pos, MTK_CCCI_HDR_SIZE);
}

static bool find_smem_tlv(const u8 *buf, size_t total_len, u8 target_fid,
			  u8 *mask_out, u8 *ver_out, u32 *dlen_out,
			  u32 *w0_out, u32 *w1_out);

static void test_kingkong11_lk_dt_and_q0_ring(void)
{
	u8 tag_buf[4096];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	u8 atag_boot[16];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_q0_env qenv;
	struct mtk_md1_ccif_ops ops;
	u8 *q0_buf;
	u8 *q0_snap;
	u32 pos = 0, doff = 1024;
	u32 nc_cnt = 0, c_cnt = 0;
	u32 i;

	memset(tag_buf, 0, sizeof(tag_buf));

	/* Tag 0: md_bank0_base (u64) */
	put_lk_tag(tag_buf, pos, "md_bank0_base", doff, 8U, pos + MD1_LK_TAG_HDR_BYTES);
	{
		u64 bank0 = 0xd0000000ULL;
		memcpy(tag_buf + doff, &bank0, sizeof(bank0));
	}
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += 8U;

	/* Tag 1: md1_smem_cahce_offset (stock spelling) */
	put_lk_tag(tag_buf, pos, "md1_smem_cahce_offset", doff, 4U, pos + MD1_LK_TAG_HDR_BYTES);
	put_unaligned_le32(0x08000000U, tag_buf + doff);
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += 4U;

	/* Tag 2: hdr_count */
	put_lk_tag(tag_buf, pos, "hdr_count", doff, 4U, pos + MD1_LK_TAG_HDR_BYTES);
	put_unaligned_le32(1U, tag_buf + doff);
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += 4U;

	/* Tag 3: hdr_tbl_inf (24 B _modem_info for MD_SYS1) */
	put_lk_tag(tag_buf, pos, "hdr_tbl_inf", doff, MD1_LK_MODEM_INFO_BYTES,
		   pos + MD1_LK_TAG_HDR_BYTES);
	{
		u64 bank0 = 0xd0000000ULL;
		memcpy(tag_buf + doff + 0x00, &bank0, sizeof(bank0));
		put_unaligned_le32(0x1d300000U, tag_buf + doff + 0x08);
		tag_buf[doff + 0x0c] = 0U; /* md_id = 0 */
	}
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += MD1_LK_MODEM_INFO_BYTES;

	/* Tag 4: md1_chk (CHECK_HEADER v6, image_type=14 NLWCG, md_img_size=0x01fdce9c) */
	put_lk_tag(tag_buf, pos, "md1_chk", doff, 512U, pos + MD1_LK_TAG_HDR_BYTES);
	memcpy(tag_buf + doff, "CHECK_HEADER", 12U);
	put_unaligned_le32(6U, tag_buf + doff + 0x0c);
	put_unaligned_le32(14U, tag_buf + doff + 0x14);
	put_unaligned_le32(0x01fdce9cU, tag_buf + doff + 0xb0);
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += 512U;

	/* Tag 5: ccb_info */
	put_lk_tag(tag_buf, pos, "ccb_info", doff, 12U, pos + MD1_LK_TAG_HDR_BYTES);
	{
		u64 ccb_ap = 0x8a900000ULL;
		memcpy(tag_buf + doff, &ccb_ap, sizeof(ccb_ap));
		put_unaligned_le32(0x02000000U, tag_buf + doff + 8U);
	}
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += 12U;

	/* Tag 6: nc_smem_layout (omits LWA 0x0b, matches measured KingKong 11) */
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e010000ULL, MTK_SMEM_USER_RAW_MDCCCI_DBG, 0x800U, 1U, 0x10000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e010800ULL, MTK_SMEM_USER_RAW_MDSS_DBG, 0x3800U, 1U, 0x10800U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e01e800ULL, MTK_SMEM_USER_RAW_RUNTIME_DATA,
		     MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ, 1U, 0x1e800U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e020000ULL, MTK_SMEM_USER_CCISM_SCP, 0x8000U, 1U, 0x20000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e028000ULL, MTK_SMEM_USER_RAW_CCB_CTRL, 0x1000U, 1U, 0x28000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e029000ULL, MTK_SMEM_USER_RAW_NETD, 0x2000U, 1U, 0x29000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e02b000ULL, MTK_SMEM_USER_RAW_USB, 0x1000U, 1U, 0x2b000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e02c000ULL, MTK_SMEM_USER_RAW_AUDIO, 0xd000U, 1U, 0x2c000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e039000ULL, MTK_SMEM_USER_CCISM_MCU, 0xb4400U, 1U, 0x39000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e0ed400ULL, MTK_SMEM_USER_CCISM_MCU_EXP, 0x1e400U, 1U, 0xed400U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e100000ULL, MTK_SMEM_USER_MD_WIFI_PROXY, 0x10000U, 1U, 0x100000U);
	put_smem_ent(tag_buf + doff + (nc_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8e110000ULL, MTK_SMEM_USER_MD_DRDI, 0x10000U, 1U, 0x110000U);
	put_lk_tag(tag_buf, pos, "nc_smem_layout", doff,
		   nc_cnt * MD1_LK_SMEM_ENTRY_BYTES, pos + MD1_LK_TAG_HDR_BYTES);
	pos += MD1_LK_TAG_HDR_BYTES;
	doff += nc_cnt * MD1_LK_SMEM_ENTRY_BYTES;

	/* Tag 7: c_smem_layout (measured KingKong 11 5-entry Bank4-C table) */
	put_smem_ent(tag_buf + doff + (c_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8a000000ULL, MTK_SMEM_USER_RAW_MD_CONSYS, 0x180000U, 1U, 0U);
	put_smem_ent(tag_buf + doff + (c_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8a180000ULL, MTK_SMEM_USER_MD_NVRAM_CACHE, 0x700000U, 1U, 0U);
	put_smem_ent(tag_buf + doff + (c_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8a880000ULL, MTK_SMEM_USER_CCB_DHL, 0x80000U, 1U, 0U);
	put_smem_ent(tag_buf + doff + (c_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8a900000ULL, MTK_SMEM_USER_CCB_DHL, 0x02000000U, 1U, 0U);
	put_smem_ent(tag_buf + doff + (c_cnt++) * MD1_LK_SMEM_ENTRY_BYTES,
		     0x8c900000ULL, MTK_SMEM_USER_RAW_USIP, 0x60000U, 1U, 0U);
	put_lk_tag(tag_buf, pos, "c_smem_layout", doff,
		   c_cnt * MD1_LK_SMEM_ENTRY_BYTES, doff + c_cnt * MD1_LK_SMEM_ENTRY_BYTES);

	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 8U, &layout) == 0);
	assert(layout.has_bank0_size && layout.bank0_size == 0x1d300000U);
	assert(layout.has_md_img_info && layout.md_img_md_phy == 0xd0000000U &&
	       layout.md_img_size == 0x01fdce9cU);
	assert(layout.has_bank4_c && layout.bank4_c_ap_phy == 0x8a000000ULL &&
	       layout.bank4_c_md_phy == 0x48000000U && layout.bank4_c_size == 0x02960000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_DHL].md_view_phy == 0x48900000U &&
	       layout.c_smem[MTK_SMEM_USER_CCB_DHL].size == 0x72000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].md_view_phy == 0x48972000U &&
	       layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].size == 0x8000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_META].md_view_phy == 0x4897a000U &&
	       layout.c_smem[MTK_SMEM_USER_CCB_META].size == 0x104000U);
	assert(layout.c_smem[MTK_SMEM_USER_RAW_DHL].md_view_phy == 0x48b00000U &&
	       layout.c_smem[MTK_SMEM_USER_RAW_DHL].size == 0x1e00000U);
	assert(layout.c_smem[MTK_SMEM_USER_RAW_USIP].md_view_phy == 0x4a900000U);
	assert(!layout.has_booting_start_id && !layout.has_sbp_code && !layout.has_c2k_flags);

	/* Apply /chosen/atag,boot + Gen97 [inferred] defaults */
	put_unaligned_le32(16U, atag_boot + 0U);
	put_unaligned_le32(MD1_ATAG_BOOT_MAGIC, atag_boot + 4U);
	put_unaligned_le32(0U, atag_boot + 8U);  /* bootmode=0 */
	put_unaligned_le32(2U, atag_boot + 12U); /* boottype=2 */
	mtk_md1_apply_dt_and_gen97_defaults(atag_boot, sizeof(atag_boot), &layout);
	layout.has_unix_time = true;
	layout.unix_sec = 1797535200ULL;
	layout.has_random_seed = true;
	layout.random_seed = 0x13572468U;

	assert(layout.has_booting_start_id && layout.booting_start_id == 0U &&
	       layout.boot_attributes == 2U);
	assert(layout.has_sbp_code && layout.sbp_code == 0U && layout.wm_id == 0x7dU);
	assert(layout.has_c2k_flags && layout.c2k_flags == 0x4U);
	assert(layout.has_mtee_enabled && layout.mtee_enabled == 0U);

	/* Exact KingKong 11 live HS1 feature profile */
	memset(feats, 0, sizeof(feats));
	feats[0] = MTK_CCCI_FEAT_MUST_SUPPORT;
	for (i = 1U; i <= 40U; i++)
		feats[i] = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	feats[41] = MTK_CCCI_FEAT_NOT_SUPPORT;
	feats[42] = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;
	feats[43] = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;

	q0_buf = calloc(1U, MTK_CCIF_GEN97_Q0_TOTAL_SIZE);
	q0_snap = calloc(1U, MTK_CCIF_GEN97_Q0_TOTAL_SIZE);
	assert(q0_buf && q0_snap);
	q0_build_gen97_hs3_ring(q0_buf, MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
				MTK_CCIF_GEN97_Q0_RX_SIZE - 16U);
	memcpy(q0_snap, q0_buf, MTK_CCIF_GEN97_Q0_TOTAL_SIZE);

	memset(&qenv, 0, sizeof(qenv));
	qenv.base.now_ms = 1000ULL;
	qenv.base.hs1_advance_ms = 196ULL;
	qenv.base.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(qenv.base.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	qenv.q0_buf = q0_buf;
	qenv.q0_len = MTK_CCIF_GEN97_Q0_TOTAL_SIZE;
	qenv.cursor = MTK_CCCI_RB_CURSOR_INIT;
	init_default_ops(&qenv.base, &ops);
	ops.priv = &qenv;
	ops.wait_ctrl_msg = synth_q0_wait_ctrl;

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs1_parsed && hs.hs2_built && hs.hs2_sent && hs.hs3_verified);
	assert(hs.unknowns.missing_feature_mask == 0ULL);
	assert(hs.unknowns.missing_smem_user_mask == 0ULL);
	assert(!hs.unknowns.missing_booting_start_id && !hs.unknowns.missing_sbp_code &&
	       !hs.unknowns.missing_c_smem_range && !hs.unknowns.missing_bank0_size);
	assert(hs.hs2_cfg.ap_features[MTK_CCCI_FT_LWA_SMEM].support_mask ==
	       MTK_CCCI_FEAT_MUST_SUPPORT);
	assert((hs.hs2_res.announced_smem_mask & (1ULL << MTK_SMEM_USER_RAW_LWA)) == 0ULL);
	{
		u8 lwa_mask = 0, lwa_ver = 0;
		u32 lwa_len = 0, lwa_addr = 1U, lwa_sz = 1U;

		assert(find_smem_tlv(qenv.base.sent_smem, qenv.base.sent_smem_len,
				     MTK_CCCI_FT_LWA_SMEM, &lwa_mask, &lwa_ver,
				     &lwa_len, &lwa_addr, &lwa_sz));
		assert(lwa_mask == MTK_CCCI_FEAT_MUST_SUPPORT && lwa_ver == 0U &&
		       lwa_len == 8U && lwa_addr == 0U && lwa_sz == 0U);
	}
	assert(hs.hs2_cfg.ap_features[MTK_CCCI_FT_CCISM_SMEM].support_mask ==
	       MTK_CCCI_FEAT_MUST_SUPPORT);
	assert((hs.hs2_res.announced_smem_mask & (1ULL << MTK_SMEM_USER_CCISM_SCP)) != 0ULL);
	assert(hs.hs3.boot_ready_id == 0xabcdef01U);
	assert(memcmp(q0_buf, q0_snap, MTK_CCIF_GEN97_Q0_TOTAL_SIZE) == 0);

	/* Missing atag,boot keeps booting_start_id disabled and refuses HS2 */
	layout.has_booting_start_id = false;
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(hs.unknowns.missing_booting_start_id);

	free(q0_buf);
	free(q0_snap);

	/* Full 0x13 Q0..Q15 init_ccism + >16B HS3 packet via hs->ctrl_buf */
	layout.has_booting_start_id = true;
	q0_buf = calloc(1U, 0xB4400U);
	assert(q0_buf != NULL);
	memset(&qenv, 0, sizeof(qenv));
	qenv.base.now_ms = 2000ULL;
	qenv.base.hs1_advance_ms = 100ULL;
	qenv.base.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(qenv.base.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	qenv.q0_buf = q0_buf;
	qenv.q0_len = 0xB4400U;
	qenv.cursor = MTK_CCCI_RB_CURSOR_INIT;
	init_default_ops(&qenv.base, &ops);
	ops.priv = &qenv;
	ops.init_ccism = synth_init_ccism;
	ops.wait_ctrl_msg = synth_q0_wait_ctrl;

	/* Fail init_ccism aborts before wait_hs1 / send_hs2 */
	qenv.init_ccism_rc = -ENODATA;
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(qenv.init_ccism_calls == 1U && qenv.base.wait_hs1_calls == 0U &&
	       qenv.base.send_hs2_calls == 0U);

	/* Successful init_ccism + 64B HS3 response in Q0 */
	qenv.init_ccism_rc = 0;
	qenv.init_ccism_calls = 0;
	assert(synth_init_ccism(&qenv, &layout) == 0);
	q0_write_hs3_pkt_into_ring(q0_buf, 0U, 64U);
	ops.init_ccism = NULL; /* pre-initialized before release */
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs3_verified && hs.hs3.boot_ready_id == 0xabcdef01U);

	free(q0_buf);
}

struct synth_rpc_hs_env {
	struct synth_ccif_env base;
	u8 *smem_0x13;
	u32 q0_cursor;
	u32 q1_off;
	u32 q1_span;
	u32 q4_off;
	u32 q4_span;
	u16 tx_seq;
	u32 poll_calls;
	u32 step;
	bool inject_unsupported;
	u32 unsupported_op;
	bool inject_fs_peek;
	struct mtk_ccci_amms_drdi_state drdi_state;
	u8 drdi_img[4096];
	u8 drdi_smem[MTK_CCCI_RPC_AMMS_DRDI_SMEM_SIZE];
	u32 drdi_copy_calls;
};

static int synth_rpc_lookup_gpio(void *priv, const char *name, size_t len,
				 u32 *md_val)
{
	const char *mapped;
	char buf[64];

	(void)priv;
	if (!name || len == 0 || len >= sizeof(buf))
		return -EINVAL;
	memcpy(buf, name, len);
	buf[len] = '\0';
	mapped = mtk_ccci_rpc_map_gpio_name(buf, strlen(buf));
	if (mapped && strcmp(mapped, "GPIO_FDD_BAND_SUPPORT_DETECT_1ST_PIN") == 0) {
		*md_val = 183U;
		return 0;
	}
	if (strcmp(buf, "GPIO_SIM1_HOT_PLUG") == 0) {
		*md_val = 51U;
		return 0;
	}
	return -ENOENT;
}

static int synth_rpc_get_gpio_val(void *priv, u32 gpio_num, int *val_out)
{
	(void)priv;
	*val_out = (gpio_num == 183U) ? 1 : 0;
	return 0;
}

static int synth_rpc_lookup_eint(void *priv, const char *name, size_t len,
				 u32 type, int *val_out)
{
	struct mtk_ccci_rpc_sim_eint_attr attr;
	char buf[64];

	(void)priv;
	if (!name || len == 0 || len >= sizeof(buf))
		return MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
	memcpy(buf, name, len);
	buf[len] = '\0';
	if (strcmp(buf, "MD1_SIM1_HOT_PLUG_EINT") != 0)
		return MTK_CCCI_ERR_SIM_EINT_QUERY_STRING;
	memset(&attr, 0, sizeof(attr));
	attr.has_irq = true;
	attr.irq_num = 0U;
	attr.irq_flags = 8U;
	attr.has_debounce = true;
	attr.debounce_us = 10000U;
	attr.has_sockettype = true;
	attr.sockettype = 0U;
	attr.has_dedicated = true;
	attr.dedicated = 0U;
	attr.has_src_pin = true;
	attr.src_pin = 1U;
	return mtk_ccci_rpc_eint_attr_val(&attr, type, val_out);
}

static int synth_rpc_query_dtsi(void *priv, const char *name, u32 *val_out)
{
	(void)priv;
	if (strcmp(name, "mediatek,md_drdi_rf_set_idx") == 0) {
		*val_out = 0x0f0f0f0fU;
		return 0;
	}
	return -ENOENT;
}

static int synth_rpc_get_trng(void *priv, u32 *rnd_out)
{
	(void)priv;
	*rnd_out = 0x1234abcdU;
	return 0;
}

static int synth_rpc_copy_drdi_slice(void *priv, u32 src_off, u32 dst_off,
				     u32 len)
{
	struct synth_rpc_hs_env *renv = priv;

	renv->drdi_copy_calls++;
	if ((size_t)src_off + len > sizeof(renv->drdi_img) ||
	    (size_t)dst_off + len > sizeof(renv->drdi_smem))
		return -EINVAL;
	memcpy(renv->drdi_smem + dst_off, renv->drdi_img + src_off, len);
	return 0;
}

static int synth_rpc_handle_amms_drdi(
	void *priv, const u8 *req_buf, size_t req_len,
	u8 resp_buf[MTK_CCCI_RPC_AMMS_DRDI_RESP_SIZE], s32 *ret_val_out)
{
	struct synth_rpc_hs_env *renv = priv;
	const struct mtk_ccci_amms_drdi_copy_ops copy_ops = {
		.priv = renv,
		.copy_slice = synth_rpc_copy_drdi_slice,
	};

	return mtk_ccci_rpc_handle_amms_drdi(req_buf, req_len,
					     &renv->drdi_state, &copy_ops,
					     resp_buf, ret_val_out);
}

static void q1_write_rpc_req(u8 *q1_buf, u32 op_id, u16 seq,
			     const u8 *a0, u32 a0_len,
			     const u8 *a1, u32 a1_len,
			     const u8 *a2, u32 a2_len, u32 para_num)
{
	u8 pkt[256];
	size_t off = MTK_CCCI_RPC_HDR_SIZE;
	const u8 *ptrs[3] = { a0, a1, a2 };
	u32 lens[3] = { a0_len, a1_len, a2_len };
	u32 i;

	memset(pkt, 0, sizeof(pkt));
	for (i = 0; i < para_num && i < 3U; i++) {
		u32 aligned = (lens[i] + 3U) & ~3U;

		put_unaligned_le32(lens[i], pkt + off);
		off += 4U;
		if (lens[i] > 0 && ptrs[i])
			memcpy(pkt + off, ptrs[i], lens[i]);
		off += aligned;
	}
	write_ccci_hdr_le(pkt, 0U, (u32)off, MTK_CCCI_CH_RPC_RX, seq, true, 0U);
	put_unaligned_le32(op_id, pkt + 0x10);
	put_unaligned_le32(para_num, pkt + 0x14);

	{
		u32 rx_len = get_unaligned_le32(q1_buf + 0x10);
		u32 w = get_unaligned_le32(q1_buf + 0x0c);
		u32 padded = ((u32)off + 16U + 7U) & ~7U;

		assert(w + padded < rx_len);
		put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, q1_buf + 0x20 + w);
		put_unaligned_le32((u32)off, q1_buf + 0x20 + w + 4U);
		memcpy(q1_buf + 0x20 + w + 8U, pkt, off);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, q1_buf + 0x20 + w + padded - 8U);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, q1_buf + 0x20 + w + padded - 4U);
		put_unaligned_le32((w + padded) % rx_len, q1_buf + 0x0c);
	}
}

static int synth_poll_rpc(void *priv, u32 *handled_out, bool *fs_seen_out,
			  u32 *unhandled_op_out)
{
	struct synth_rpc_hs_env *renv = priv;
	const struct mtk_md1_rpc_env rpc_env = {
		.priv = renv,
		.lookup_gpio_num = synth_rpc_lookup_gpio,
		.get_gpio_val = synth_rpc_get_gpio_val,
		.lookup_eint_attr = synth_rpc_lookup_eint,
		.query_dtsi_u32 = synth_rpc_query_dtsi,
		.get_trng_u32 = synth_rpc_get_trng,
		.handle_amms_drdi = synth_rpc_handle_amms_drdi,
	};
	u8 req_buf[MTK_CCCI_RPC_MAX_BUF_SIZE];
	u8 rep_buf[MTK_CCCI_RPC_MAX_BUF_SIZE];
	u32 handled = 0;

	if (unhandled_op_out)
		*unhandled_op_out = 0U;
	renv->poll_calls++;
	for (;;) {
		struct mtk_ccci_rpc_req req;
		size_t req_len = 0, rep_len = 0;
		bool redact = false;
		int rc;

		rc = mtk_ccci_ringbuf_dequeue_rx(renv->smem_0x13 + renv->q1_off,
						 renv->q1_span, req_buf,
						 sizeof(req_buf), &req_len);
		if (rc == -EAGAIN)
			break;
		if (rc)
			return rc;
		rc = mtk_ccci_rpc_parse_req(req_buf, req_len, &req);
		if (rc)
			return rc;
		rc = mtk_md1_dispatch_rpc_req(&req, &rpc_env, &renv->tx_seq,
					      true, rep_buf, sizeof(rep_buf),
					      &rep_len, &redact);
		if (rc) {
			if (rc == -EOPNOTSUPP && unhandled_op_out)
				*unhandled_op_out = req.op_id;
			return rc;
		}
		if (req.op_id == MTK_CCCI_RPC_OP_TRNG)
			assert(redact);
		rc = mtk_ccci_ringbuf_enqueue_tx(renv->smem_0x13 + renv->q1_off,
						 renv->q1_span, rep_buf, rep_len);
		if (rc)
			return rc;
		handled++;
	}

	if (renv->inject_fs_peek) {
		struct mtk_ccci_ringbuf_info q4_info;

		assert(mtk_ccci_ringbuf_inspect_q(renv->smem_0x13 + renv->q4_off,
						  renv->q4_span, &q4_info) == 0);
		if (q4_info.rx_read != q4_info.rx_write)
			*fs_seen_out = true;
	}

	*handled_out = handled;
	return 0;
}

static int synth_rpc_wait_ctrl(void *priv, void *buf, size_t cap,
			       size_t *out_len, u32 timeout_ms)
{
	struct synth_rpc_hs_env *renv = priv;
	u8 *q1_buf = renv->smem_0x13 + renv->q1_off;
	u32 q1_rx_len = get_unaligned_le32(q1_buf + 0x10);
	u32 q1_tx_read, q1_tx_write;
	u8 tmp[256];
	size_t tmp_len = 0;
	u32 cursor = 0;

	(void)timeout_ms;
	renv->base.now_ms += 20ULL;
	if (renv->step == 0U) {
		/* Synthetic MD1 verifies Q1 TX reply for 56B GPIO_SIM1_HOT_PLUG, then sends EINT + TRNG */
		q1_tx_read = get_unaligned_le32(q1_buf + 0x14);
		q1_tx_write = get_unaligned_le32(q1_buf + 0x18);
		assert(q1_tx_write > q1_tx_read);
		/* Verify 1st TX reply (op=0xFFFF4002, ch=33, assert=1, seq=0, val=51) */
		assert(get_unaligned_le32(q1_buf + 0x20 + q1_rx_len) == MTK_CCCI_RB_PKT_HDR_MAGIC);
		tmp_len = get_unaligned_le32(q1_buf + 0x20 + q1_rx_len + 4U);
		assert(tmp_len == 40U);
		memcpy(tmp, q1_buf + 0x20 + q1_rx_len + 8U, tmp_len);
		assert((get_unaligned_le32(tmp + 0x08) & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_RPC_TX);
		assert((get_unaligned_le32(tmp + 0x08) & MTK_CCCI_HDR_ASSERT_BIT) != 0U);
		assert(get_unaligned_le32(tmp + 0x10) == (MTK_CCCI_RPC_API_RESP_ID | MTK_CCCI_RPC_OP_GET_GPIO_NUM));
		assert(get_unaligned_le32(tmp + 0x1c) == 51U);

		if (renv->inject_unsupported) {
			const u8 prop[] = "ro.vendor.md.test";
			u32 op = renv->unsupported_op ? renv->unsupported_op :
				 MTK_CCCI_RPC_OP_QUERY_AP_SYS_PROP;

			q1_write_rpc_req(q1_buf, op, 1U,
					 prop, sizeof(prop), NULL, 0, NULL, 0, 1U);
			renv->step = 1U;
			return -EAGAIN;
		}

		{
			const u8 eint_name[] = "MD1_SIM1_HOT_PLUG_EINT";
			u8 nlen[4], qtype[4], trng_arg[4];
			u8 drdi_init[MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE];
			u8 drdi_copy[MTK_CCCI_RPC_AMMS_DRDI_REQ_SIZE];

			put_unaligned_le32(sizeof(eint_name), nlen);
			put_unaligned_le32(MTK_CCCI_SIM_EINT_DEBOUNCE, qtype);
			put_unaligned_le32(MTK_CCCI_RPC_TRNG_MAGIC, trng_arg);
			memset(drdi_init, 0, sizeof(drdi_init));
			drdi_init[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_INIT;
			drdi_init[1] = 4U;
			drdi_init[4] = MTK_CCCI_RPC_AMMS_DRDI_INIT_VER;
			drdi_init[5] = 1U;
			put_unaligned_le32(0x100U, drdi_init + 8U);
			put_unaligned_le32(0x80U, drdi_init + 12U);

			memset(drdi_copy, 0, sizeof(drdi_copy));
			drdi_copy[0] = MTK_CCCI_RPC_AMMS_DRDI_CMD_COPY;
			drdi_copy[1] = 5U;
			drdi_copy[4] = MTK_CCCI_RPC_AMMS_DRDI_COPY_LAST;
			put_unaligned_le32(0x100U, drdi_copy + 8U);
			put_unaligned_le32(0x20U, drdi_copy + 12U);
			put_unaligned_le32(0x80U, drdi_copy + 16U);

			q1_write_rpc_req(q1_buf, MTK_CCCI_RPC_OP_GET_EINT_ATTR, 1U,
					 eint_name, sizeof(eint_name), nlen, 4U, qtype, 4U, 3U);
			q1_write_rpc_req(q1_buf, MTK_CCCI_RPC_OP_TRNG, 2U,
					 trng_arg, 4U, NULL, 0, NULL, 0, 1U);
			q1_write_rpc_req(q1_buf, MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL, 3U,
					 drdi_init, sizeof(drdi_init), NULL, 0, NULL, 0, 1U);
			q1_write_rpc_req(q1_buf, MTK_CCCI_RPC_OP_AMMS_DRDI_CTRL, 4U,
					 drdi_copy, sizeof(drdi_copy), NULL, 0, NULL, 0, 1U);
		}
		renv->step = 1U;
		return -EAGAIN;
	}

	if (renv->step == 1U) {
		/* Synthetic MD1 verifies Q1 TX replies arrived, then sends HS3 in Q0 */
		q0_write_hs3_pkt_into_ring(renv->smem_0x13, 0U, 16U);
		renv->step = 2U;
	}

	cursor = renv->q0_cursor;
	{
		int rc = mtk_ccci_q0_ringbuf_dequeue_ro(renv->smem_0x13,
							MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
							&cursor, buf, cap, out_len);
		if (rc == 0)
			renv->q0_cursor = cursor;
		return rc;
	}
}

static void test_q1_rpc_to_hs3(void)
{
	u8 tag_buf[2048];
	u8 atag_boot[16];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_rpc_hs_env renv;
	struct mtk_md1_ccif_ops ops;
	u8 *smem_0x13;
	u32 total_bytes = 0, q1_rx = 0, q1_tx = 0, q4_rx = 0, q4_tx = 0;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	put_unaligned_le32(16U, atag_boot + 0U);
	put_unaligned_le32(MD1_ATAG_BOOT_MAGIC, atag_boot + 4U);
	put_unaligned_le32(0U, atag_boot + 8U);
	put_unaligned_le32(2U, atag_boot + 12U);
	mtk_md1_apply_dt_and_gen97_defaults(atag_boot, sizeof(atag_boot), &layout);
	layout.has_unix_time = true;
	layout.unix_sec = 1797535200ULL;
	layout.has_random_seed = true;
	layout.random_seed = 0x13572468U;

	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;

	smem_0x13 = calloc(1U, 0xB4400U);
	assert(smem_0x13 != NULL);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(smem_0x13, 0xB4400U, false,
						 &total_bytes) == 0);

	memset(&renv, 0, sizeof(renv));
	renv.drdi_state.ready = true;
	renv.drdi_state.drdi_img_size = sizeof(renv.drdi_img);
	renv.drdi_state.smem_size = sizeof(renv.drdi_smem);
	renv.drdi_state.copy_state = -1;
	{
		size_t k;

		for (k = 0; k < sizeof(renv.drdi_img); k++)
			renv.drdi_img[k] = (u8)((k ^ 0x5aU) & 0xffU);
	}
	assert(mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_RPC_Q_IDX, false,
					       &renv.q1_off, &q1_rx, &q1_tx) == 0);
	assert(mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_FS_Q_IDX, false,
					       &renv.q4_off, &q4_rx, &q4_tx) == 0);
	renv.q1_span = MTK_CCCI_RINGBUF_CTL_LEN + q1_rx + q1_tx;
	renv.q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;
	renv.smem_0x13 = smem_0x13;
	renv.q0_cursor = MTK_CCCI_RB_CURSOR_INIT;
	renv.base.now_ms = 1000ULL;
	renv.base.hs1_advance_ms = 100ULL;
	renv.base.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(renv.base.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);

	/* Seed initial 56B Q1 CCCI_RPC_RX request (GPIO_SIM1_HOT_PLUG) */
	{
		const u8 gname[] = "GPIO_SIM1_HOT_PLUG";
		u8 glen[4];

		put_unaligned_le32(sizeof(gname), glen);
		q1_write_rpc_req(smem_0x13 + renv.q1_off,
				 MTK_CCCI_RPC_OP_GET_GPIO_NUM, 0U,
				 gname, sizeof(gname), glen, 4U, NULL, 0, 2U);
	}

	init_default_ops(&renv.base, &ops);
	ops.priv = &renv;
	ops.poll_rpc = synth_poll_rpc;
	ops.wait_ctrl_msg = synth_rpc_wait_ctrl;

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs3_verified && hs.fsm.state == MTK_CCCI_HS_READY);
	assert(hs.rpc_handled_cnt == 5U && renv.tx_seq == 5U);
	assert(!hs.rpc_unhandled && !hs.fs_req_observed);
	assert(renv.drdi_copy_calls == 1U);
	assert(memcmp(renv.drdi_smem + 0x20U, renv.drdi_img + 0x100U, 0x80U) == 0);

	/* Unsupported opcodes abort cleanly and record numeric op key only */
	{
		static const u32 unimpl_ops[] = {
			MTK_CCCI_RPC_OP_GET_ADC_NUM,
			MTK_CCCI_RPC_OP_GET_ADC_VAL,
			MTK_CCCI_RPC_OP_GET_RF_CLK_BUF,
			MTK_CCCI_RPC_OP_GET_GPIO_ADC,
			MTK_CCCI_RPC_OP_USIM2NFC,
			MTK_CCCI_RPC_OP_DSP_EMI_MPU,
			MTK_CCCI_RPC_OP_QUERY_AP_SYS_PROP,
			MTK_CCCI_RPC_OP_SAR_TABLE_IDX,
			MTK_CCCI_RPC_OP_EFUSE_BLOWING,
			MTK_CCCI_RPC_OP_SAVE_MD_CAPID,
			0x4099U,
		};
		size_t u_idx;

		for (u_idx = 0; u_idx < sizeof(unimpl_ops) / sizeof(unimpl_ops[0]); u_idx++) {
			assert(mtk_ccci_ccism_ringbuf_init_gen97(smem_0x13, 0xB4400U, false,
								 &total_bytes) == 0);
			renv.step = 0U;
			renv.tx_seq = 0U;
			renv.q0_cursor = MTK_CCCI_RB_CURSOR_INIT;
			renv.inject_unsupported = true;
			renv.unsupported_op = unimpl_ops[u_idx];
			{
				const u8 gname[] = "GPIO_SIM1_HOT_PLUG";
				u8 glen[4];

				put_unaligned_le32(sizeof(gname), glen);
				q1_write_rpc_req(smem_0x13 + renv.q1_off,
						 MTK_CCCI_RPC_OP_GET_GPIO_NUM, 0U,
						 gname, sizeof(gname), glen, 4U, NULL, 0, 2U);
			}
			assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EOPNOTSUPP);
			assert(hs.rpc_unhandled && hs.rpc_handled_cnt == 1U);
			assert(hs.last_rpc_op == unimpl_ops[u_idx]);
			assert(hs.rpc_unhandled_op_cnt == 1U);
			assert(hs.rpc_unhandled_ops[0] == unimpl_ops[u_idx]);
		}
	}

	free(smem_0x13);
}

struct synth_fs_file {
	const char *path;
	const u8 *data;
	size_t size;
	u32 mode;
};

struct synth_fs_handle {
	bool active;
	size_t file_idx;
	size_t pos;
};

struct synth_fs_hs_env {
	struct synth_ccif_env base;
	struct mtk_ccci_scratch_fs *scratch;
	u8 *smem_0x13;
	u32 q0_cursor;
	u32 q4_off;
	u32 q4_span;
	u16 tx_seq;
	u32 step;
	u32 open_ro_calls;
	u32 get_attr_calls;
	u32 disk_info_calls;
	u32 denied_cnt;
	u32 log_cnt;
	u32 log_ops[80];
	int log_statuses[80];
	const char *log_classes[80];
	bool deny_mode;
	struct synth_fs_file files[2];
	struct synth_fs_handle handles[8];
};

static int synth_fs_open_ro(void *priv, const char *host_path, u32 flags,
			    s32 *handle_out)
{
	struct synth_fs_hs_env *fenv = priv;
	size_t i;

	(void)flags;
	fenv->open_ro_calls++;
	for (i = 0; i < 2U; i++) {
		if (fenv->files[i].path &&
		    strcmp(fenv->files[i].path, host_path) == 0) {
			size_t h;

			for (h = 1U; h < 8U; h++) {
				if (!fenv->handles[h].active) {
					fenv->handles[h].active = true;
					fenv->handles[h].file_idx = i;
					fenv->handles[h].pos = 0U;
					*handle_out = (s32)h;
					return MTK_CCCI_FS_NO_ERROR;
				}
			}
			*handle_out = MTK_CCCI_FS_TOO_MANY_FILES;
			return MTK_CCCI_FS_TOO_MANY_FILES;
		}
	}
	*handle_out = MTK_CCCI_FS_FILE_NOT_FOUND;
	return MTK_CCCI_FS_FILE_NOT_FOUND;
}

static int synth_fs_get_size(void *priv, u32 handle, u32 *size_out)
{
	struct synth_fs_hs_env *fenv = priv;

	if (handle == 0U || handle >= 8U || !fenv->handles[handle].active) {
		*size_out = 0U;
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}
	*size_out = (u32)fenv->files[fenv->handles[handle].file_idx].size;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_fs_seek(void *priv, u32 handle, s32 offset, u32 whence,
			 s32 *pos_out)
{
	struct synth_fs_hs_env *fenv = priv;
	size_t sz, cur, target;

	if (handle == 0U || handle >= 8U || !fenv->handles[handle].active) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}
	sz = fenv->files[fenv->handles[handle].file_idx].size;
	cur = fenv->handles[handle].pos;
	if (whence == MTK_CCCI_FS_SEEK_SET) {
		if (offset < 0)
			return (*pos_out = MTK_CCCI_FS_INVALID_FILE_POS);
		target = (size_t)offset;
	} else if (whence == MTK_CCCI_FS_SEEK_CUR) {
		if (offset < 0 && (size_t)(-offset) > cur)
			return (*pos_out = MTK_CCCI_FS_INVALID_FILE_POS);
		target = (size_t)((s32)cur + offset);
	} else if (whence == MTK_CCCI_FS_SEEK_END) {
		if (offset < 0 && (size_t)(-offset) > sz)
			return (*pos_out = MTK_CCCI_FS_INVALID_FILE_POS);
		target = (size_t)((s32)sz + offset);
	} else {
		*pos_out = MTK_CCCI_FS_PARAM_ERROR;
		return MTK_CCCI_FS_PARAM_ERROR;
	}
	if (target > sz)
		return (*pos_out = MTK_CCCI_FS_INVALID_FILE_POS);
	fenv->handles[handle].pos = target;
	*pos_out = (s32)target;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_fs_read(void *priv, u32 handle, u8 *buf, u32 len,
			 u32 *read_out)
{
	struct synth_fs_hs_env *fenv = priv;
	const struct synth_fs_file *f;
	size_t avail, take;

	if (handle == 0U || handle >= 8U || !fenv->handles[handle].active) {
		*read_out = 0U;
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	}
	f = &fenv->files[fenv->handles[handle].file_idx];
	avail = f->size - fenv->handles[handle].pos;
	take = avail < len ? avail : len;
	if (take > 0U)
		memcpy(buf, f->data + fenv->handles[handle].pos, take);
	fenv->handles[handle].pos += take;
	*read_out = (u32)take;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_fs_close(void *priv, u32 handle)
{
	struct synth_fs_hs_env *fenv = priv;

	if (handle == 0U || handle >= 8U || !fenv->handles[handle].active)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	fenv->handles[handle].active = false;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_fs_close_all(void *priv)
{
	struct synth_fs_hs_env *fenv = priv;
	size_t h;

	for (h = 1U; h < 8U; h++)
		fenv->handles[h].active = false;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_fs_get_attributes(void *priv, const char *host_path)
{
	struct synth_fs_hs_env *fenv = priv;
	size_t i;

	fenv->get_attr_calls++;
	for (i = 0; i < 2U; i++) {
		if (fenv->files[i].path &&
		    strcmp(fenv->files[i].path, host_path) == 0)
			return mtk_ccci_fs_attr_from_mode(fenv->files[i].mode);
	}
	return MTK_CCCI_FS_FILE_NOT_FOUND;
}

static int synth_fs_get_disk_info(void *priv, const char *host_root,
				  char drive_letter, u32 flags,
				  struct mtk_ccci_fs_disk_facts *facts_out)
{
	struct synth_fs_hs_env *fenv = priv;

	(void)flags;
	fenv->disk_info_calls++;
	if (drive_letter == 'W' &&
	    strcmp(host_root, "/vendor/firmware") == 0) {
		facts_out->drive_letter = 'W';
		facts_out->write_protect = true;
		facts_out->block_size = 4096U;
		facts_out->total_blocks = 8192ULL;
		facts_out->free_blocks = 4096ULL;
		return MTK_CCCI_FS_NO_ERROR;
	}
	return MTK_CCCI_FS_DRIVE_NOT_FOUND;
}

static void q4_write_fs_req(u8 *q4_buf, u32 op_id, u16 seq,
			    const void *a0, u32 a0_len,
			    const void *a1, u32 a1_len,
			    const void *a2, u32 a2_len, u32 argc)
{
	u8 pkt[512];
	size_t off = MTK_CCCI_FS_HDR_SIZE;
	const void *ptrs[3] = { a0, a1, a2 };
	u32 lens[3] = { a0_len, a1_len, a2_len };
	u32 i;

	memset(pkt, 0, sizeof(pkt));
	for (i = 0; i < argc && i < 3U; i++) {
		u32 aligned = (lens[i] + 3U) & ~3U;

		put_unaligned_le32(lens[i], pkt + off);
		off += 4U;
		if (lens[i] > 0 && ptrs[i])
			memcpy(pkt + off, ptrs[i], lens[i]);
		off += aligned;
	}
	write_ccci_hdr_le(pkt, 0U, (u32)off, MTK_CCCI_CH_FS_RX, seq, true, 0U);
	put_unaligned_le32(op_id, pkt + 0x10);
	put_unaligned_le32(argc, pkt + 0x14);

	{
		u32 rx_len = get_unaligned_le32(q4_buf + 0x10);
		u32 w = get_unaligned_le32(q4_buf + 0x0c);
		u32 padded = ((u32)off + 16U + 7U) & ~7U;

		assert(w + padded < rx_len);
		put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, q4_buf + 0x20 + w);
		put_unaligned_le32((u32)off, q4_buf + 0x20 + w + 4U);
		memcpy(q4_buf + 0x20 + w + 8U, pkt, off);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, q4_buf + 0x20 + w + padded - 8U);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, q4_buf + 0x20 + w + padded - 4U);
		put_unaligned_le32((w + padded) % rx_len, q4_buf + 0x0c);
	}
}

static size_t encode_ascii_utf16le(const char *s, u8 *out, size_t cap)
{
	size_t i = 0;

	while (s[i] != '\0') {
		assert((i + 2U) * 2U <= cap);
		out[i * 2U] = (u8)s[i];
		out[i * 2U + 1U] = 0U;
		i++;
	}
	out[i * 2U] = 0U;
	out[i * 2U + 1U] = 0U;
	return (i + 1U) * 2U;
}

static size_t q4_pop_tx_pkt(u8 *q4_buf, u8 *out_pkt, size_t cap)
{
	u32 rx_len = get_unaligned_le32(q4_buf + 0x10);
	u32 tx_read = get_unaligned_le32(q4_buf + 0x14);
	u32 tx_write = get_unaligned_le32(q4_buf + 0x18);
	u32 tx_len = get_unaligned_le32(q4_buf + 0x1c);
	u8 *tx_base = q4_buf + 0x20 + rx_len;
	u32 pkt_len, aligned;

	assert(tx_read != tx_write);
	assert(get_unaligned_le32(tx_base + tx_read) == MTK_CCCI_RB_PKT_HDR_MAGIC);
	pkt_len = get_unaligned_le32(tx_base + tx_read + 4U);
	assert(pkt_len <= cap);
	memcpy(out_pkt, tx_base + tx_read + 8U, pkt_len);
	aligned = (pkt_len + 3U) & ~3U;
	tx_read = (tx_read + 8U + aligned + 8U) % tx_len;
	put_unaligned_le32(tx_read, q4_buf + 0x14);
	return pkt_len;
}

static int synth_poll_fs(void *priv, u32 *handled_out, bool *policy_stop_out)
{
	struct synth_fs_hs_env *fenv = priv;
	const struct mtk_md1_fs_env fs_env = {
		.priv = fenv,
		.scratch = fenv->scratch,
		.open_ro = synth_fs_open_ro,
		.get_size = synth_fs_get_size,
		.seek = synth_fs_seek,
		.read = synth_fs_read,
		.close = synth_fs_close,
		.close_all = synth_fs_close_all,
		.get_attributes = synth_fs_get_attributes,
		.get_disk_info = synth_fs_get_disk_info,
	};
	u8 req_buf[MTK_CCCI_FS_MAX_BUF_SIZE];
	u8 read_scratch[MTK_CCCI_FS_MAX_READ_CHUNK];
	u8 rep_buf[MTK_CCCI_FS_MAX_BUF_SIZE];
	u32 handled = 0U;

	*handled_out = 0U;
	*policy_stop_out = false;

	for (;;) {
		struct mtk_ccci_fs_req req;
		const char *path_class = NULL;
		size_t req_len = 0U, rep_len = 0U;
		int fs_status = 0;
		bool denied = false;
		int rc;

		rc = mtk_ccci_ringbuf_dequeue_rx(fenv->smem_0x13 + fenv->q4_off,
						 fenv->q4_span, req_buf,
						 sizeof(req_buf), &req_len);
		if (rc == -EAGAIN)
			break;
		if (rc)
			return rc;
		rc = mtk_ccci_fs_parse_req(req_buf, req_len, &req);
		if (rc)
			return rc;
		rc = mtk_md1_dispatch_fs_req(&req, &fs_env, fenv->tx_seq,
					     true, read_scratch,
					     sizeof(read_scratch),
					     rep_buf, sizeof(rep_buf),
					     &rep_len, &fs_status, &denied,
					     &path_class);
		if (rc)
			return rc;
		assert(path_class != NULL);
		assert(strchr(path_class, '/') == NULL);
		assert(strchr(path_class, '\\') == NULL);
		if (fenv->log_cnt < 80U) {
			fenv->log_ops[fenv->log_cnt] = req.op_id;
			fenv->log_statuses[fenv->log_cnt] = fs_status;
			fenv->log_classes[fenv->log_cnt] = path_class;
			fenv->log_cnt++;
		}
		{
			u8 frag_buf[20U + MTK_CCCI_FS_MAX_PKT_SIZE];
			u32 tx_off = 0U;
			size_t frag_len = 0U;
			int frag_more;

			do {
				frag_more = mtk_ccci_fs_next_tx_frag(
					rep_buf, rep_len, &tx_off,
					&fenv->tx_seq, frag_buf,
					sizeof(frag_buf), &frag_len);
				if (frag_more < 0)
					return frag_more;
				rc = mtk_ccci_ringbuf_enqueue_tx(
					fenv->smem_0x13 + fenv->q4_off,
					fenv->q4_span, frag_buf, frag_len);
				if (rc)
					return rc;
			} while (frag_more > 0);
		}
		handled++;
		if (denied) {
			fenv->denied_cnt++;
			if (fenv->denied_cnt >= MD1_FS_MAX_DENIED_PKTS) {
				*policy_stop_out = true;
				break;
			}
		}
	}

	*handled_out = handled;
	return 0;
}

static int synth_fs_wait_ctrl(void *priv, void *buf, size_t cap,
			      size_t *out_len, u32 timeout_ms)
{
	struct synth_fs_hs_env *fenv = priv;
	u8 *q4_buf = fenv->smem_0x13 + fenv->q4_off;
	u8 tx_pkt[512];
	size_t tx_len;
	u32 cursor = 0U;

	(void)timeout_ms;
	fenv->base.now_ms += 5000ULL;

	if (!fenv->deny_mode) {
		u8 hword[4], offw[4], whw[4], rlenw[4];

		if (fenv->step == 0U) {
			u8 wp[128], fl[4];
			size_t wp_len;

			/* Verify 3 GETATTRIBUTES replies (RO T:, RW-perm W:, missing W:) -> send OPEN(T:) */
			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETATTRIBUTES));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_ATTR_READ_ONLY);

			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETATTRIBUTES));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == 0);

			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETATTRIBUTES));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_FILE_NOT_FOUND);

			wp_len = encode_ascii_utf16le("T:\\config\\mcfg_ro.xml", wp, sizeof(wp));
			assert(MTK_CCCI_FS_HDR_SIZE + 4U + wp_len + 8U == 80U);
			put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_OPEN, 3U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			fenv->step = 1U;
			return -EAGAIN;
		}
		if (fenv->step == 1U) {
			/* Verify OPEN reply -> send GETFILESIZE(1) */
			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert((get_unaligned_le32(tx_pkt + 0x08) & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_OPEN));
			assert(get_unaligned_le32(tx_pkt + 0x1c) == 1U);

			put_unaligned_le32(1U, hword);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETFILESIZE, 4U,
					hword, 4U, NULL, 0U, NULL, 0U, 1U);
			fenv->step = 2U;
			return -EAGAIN;
		}
		if (fenv->step == 2U) {
			/* Verify GETFILESIZE(13) -> send SEEK(1, 4, SET) + READ(1, 16) */
			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 40U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETFILESIZE));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == 0);
			assert(get_unaligned_le32(tx_pkt + 0x24) == 13U);

			put_unaligned_le32(1U, hword);
			put_unaligned_le32(4U, offw);
			put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, whw);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_SEEK, 5U,
					hword, 4U, offw, 4U, whw, 4U, 3U);
			put_unaligned_le32(16U, rlenw);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_READ, 6U,
					hword, 4U, rlenw, 4U, NULL, 0U, 2U);
			fenv->step = 3U;
			return -EAGAIN;
		}
		if (fenv->step == 3U) {
			u8 wp[64], fl[4];
			size_t wp_len;

			/* Verify SEEK(pos=4) + READ(9, "55_CFG_OK") -> send CLOSE(1) + GETDISKINFO(W:) */
			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_SEEK));
			assert(get_unaligned_le32(tx_pkt + 0x1c) == 4U);

			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 56U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_READ));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == 0);
			assert(get_unaligned_le32(tx_pkt + 0x24) == 9U);
			assert(memcmp(tx_pkt + 0x2c, "55_CFG_OK", 9U) == 0);

			put_unaligned_le32(1U, hword);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_CLOSE, 7U,
					hword, 4U, NULL, 0U, NULL, 0U, 1U);
			wp_len = encode_ascii_utf16le("W:\\", wp, sizeof(wp));
			put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETDISKINFO, 8U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			fenv->step = 4U;
			return -EAGAIN;
		}
		if (fenv->step == 4U) {
			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CLOSE));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == 0);

			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 120U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETDISKINFO));
			assert(get_unaligned_le32(tx_pkt + 0x14) == 2U);
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == 0);
			assert(get_unaligned_le32(tx_pkt + 0x20) == MTK_CCCI_FS_DISKINFO_SIZE);
			assert(tx_pkt[0x24 + 0x18] == (u8)'W');
			assert(tx_pkt[0x24 + 0x19] == 1U);
			assert(get_unaligned_le32(tx_pkt + 0x24 + 0x1c) == 0U);
			assert(get_unaligned_le32(tx_pkt + 0x24 + 0x30) == 512U);
			assert(get_unaligned_le32(tx_pkt + 0x24 + 0x34) == 8U);
			assert(get_unaligned_le32(tx_pkt + 0x24 + 0x38) == 8192U);
			assert(get_unaligned_le32(tx_pkt + 0x24 + 0x40) == 4096U);

			/* Step >= 6x5000ms total (>30000ms) only passes because FS_IN/FS_OUT extended deadline */
			q0_write_hs3_pkt_into_ring(fenv->smem_0x13, 0U, 16U);
			fenv->step = 5U;
		}
	} else {
		/* Policy-deny sequence covering sensitive roots & GETATTRIBUTES */
		if (fenv->step == 0U) {
			static const char *const sens_attr_paths[] = {
				"Z:\\NVRAM\\NVD\\MP0B_001",
				"X:\\protect_f\\md\\item",
				"Y:\\protect_s\\md\\item",
				"V:\\md_cmn\\item",
				"U:\\mdlpm.cfg",
				"S:\\nvcfg\\item",
				"W:\\WIFI_NVRAM.bin",
				"T:\\..\\nvdata\\x",
				"P:\\other\\cfg.bin",
			};
			u8 wp[128], fl[4], d1[8];
			size_t wp_len;
			u32 k, sent = 1U;

			tx_len = q4_pop_tx_pkt(q4_buf, tx_pkt, sizeof(tx_pkt));
			assert(tx_len == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_OPEN));
			assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_ACCESS_DENIED);

			/* WRITE -> READ_ONLY_ERROR (-45) */
			put_unaligned_le32(1U, d1);
			put_unaligned_le32(4U, d1 + 4U);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_WRITE, 1U,
					d1, 4U, d1 + 4U, 4U, d1, 4U, 3U);
			sent++;
			/* DELETE -> READ_ONLY_ERROR (-45) */
			wp_len = encode_ascii_utf16le("T:\\config\\modem_cfg.xml", wp, sizeof(wp));
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_DELETE, 2U,
					wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);
			sent++;
			/* CMPT_READ -> ACCESS_DENIED (-16) */
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_CMPT_READ, 3U,
					wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);
			sent++;
			/* OPEN(T:, RW=0) -> ACCESS_DENIED (-16) */
			put_unaligned_le32(0U, fl);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_OPEN, 4U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			sent++;
			/* OPEN(W:\WIFI_NVRAM.bin, RO) -> ACCESS_DENIED (-16) */
			wp_len = encode_ascii_utf16le("W:\\WIFI_NVRAM.bin", wp, sizeof(wp));
			put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_OPEN, 5U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			sent++;
			/* GETDISKINFO(Z:) -> ACCESS_DENIED (-16) + 84 zero bytes */
			wp_len = encode_ascii_utf16le("Z:\\", wp, sizeof(wp));
			put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETDISKINFO, 6U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			sent++;
			/* GETDISKINFO(C:) -> DRIVE_NOT_FOUND (-4) + 84 zero bytes */
			wp_len = encode_ascii_utf16le("C:", wp, sizeof(wp));
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETDISKINFO, 7U,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);
			sent++;
			/* GETATTRIBUTES on every sensitive root, token, traversal, unknown drive */
			for (k = 0; k < (sizeof(sens_attr_paths) / sizeof(sens_attr_paths[0])); k++) {
				wp_len = encode_ascii_utf16le(sens_attr_paths[k], wp, sizeof(wp));
				q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETATTRIBUTES, (u16)(8U + k),
						wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);
				sent++;
			}
			/* GETATTRIBUTES(T:\cfg) without NUL -> INVALID_FILENAME (-3) */
			wp_len = encode_ascii_utf16le("T:\\cfg", wp, sizeof(wp));
			q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_GETATTRIBUTES, 17U,
					wp, (u32)(wp_len - 2U), NULL, 0U, NULL, 0U, 1U);
			sent++;
			/* Pad remaining denials up to MD1_FS_MAX_DENIED_PKTS */
			while (sent < MD1_FS_MAX_DENIED_PKTS) {
				q4_write_fs_req(q4_buf, MTK_CCCI_FS_OP_WRITE, (u16)sent,
						d1, 4U, d1 + 4U, 4U, d1, 4U, 3U);
				sent++;
			}
			fenv->step = 1U;
			return -EAGAIN;
		}
	}

	cursor = fenv->q0_cursor;
	{
		int rc = mtk_ccci_q0_ringbuf_dequeue_ro(fenv->smem_0x13,
							MTK_CCIF_GEN97_Q0_TOTAL_SIZE,
							&cursor, buf, cap, out_len);
		if (rc == 0)
			fenv->q0_cursor = cursor;
		return rc;
	}
}

static void init_synth_fs_env(struct synth_fs_hs_env *fenv, u8 *smem_0x13,
			      struct mtk_md1_lk_layout *layout, u8 *feats)
{
	u8 tag_buf[2048], atag_boot[16];
	u32 total_bytes = 0, q4_rx = 0, q4_tx = 0;

	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, layout) == 0);
	put_unaligned_le32(16U, atag_boot + 0U);
	put_unaligned_le32(MD1_ATAG_BOOT_MAGIC, atag_boot + 4U);
	put_unaligned_le32(0U, atag_boot + 8U);
	put_unaligned_le32(2U, atag_boot + 12U);
	mtk_md1_apply_dt_and_gen97_defaults(atag_boot, sizeof(atag_boot), layout);
	layout->has_unix_time = true;
	layout->unix_sec = 1797535200ULL;
	layout->has_random_seed = true;
	layout->random_seed = 0x13572468U;

	memset(feats, 0, MTK_CCCI_FEATURE_COUNT);
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;

	assert(mtk_ccci_ccism_ringbuf_init_gen97(smem_0x13, 0xB4400U, false,
						 &total_bytes) == 0);
	memset(fenv, 0, sizeof(*fenv));
	assert(mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_FS_Q_IDX, false,
					       &fenv->q4_off, &q4_rx, &q4_tx) == 0);
	fenv->q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;
	fenv->smem_0x13 = smem_0x13;
	fenv->q0_cursor = MTK_CCCI_RB_CURSOR_INIT;
	fenv->base.now_ms = 1000ULL;
	fenv->base.hs1_advance_ms = 100ULL;
	fenv->base.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(fenv->base.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
}

static void test_q4_fs_ro_to_hs3(void)
{
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_fs_hs_env fenv;
	struct mtk_md1_ccif_ops ops;
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	u8 *smem_0x13 = calloc(1U, 0xB4400U);
	static const u8 cfg_bytes[] = "MT6855_CFG_OK";
	static const u8 wmt_bytes[] = "WMT";
	u8 wp[128];
	size_t wp_len;

	assert(smem_0x13 != NULL);
	init_synth_fs_env(&fenv, smem_0x13, &layout, feats);
	fenv.files[0].path = "/vendor/etc/mdota/config/mcfg_ro.xml";
	fenv.files[0].data = cfg_bytes;
	fenv.files[0].size = 13U;
	fenv.files[0].mode = 0100444U;
	fenv.files[1].path = "/vendor/firmware/WMT_SOC.cfg";
	fenv.files[1].data = wmt_bytes;
	fenv.files[1].size = 3U;
	fenv.files[1].mode = 0100644U;

	/* Start with 3 GETATTRIBUTES requests (RO T:, RW-perm W:, missing W:) */
	wp_len = encode_ascii_utf16le("T:\\config\\mcfg_ro.xml", wp, sizeof(wp));
	q4_write_fs_req(smem_0x13 + fenv.q4_off, MTK_CCCI_FS_OP_GETATTRIBUTES, 0U,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);
	wp_len = encode_ascii_utf16le("W:\\WMT_SOC.cfg", wp, sizeof(wp));
	q4_write_fs_req(smem_0x13 + fenv.q4_off, MTK_CCCI_FS_OP_GETATTRIBUTES, 1U,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);
	wp_len = encode_ascii_utf16le("W:\\missing_cfg.bin", wp, sizeof(wp));
	q4_write_fs_req(smem_0x13 + fenv.q4_off, MTK_CCCI_FS_OP_GETATTRIBUTES, 2U,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, 1U);

	init_default_ops(&fenv.base, &ops);
	ops.boot_timeout_ms = MTK_CCCI_BOOT_TIMEOUT_MS;
	ops.priv = &fenv;
	ops.poll_fs = synth_poll_fs;
	ops.wait_ctrl_msg = synth_fs_wait_ctrl;

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs3_verified && hs.fsm.state == MTK_CCCI_HS_READY);
	assert(hs.fs_req_observed && hs.fs_handled_cnt == 9U);
	assert(!hs.fs_unhandled && !hs.fs_policy_stopped);
	assert(fenv.get_attr_calls == 3U && fenv.open_ro_calls == 1U &&
	       fenv.disk_info_calls == 1U && fenv.denied_cnt == 0U);
	assert(fenv.log_cnt == 9U);
	assert(fenv.log_ops[0] == MTK_CCCI_FS_OP_GETATTRIBUTES &&
	       fenv.log_statuses[0] == MTK_CCCI_FS_ATTR_READ_ONLY &&
	       strcmp(fenv.log_classes[0], "allowed-ro:mdota") == 0);
	assert(fenv.log_ops[1] == MTK_CCCI_FS_OP_GETATTRIBUTES &&
	       fenv.log_statuses[1] == 0 &&
	       strcmp(fenv.log_classes[1], "allowed-ro:firmware") == 0);
	assert(fenv.log_ops[2] == MTK_CCCI_FS_OP_GETATTRIBUTES &&
	       fenv.log_statuses[2] == MTK_CCCI_FS_FILE_NOT_FOUND &&
	       strcmp(fenv.log_classes[2], "allowed-ro:firmware") == 0);
	assert(fenv.log_ops[8] == MTK_CCCI_FS_OP_GETDISKINFO &&
	       fenv.log_statuses[8] == MTK_CCCI_FS_NO_ERROR &&
	       strcmp(fenv.log_classes[8], "allowed-ro:firmware") == 0);
	assert(!fenv.handles[1].active);

	free(smem_0x13);
}

static void test_q4_fs_policy_deny(void)
{
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_fs_hs_env fenv;
	struct mtk_md1_ccif_ops ops;
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	u8 *smem_0x13 = calloc(1U, 0xB4400U);
	u8 wp[128], fl[4], tx_pkt[512], unk_pkt[64], rep_pkt[256];
	size_t wp_len, rep_len = 0U;
	struct mtk_ccci_fs_req req;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	const char *pclass = NULL;

	assert(smem_0x13 != NULL);
	init_synth_fs_env(&fenv, smem_0x13, &layout, feats);
	fenv.deny_mode = true;

	/* Exact 80B sensitive NVRAM OPEN on Z: */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\MP0B_001", wp, sizeof(wp));
	assert(MTK_CCCI_FS_HDR_SIZE + 4U + wp_len + 8U == 80U);
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
	q4_write_fs_req(smem_0x13 + fenv.q4_off, MTK_CCCI_FS_OP_OPEN, 0U,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, 2U);

	init_default_ops(&fenv.base, &ops);
	ops.priv = &fenv;
	ops.poll_fs = synth_poll_fs;
	ops.wait_ctrl_msg = synth_fs_wait_ctrl;

	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -EACCES);
	assert(hs.fs_policy_stopped && fenv.open_ro_calls == 0U &&
	       fenv.get_attr_calls == 0U && fenv.disk_info_calls == 0U);
	assert(fenv.denied_cnt == MD1_FS_MAX_DENIED_PKTS);

	/* Verify exact failure codes and classes queued in TX before policy stop */
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 40U);
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_READ_ONLY_ERROR);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 32U);
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_READ_ONLY_ERROR);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 56U);
	assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CMPT_READ));
	assert((s32)get_unaligned_le32(tx_pkt + 0x20) == MTK_CCCI_FS_ACCESS_DENIED);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 32U);
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_ACCESS_DENIED);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 32U);
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_ACCESS_DENIED);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 120U);
	assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETDISKINFO));
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_ACCESS_DENIED);
	assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 120U);
	assert(get_unaligned_le32(tx_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETDISKINFO));
	assert((s32)get_unaligned_le32(tx_pkt + 0x1c) == MTK_CCCI_FS_DRIVE_NOT_FOUND);

	/* GETATTRIBUTES denials (Z/X/Y/V/U/S + token + traversal -> -16; R: -> -19; non-NUL -> -3; never -12) */
	{
		static const int exp_attr_errs[10] = {
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_PATH_NOT_FOUND,
			MTK_CCCI_FS_INVALID_FILENAME,
		};
		static const char *const exp_attr_cls[10] = {
			"sensitive:nvdata",
			"sensitive:protect-f",
			"sensitive:protect-s",
			"sensitive:nvdata-cmn",
			"sensitive:mdlpm",
			"sensitive:nvcfg",
			"sensitive:token",
			"invalid:traversal",
			"unknown-drive",
			"invalid:syntax",
		};
		u32 k;

		for (k = 0; k < 10U; k++) {
			s32 st;

			assert(q4_pop_tx_pkt(smem_0x13 + fenv.q4_off, tx_pkt, sizeof(tx_pkt)) == 32U);
			assert(get_unaligned_le32(tx_pkt + 0x10) ==
			       (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETATTRIBUTES));
			st = (s32)get_unaligned_le32(tx_pkt + 0x1c);
			assert(st == exp_attr_errs[k]);
			assert(st != MTK_CCCI_FS_UNSUPPORTED_FUNC);
			assert(fenv.log_ops[8U + k] == MTK_CCCI_FS_OP_GETATTRIBUTES);
			assert(fenv.log_statuses[8U + k] == exp_attr_errs[k]);
			assert(strcmp(fenv.log_classes[8U + k], exp_attr_cls[k]) == 0);
		}
	}

	/* Unknown FS opcode stops cleanly with -EOPNOTSUPP */
	write_ccci_hdr_le(unk_pkt, 0U, MTK_CCCI_FS_HDR_SIZE, MTK_CCCI_CH_FS_RX, 9U, false, 0U);
	put_unaligned_le32(0x1099U, unk_pkt + 0x10);
	put_unaligned_le32(0U, unk_pkt + 0x14);
	assert(mtk_ccci_fs_parse_req(unk_pkt, MTK_CCCI_FS_HDR_SIZE, &req) == 0);
	assert(mtk_md1_dispatch_fs_req(&req, NULL, tx_seq, false, NULL, 0U,
				       rep_pkt, sizeof(rep_pkt), &rep_len,
				       &fs_status, &denied, &pclass) == -EOPNOTSUPP);

	free(smem_0x13);
}

struct synth_scratch_alloc_tracker {
	s64 live;
};

static void *synth_scratch_zalloc(void *priv, size_t size)
{
	struct synth_scratch_alloc_tracker *tr = priv;
	void *p = calloc(1U, size);

	if (p)
		tr->live++;
	return p;
}

static void synth_scratch_free(void *priv, void *ptr)
{
	struct synth_scratch_alloc_tracker *tr = priv;

	if (!ptr)
		return;
	tr->live--;
	free(ptr);
}

static void q4_dispatch_one(struct mtk_md1_fs_env *fs_env, u16 *tx_seq,
			    u32 op_id, const void *a0, u32 a0_len,
			    const void *a1, u32 a1_len,
			    const void *a2, u32 a2_len,
			    const void *a3, u32 a3_len, u32 argc,
			    u8 *rep_pkt, size_t rep_cap, size_t *rep_len,
			    int *fs_status, bool *denied,
			    const char **pclass)
{
	u8 req_buf[1024];
	size_t off = MTK_CCCI_FS_HDR_SIZE;
	const void *ptrs[4] = { a0, a1, a2, a3 };
	u32 lens[4] = { a0_len, a1_len, a2_len, a3_len };
	struct mtk_ccci_fs_req req;
	u8 read_scratch[MTK_CCCI_FS_MAX_READ_CHUNK];
	u32 i;

	memset(req_buf, 0, sizeof(req_buf));
	for (i = 0; i < argc && i < 4U; i++) {
		u32 aligned = (lens[i] + 3U) & ~3U;

		put_unaligned_le32(lens[i], req_buf + off);
		off += 4U;
		if (lens[i] > 0 && ptrs[i])
			memcpy(req_buf + off, ptrs[i], lens[i]);
		off += aligned;
	}
	write_ccci_hdr_le(req_buf, 0U, (u32)off, MTK_CCCI_CH_FS_RX, 0U, true, 0U);
	put_unaligned_le32(op_id, req_buf + 0x10);
	put_unaligned_le32(argc, req_buf + 0x14);
	assert(mtk_ccci_fs_parse_req(req_buf, off, &req) == 0);
	assert(mtk_md1_dispatch_fs_req(&req, fs_env, *tx_seq, true,
				       read_scratch, sizeof(read_scratch),
				       rep_pkt, rep_cap, rep_len,
				       fs_status, denied, pclass) == 0);
	*tx_seq = (u16)((*tx_seq + 1U) & 0x7fffU);
	assert(*pclass != NULL);
	assert(strchr(*pclass, '/') == NULL);
	assert(strchr(*pclass, '\\') == NULL);
}

static void test_q4_fs_scratch_roundtrip(void)
{
	struct synth_scratch_alloc_tracker tr = { 0 };
	struct mtk_ccci_scratch_mem_ops mops = {
		synth_scratch_zalloc, synth_scratch_free, &tr
	};
	struct synth_fs_hs_env fenv_ro;
	struct mtk_md1_fs_env fs_env;
	struct mtk_ccci_scratch_fs *sfs;
	struct mtk_ccci_scratch_teardown_stats td_stats;
	static const u8 cfg_bytes[] = "MT6855_CFG_OK";
	u8 wp[128], wp2[128], fl[4], hword[4], offw[4], whw[4], lenw[4], attr[4], mask[4], maxc[4];
	u8 rep_pkt[1024], unk_pkt[64];
	struct mtk_ccci_fs_req req;
	const char *pclass = NULL;
	size_t wp_len, wp2_len, rep_len = 0U;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	s32 scratch_h, find_h, ro_h;
	u32 files = 99, dirs = 99, handles = 99;
	size_t bytes = 99;

	memset(&fenv_ro, 0, sizeof(fenv_ro));
	fenv_ro.files[0].path = "/vendor/etc/mdota/config/mcfg_ro.xml";
	fenv_ro.files[0].data = cfg_bytes;
	fenv_ro.files[0].size = 13U;
	fenv_ro.files[0].mode = 0100444U;

	/* 1. Default-off equivalence (scratch == NULL) */
	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &fenv_ro;
	fs_env.scratch = NULL;
	fs_env.open_ro = synth_fs_open_ro;
	fs_env.get_size = synth_fs_get_size;
	fs_env.seek = synth_fs_seek;
	fs_env.read = synth_fs_read;
	fs_env.close = synth_fs_close;
	fs_env.close_all = synth_fs_close_all;
	fs_env.get_attributes = synth_fs_get_attributes;
	fs_env.get_disk_info = synth_fs_get_disk_info;

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\MP0B_001", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN, wp, (u32)wp_len,
			fl, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
	       strcmp(pclass, "sensitive:nvdata") == 0);

	/* Default-off FINDFIRST remains -EOPNOTSUPP */
	wp_len = encode_ascii_utf16le("Z:\\*", wp, sizeof(wp));
	attr[0] = 0;
	mask[0] = 0;
	put_unaligned_le32(32U, maxc);
	{
		u8 ff_pkt[256];
		size_t off = MTK_CCCI_FS_HDR_SIZE;

		memset(ff_pkt, 0, sizeof(ff_pkt));
		put_unaligned_le32((u32)wp_len, ff_pkt + off);
		off += 4U;
		memcpy(ff_pkt + off, wp, wp_len);
		off += (wp_len + 3U) & ~3U;
		put_unaligned_le32(1U, ff_pkt + off);
		off += 4U;
		off += 4U;
		put_unaligned_le32(1U, ff_pkt + off);
		off += 4U;
		off += 4U;
		put_unaligned_le32(4U, ff_pkt + off);
		off += 4U;
		put_unaligned_le32(32U, ff_pkt + off);
		off += 4U;
		write_ccci_hdr_le(ff_pkt, 0U, (u32)off, MTK_CCCI_CH_FS_RX, 0U, true, 0U);
		put_unaligned_le32(MTK_CCCI_FS_OP_FINDFIRST, ff_pkt + 0x10);
		put_unaligned_le32(4U, ff_pkt + 0x14);
		assert(mtk_ccci_fs_parse_req(ff_pkt, off, &req) == 0);
		assert(mtk_md1_dispatch_fs_req(&req, &fs_env, tx_seq, false,
					       NULL, 0U, rep_pkt, sizeof(rep_pkt),
					       &rep_len, &fs_status, &denied,
					       &pclass) == -EOPNOTSUPP);
	}

	/* 2. Enable fresh empty RAM scratch tree */
	sfs = mtk_ccci_scratch_fs_create(&mops);
	assert(sfs != NULL);
	assert(mtk_ccci_scratch_fs_stats(sfs, &files, &dirs, &bytes, &handles) == 0);
	assert(files == 0U && dirs == 0U && bytes == 0U && handles == 0U);
	fs_env.scratch = sfs;

	/* GETDISKINFO(Z:) -> writable RAM capacity, Label=0, Serial=0 */
	wp_len = encode_ascii_utf16le("Z:\\", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETDISKINFO, wp, (u32)wp_len,
			fl, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(rep_len == 120U && fs_status == 0 && !denied && strcmp(pclass, "scratch:z") == 0);
	assert(rep_pkt[0x24 + 0x18] == (u8)'Z' && rep_pkt[0x24 + 0x19] == 0U);
	assert(get_unaligned_le32(rep_pkt + 0x24 + 0x1c) == 0U);
	assert(get_unaligned_le32(rep_pkt + 0x24 + 0x30) == 512U);
	assert(get_unaligned_le32(rep_pkt + 0x24 + 0x38) == 1024U);

	/* GETATTRIBUTES on empty Z:\ vs missing subdir */
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETATTRIBUTES, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_ATTR_DIR && !denied && strcmp(pclass, "scratch:z") == 0);

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETATTRIBUTES, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_FILE_NOT_FOUND && !denied);

	/* CREATEDIR + OPEN(FS_CREATE) + WRITE + GETFILESIZE + SEEK + READ + GETATTRIBUTES + CLOSE */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && !denied && strcmp(pclass, "scratch:z") == 0);

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && !denied);

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\CFG_A", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN, wp, (u32)wp_len,
			fl, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	scratch_h = fs_status;
	assert(scratch_h > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE && !denied);

	put_unaligned_le32((u32)scratch_h, hword);
	put_unaligned_le32(15U, lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE, hword, 4U,
			"SCRATCH_DATA_01", 15U, lenw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && get_unaligned_le32(rep_pkt + 0x24) == 15U &&
	       strcmp(pclass, "scratch:z") == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILESIZE, hword, 4U,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && get_unaligned_le32(rep_pkt + 0x24) == 15U);

	put_unaligned_le32(8U, offw);
	put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, whw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_SEEK, hword, 4U,
			offw, 4U, whw, 4U, NULL, 0U, 3U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 8);

	put_unaligned_le32(16U, lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_READ, hword, 4U,
			lenw, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && get_unaligned_le32(rep_pkt + 0x24) == 7U);
	assert(memcmp(rep_pkt + 0x2c, "DATA_01", 7U) == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETATTRIBUTES, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && !denied);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0 && !denied && rep_len == 60U &&
	       get_unaligned_le32(rep_pkt + 0x20U) == MTK_CCCI_FS_FILE_DETAIL_SIZE);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE, hword, 4U,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0);

	/* FINDFIRST / FINDNEXT / FINDCLOSE listing round-trip */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\*", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDFIRST, wp, (u32)wp_len,
			attr, 1U, mask, 1U, maxc, 4U, 4U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	find_h = fs_status;
	assert(find_h > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE && !denied &&
	       strcmp(pclass, "scratch:z") == 0);
	assert(get_unaligned_le32(rep_pkt + 0x14) == 3U);
	assert(get_unaligned_le32(rep_pkt + 0x20) == MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE);
	assert(get_unaligned_le32(rep_pkt + 0x24 + 0x1c) == 15U);
	assert(get_unaligned_le32(rep_pkt + 0x24 + MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE) == 12U);
	assert(memcmp(rep_pkt + 0x28 + MTK_CCCI_FS_DOS_DIR_ENTRY_SIZE,
		      "C\0F\0G\0_\0A\0\0\0", 12U) == 0);

	put_unaligned_le32((u32)find_h, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDNEXT, hword, 4U,
			maxc, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_NO_MORE_FILES);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDCLOSE, hword, 4U,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0);

	/* T:/W: keep RO policy even when scratch is enabled */
	wp_len = encode_ascii_utf16le("T:\\config\\mcfg_ro.xml", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN, wp, (u32)wp_len,
			fl, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	ro_h = fs_status;
	assert(ro_h == 1 && !denied && strcmp(pclass, "allowed-ro:mdota") == 0);

	put_unaligned_le32((u32)ro_h, hword);
	put_unaligned_le32(4U, lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE, hword, 4U,
			"NOPE", 4U, lenw, 4U, NULL, 0U, 3U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_READ_ONLY_ERROR && denied &&
	       strcmp(pclass, "allowed-ro:write-op") == 0);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE, hword, 4U,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == 0);

	wp2_len = encode_ascii_utf16le("T:\\config\\evil", wp2, sizeof(wp2));
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\CFG_A", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RENAME, wp, (u32)wp_len,
			wp2, (u32)wp2_len, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_READ_ONLY_ERROR && denied);

	/* Traversal & escape rejection */
	{
		static const char *const bad_paths[3] = {
			"Z:\\..\\etc\\passwd",
			"Z:\\NVRAM\\.\\escape",
			"X:\\..\\..\\mnt\\vendor\\nvdata",
		};
		u32 k;

		for (k = 0U; k < 3U; k++) {
			wp_len = encode_ascii_utf16le(bad_paths[k], wp, sizeof(wp));
			put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
			q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN, wp, (u32)wp_len,
					fl, 4U, NULL, 0U, NULL, 0U, 2U, rep_pkt, sizeof(rep_pkt),
					&rep_len, &fs_status, &denied, &pclass);
			assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
			       strcmp(pclass, "invalid:traversal") == 0);
		}
	}

	/* Hard denials: RESTORE, BIN_REGION_ACCESS, OTP_*, unclassified ops */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\NVD\\CFG_A", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RESTORE, wp, (u32)wp_len,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
	       strcmp(pclass, "restore-op") == 0);

	put_unaligned_le32(1U, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_BIN_REGION_ACCESS, hword, 4U,
			NULL, 0U, NULL, 0U, NULL, 0U, 1U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
	       strcmp(pclass, "restore-op") == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OTP_READ, hword, 4U,
			offw, 4U, lenw, 4U, NULL, 0U, 3U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
	       strcmp(pclass, "otp-op") == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OTP_WRITE, hword, 4U,
			offw, 4U, "OTP!", 4U, lenw, 4U, 4U, rep_pkt, sizeof(rep_pkt),
			&rep_len, &fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_READ_ONLY_ERROR && denied &&
	       strcmp(pclass, "write-op") == 0);

	{
		u32 bad_op;

		for (bad_op = 0; bad_op < 2U; bad_op++) {
			u32 op = bad_op == 0 ? MTK_CCCI_FS_OP_SHUTDOWN : 0x1099U;

			write_ccci_hdr_le(unk_pkt, 0U, MTK_CCCI_FS_HDR_SIZE, MTK_CCCI_CH_FS_RX, 9U, false, 0U);
			put_unaligned_le32(op, unk_pkt + 0x10);
			put_unaligned_le32(0U, unk_pkt + 0x14);
			assert(mtk_ccci_fs_parse_req(unk_pkt, MTK_CCCI_FS_HDR_SIZE, &req) == 0);
			assert(mtk_md1_dispatch_fs_req(&req, &fs_env, tx_seq, false, NULL, 0U,
						       rep_pkt, sizeof(rep_pkt), &rep_len,
						       &fs_status, &denied, &pclass) == -EOPNOTSUPP);
		}
	}

	/* Teardown leaves zero nodes, bytes, handles, or allocations behind */
	assert(mtk_ccci_scratch_fs_destroy(sfs, &td_stats) == 0);
	assert(td_stats.clean && td_stats.remaining_handles == 0U &&
	       td_stats.remaining_nodes == 0U && td_stats.remaining_bytes == 0U &&
	       td_stats.alloc_balance == 0);
	assert(tr.live == 0);
}

struct q4_fi_tracker {
	int64_t live;
	int64_t allocs;
	int64_t fail_on;
};

static void *q4_fi_zalloc(void *priv, size_t size)
{
	struct q4_fi_tracker *tr = priv;
	void *p;

	tr->allocs++;
	if (tr->fail_on > 0 && tr->allocs == tr->fail_on)
		return NULL;
	p = calloc(1, size);
	if (p)
		tr->live++;
	return p;
}

static void q4_fi_free(void *priv, void *ptr)
{
	struct q4_fi_tracker *tr = priv;

	if (!ptr)
		return;
	tr->live--;
	free(ptr);
}

static void test_q4_fs_scratch_fault_injection(void)
{
	struct q4_fi_tracker tr = { 0, 0, 0 };
	struct mtk_ccci_scratch_mem_ops mops = { q4_fi_zalloc, q4_fi_free, &tr };
	struct synth_fs_hs_env fenv_ro;
	struct mtk_md1_fs_env fs_env;
	struct mtk_ccci_scratch_fs *sfs;
	struct mtk_ccci_scratch_teardown_stats td_stats;
	u8 wp[700], wp2[128], fl[4], hword[4], lenw[4];
	u8 rep_pkt[1024];
	const char *pclass = NULL;
	size_t wp_len, wp2_len, rep_len = 0U;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	s32 handles[MTK_CCCI_SCRATCH_MAX_HANDLES];
	u32 i;

	memset(&fenv_ro, 0, sizeof(fenv_ro));
	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &fenv_ro;
	fs_env.open_ro = synth_fs_open_ro;
	fs_env.get_size = synth_fs_get_size;
	fs_env.seek = synth_fs_seek;
	fs_env.read = synth_fs_read;
	fs_env.close = synth_fs_close;
	fs_env.close_all = synth_fs_close_all;
	fs_env.get_attributes = synth_fs_get_attributes;
	fs_env.get_disk_info = synth_fs_get_disk_info;

	sfs = mtk_ccci_scratch_fs_create(&mops);
	assert(sfs != NULL);
	fs_env.scratch = sfs;

	/* 1. Path escape attempts via Q4 wire packets */
	{
		static const char *const esc_paths[] = {
			"Z",
			"Z:\\\\..",
			"Z:./a",
			"T:./a",
			"Z:\\NVRAM\\\\..\\bad",
			"/etc/passwd",
			"Z:relative.bin",
		};
		for (i = 0U; i < sizeof(esc_paths) / sizeof(esc_paths[0]); i++) {
			wp_len = encode_ascii_utf16le(esc_paths[i], wp, sizeof(wp));
			put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
			q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
					wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
					rep_pkt, sizeof(rep_pkt), &rep_len,
					&fs_status, &denied, &pclass);
			assert(fs_status < 0 && denied);
		}
	}

	/* Embedded NUL smuggling in UTF-16LE ("Z:\\ok\0..\\evil\0") */
	{
		const char *p1 = "Z:\\ok";
		const char *p2 = "..\\evil";
		size_t pos = 0U, k;

		for (k = 0U; p1[k]; k++) {
			wp[pos++] = (u8)p1[k];
			wp[pos++] = 0U;
		}
		wp[pos++] = 0U;
		wp[pos++] = 0U;
		for (k = 0U; p2[k]; k++) {
			wp[pos++] = (u8)p2[k];
			wp[pos++] = 0U;
		}
		wp[pos++] = 0U;
		wp[pos++] = 0U;
		put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
				wp, (u32)pos, fl, 4U, NULL, 0U, NULL, 0U, 2U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_INVALID_FILENAME && denied);
		assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "ok") == MTK_CCCI_FS_FILE_NOT_FOUND);
	}

	/* Over-long UTF-16 (> 512 bytes) and >128-char segment */
	memset(wp, 0, sizeof(wp));
	wp[0] = 'Z';
	wp[2] = ':';
	wp[4] = '\\';
	for (i = 3U; i < 300U; i++)
		wp[i * 2U] = 'a';
	wp[300U * 2U] = 0U;
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, 602U, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_INVALID_FILENAME && denied);

	/* 2. Q4 handle exhaustion & non-destructive CREATE / CREATE_ALWAYS failure */
	wp_len = encode_ascii_utf16le("Z:\\KEEP_Q4", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
	put_unaligned_le32((u32)fs_status, hword);
	put_unaligned_le32(6U, lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE,
			hword, 4U, "INTACT", 6U, lenw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	for (i = 0U; i < MTK_CCCI_SCRATCH_MAX_HANDLES - 1U; i++) {
		char path[32];

		snprintf(path, sizeof(path), "Z:\\HF_%02u", i);
		wp_len = encode_ascii_utf16le(path, wp, sizeof(wp));
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
				wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
		handles[i] = fs_status;
	}

	/* 32nd OPEN(CREATE) -> TOO_MANY_FILES, no orphan */
	wp_len = encode_ascii_utf16le("Z:\\NO_ORPHAN", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_TOO_MANY_FILES);
	assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "NO_ORPHAN") == MTK_CCCI_FS_FILE_NOT_FOUND);

	/* 32nd OPEN(CREATE_ALWAYS) on KEEP_Q4 -> TOO_MANY_FILES, KEEP_Q4 NOT truncated */
	wp_len = encode_ascii_utf16le("Z:\\KEEP_Q4", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_TOO_MANY_FILES);

	/* CLOSEALL frees all 31 scratch handles */
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSEALL,
			NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, 0U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	/* 3. OP_WRITE param bounds & OP_MOVE OOM preservation */
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
	put_unaligned_le32((u32)fs_status, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILESIZE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0 && get_unaligned_le32(rep_pkt + 0x24) == 6U);
	/* Declared write length > arg[1].len -> PARAM_ERROR */
	put_unaligned_le32(999U, lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE,
			hword, 4U, "AB", 2U, lenw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_PARAM_ERROR);

	/* OP_MOVE(COPY | OVERWRITE) with OOM fails with GENERAL_FAILURE & preserves dst */
	wp2_len = encode_ascii_utf16le("Z:\\HF_00", wp2, sizeof(wp2));
	put_unaligned_le32(MTK_CCCI_FS_MOVE_COPY | MTK_CCCI_FS_MOVE_OVERWRITE, fl);
	tr.fail_on = tr.allocs + 1;
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_MOVE,
			wp, (u32)wp_len, wp2, (u32)wp2_len, fl, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	tr.fail_on = 0;
	assert(fs_status == MTK_CCCI_FS_GENERAL_FAILURE);
	assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "HF_00") == 0);

	/* 4. OP_XDELETE partial recursive (FILE_TYPE | RECURSIVE_TYPE) terminates & preserves dirs */
	wp_len = encode_ascii_utf16le("Z:\\XD", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);
	wp_len = encode_ascii_utf16le("Z:\\XD\\SUB", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);
	wp_len = encode_ascii_utf16le("Z:\\XD\\SUB\\F", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status > (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
	put_unaligned_le32((u32)fs_status, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	wp_len = encode_ascii_utf16le("Z:\\XD", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_FILE_TYPE | MTK_CCCI_FS_RECURSIVE_TYPE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_XDELETE,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 1);
	assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "XD/SUB") == MTK_CCCI_FS_ATTR_DIR);
	assert(mtk_ccci_scratch_get_attr(sfs, 'Z', "XD/SUB/F") == MTK_CCCI_FS_FILE_NOT_FOUND);

	assert(mtk_ccci_scratch_fs_destroy(sfs, &td_stats) == 0);
	assert(td_stats.clean && td_stats.alloc_balance == 0 && tr.live == 0);
}

struct synth_real_env {
	bool restored_called;
	bool opened_rw;
	bool wrote_bytes;
	bool deleted_x;
	bool fail_open_not_found;
	bool fail_get_size;
	bool fail_read_err;
	bool fail_write_err;
	bool fail_close_err;
	char last_drv;
	char last_host[256];
	u8 data[MTK_CCCI_FS_MAX_DATA_CHUNK];
	u32 data_len;
	u32 pos;
	u32 attr_calls;
	u32 detail_calls;
	u32 find_idx;
	u32 open_calls;
	u32 close_calls;
	u64 detail_mtime;
	u64 detail_atime;
	u64 detail_ctime;
};

static int synth_real_open_file(void *priv, char drv_letter,
				const char *host_path, u32 flags,
				bool writable_root, const char *class_label,
				s32 *handle_out)
{
	struct synth_real_env *re = priv;

	(void)class_label;
	re->last_drv = drv_letter;
	snprintf(re->last_host, sizeof(re->last_host), "%s", host_path);
	if (!writable_root && !(flags & MTK_CCCI_FS_READ_ONLY))
		return MTK_CCCI_FS_READ_ONLY_ERROR;
	if (re->fail_open_not_found) {
		*handle_out = MTK_CCCI_FS_FILE_NOT_FOUND;
		return 0;
	}
	if (writable_root && !(flags & MTK_CCCI_FS_READ_ONLY))
		re->opened_rw = true;
	re->pos = 0U;
	re->open_calls++;
	*handle_out = 10;
	return 0;
}

static const char *synth_real_handle_class(void *priv, u32 handle)
{
	struct synth_real_env *re = priv;

	if (handle != 10U)
		return "real";
	return mtk_ccci_real_drive_label(re->last_drv);
}

static int synth_real_get_size(void *priv, u32 handle, u32 *size_out)
{
	struct synth_real_env *re = priv;

	if (handle != 10U)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (re->fail_get_size)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	*size_out = re->data_len;
	return 0;
}

static int synth_real_write(void *priv, u32 handle, const u8 *buf,
			    u32 num_bytes, u32 *written_out)
{
	struct synth_real_env *re = priv;

	if (handle != 10U)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (re->fail_write_err)
		return MTK_CCCI_FS_DISK_FULL;
	if (re->pos + num_bytes > sizeof(re->data))
		return MTK_CCCI_FS_PARAM_ERROR;
	if (num_bytes > 0U)
		memcpy(re->data + re->pos, buf, num_bytes);
	re->pos += num_bytes;
	if (re->pos > re->data_len)
		re->data_len = re->pos;
	re->wrote_bytes = true;
	*written_out = num_bytes;
	return 0;
}

static int synth_real_read(void *priv, u32 handle, u8 *buf, u32 num_bytes,
			   u32 *read_bytes_out)
{
	struct synth_real_env *re = priv;
	u32 avail;

	if (handle != 10U)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	if (re->fail_read_err)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	avail = (re->pos < re->data_len) ? (re->data_len - re->pos) : 0U;
	if (num_bytes < avail)
		avail = num_bytes;
	if (avail > 0U)
		memcpy(buf, re->data + re->pos, avail);
	re->pos += avail;
	*read_bytes_out = avail;
	return 0;
}

static int synth_real_seek(void *priv, u32 handle, s32 offset, u32 whence,
			   s32 *pos_out)
{
	struct synth_real_env *re = priv;

	if (handle != 10U) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_HANDLE;
		return 0;
	}
	if (whence != MTK_CCCI_FS_SEEK_SET || offset < 0 ||
	    (u32)offset > re->data_len) {
		*pos_out = MTK_CCCI_FS_INVALID_FILE_POS;
		return 0;
	}
	re->pos = (u32)offset;
	*pos_out = offset;
	return 0;
}

static int synth_real_close(void *priv, u32 handle)
{
	struct synth_real_env *re = priv;

	if (handle != 10U)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	re->close_calls++;
	if (re->fail_close_err)
		return MTK_CCCI_FS_GENERAL_FAILURE;
	return 0;
}

static int synth_real_get_disk_info(void *priv, const char *host_root,
				    char drive_letter, u32 flags,
				    struct mtk_ccci_fs_disk_facts *facts_out)
{
	(void)priv;
	(void)host_root;
	(void)flags;
	facts_out->drive_letter = drive_letter;
	facts_out->write_protect = false;
	facts_out->block_size = 4096U;
	facts_out->total_blocks = 16384U;
	facts_out->free_blocks = 8192U;
	return 0;
}

static int synth_real_get_cluster_size(void *priv, char drv_letter,
				       const char *host_root)
{
	(void)priv;
	(void)drv_letter;
	(void)host_root;
	return 4096;
}

static int synth_real_get_attr(void *priv, const char *host_path)
{
	struct synth_real_env *re = priv;

	re->attr_calls++;
	if (strcmp(host_path, "/mnt/vendor/nvdata/md/NVRAM") == 0)
		return MTK_CCCI_FS_ATTR_DIR;
	return 0;
}

static int synth_real_get_file_detail(void *priv, const char *host_path,
				      struct mtk_ccci_fs_file_detail *detail_out)
{
	struct synth_real_env *re = priv;

	re->detail_calls++;
	snprintf(re->last_host, sizeof(re->last_host), "%s", host_path);
	if (strcmp(host_path, "/mnt/vendor/nvdata/md/MISSING") == 0)
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	if (strcmp(host_path, "/mnt/vendor/nvdata/md/NO_DIR/F") == 0)
		return MTK_CCCI_FS_PATH_NOT_FOUND;
	if (strcmp(host_path, "/mnt/vendor/nvdata/md/SYMLINK") == 0)
		return MTK_CCCI_FS_FILE_NOT_FOUND;
	if (strcmp(host_path, "/mnt/vendor/nvdata/md/MNT_ESC") == 0)
		return MTK_CCCI_FS_ACCESS_DENIED;
	detail_out->mtime = re->detail_mtime;
	detail_out->atime = re->detail_atime;
	detail_out->ctime = re->detail_ctime;
	return MTK_CCCI_FS_NO_ERROR;
}

static int synth_real_mkdir(void *priv, char drv_letter, const char *host_path)
{
	struct synth_real_env *re = priv;

	re->last_drv = drv_letter;
	snprintf(re->last_host, sizeof(re->last_host), "%s", host_path);
	return 0;
}

static int synth_real_xdelete(void *priv, char drv_letter,
			      const char *host_path, u32 flags)
{
	struct synth_real_env *re = priv;

	(void)flags;
	re->last_drv = drv_letter;
	snprintf(re->last_host, sizeof(re->last_host), "%s", host_path);
	re->deleted_x = true;
	return 1;
}

static int synth_real_find_first(void *priv, char drv_letter,
				 const char *host_pattern, u8 attr,
				 u8 attr_mask, u32 max_chars,
				 u8 *dos_entry_out, size_t dos_entry_cap,
				 u8 *wname_out, size_t wname_cap,
				 size_t *wname_bytes_out,
				 const char *class_label, s32 *handle_out)
{
	struct synth_real_env *re = priv;
	u8 lfn = 0;

	(void)drv_letter;
	(void)host_pattern;
	(void)attr;
	(void)attr_mask;
	(void)class_label;
	re->find_idx = 0U;
	mtk_ccci_fs_encode_wname("MP0B_001", max_chars, wname_out, wname_cap,
				 wname_bytes_out, &lfn);
	mtk_ccci_fs_encode_dos_entry_raw(0100644, re->data_len, lfn,
					 dos_entry_out, dos_entry_cap);
	*handle_out = 20;
	return 0;
}

static int synth_real_find_next(void *priv, u32 handle, u32 max_chars,
				u8 *dos_entry_out, size_t dos_entry_cap,
				u8 *wname_out, size_t wname_cap,
				size_t *wname_bytes_out)
{
	struct synth_real_env *re = priv;

	(void)max_chars;
	(void)dos_entry_out;
	(void)dos_entry_cap;
	(void)wname_out;
	(void)wname_cap;
	(void)wname_bytes_out;
	if (handle != 20U)
		return MTK_CCCI_FS_INVALID_FILE_HANDLE;
	re->find_idx++;
	return MTK_CCCI_FS_NO_MORE_FILES;
}

static int synth_real_find_close(void *priv, u32 handle)
{
	(void)priv;
	return (handle == 20U) ? 0 : MTK_CCCI_FS_INVALID_FILE_HANDLE;
}

static int synth_real_restore_file(void *priv, char drv_letter,
				   const char *host_path)
{
	struct synth_real_env *re = priv;

	re->restored_called = true;
	re->last_drv = drv_letter;
	snprintf(re->last_host, sizeof(re->last_host), "%s", host_path);
	return 0;
}

static void test_q4_fs_real_roundtrip(void)
{
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	static const u8 payload[] = "REAL_NV";
	u8 wp[128], req_buf[256], rep_pkt[1024], read_scratch[MTK_CCCI_FS_MAX_READ_CHUNK];
	u8 fl[4], hword[4], offw[4], whw[4], lenw[4], attr[4], mask[4], maxc[4];
	const char *pclass = NULL;
	struct mtk_ccci_fs_req req;
	size_t wp_len, off, rep_len = 0U;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	s32 h, fh;

	memset(&re, 0, sizeof(re));
	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.allow_real_roots = true;
	fs_env.open_file = synth_real_open_file;
	fs_env.handle_class = synth_real_handle_class;
	fs_env.get_size = synth_real_get_size;
	fs_env.seek = synth_real_seek;
	fs_env.read = synth_real_read;
	fs_env.write = synth_real_write;
	fs_env.close = synth_real_close;
	fs_env.get_attributes = synth_real_get_attr;
	fs_env.get_file_detail = synth_real_get_file_detail;
	fs_env.get_disk_info = synth_real_get_disk_info;
	fs_env.get_cluster_size = synth_real_get_cluster_size;
	fs_env.mkdir = synth_real_mkdir;
	fs_env.xdelete = synth_real_xdelete;
	fs_env.find_first = synth_real_find_first;
	fs_env.find_next = synth_real_find_next;
	fs_env.find_close = synth_real_find_close;
	fs_env.restore_file = synth_real_restore_file;

	/* Confined Z:/X:/Y:/V: map to real:/mnt/vendor/... subtrees */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\MP0B_001", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS | MTK_CCCI_FS_COMMITTED, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 10 && strcmp(pclass, "real:z") == 0);
	assert(re.opened_rw && strcmp(re.last_host, "/mnt/vendor/nvdata/md/NVRAM/MP0B_001") == 0);
	h = fs_status;

	put_unaligned_le32((u32)h, hword);
	put_unaligned_le32((u32)sizeof(payload), lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE,
			hword, 4U, payload, (u32)sizeof(payload), lenw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && re.wrote_bytes);

	put_unaligned_le32(0U, offw);
	put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, whw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_SEEK,
			hword, 4U, offw, 4U, whw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_READ,
			hword, 4U, lenw, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0 && get_unaligned_le32(rep_pkt + 0x24) == (u32)sizeof(payload));
	assert(get_unaligned_le32(rep_pkt + 0x28) == (u32)sizeof(payload));
	assert(memcmp(rep_pkt + 0x2c, payload, sizeof(payload)) == 0);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	/* GETDISKINFO / GETCLUSTERSIZE / CREATEDIR / FINDFIRST-NEXT-CLOSE / XDELETE / RESTORE */
	wp_len = encode_ascii_utf16le("X:", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETDISKINFO,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "real:x") == 0);

	put_unaligned_le32((u32)'X', fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETCLUSTERSIZE,
			fl, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 4096);

	wp_len = encode_ascii_utf16le("Y:\\SUB", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(re.last_host, "/mnt/vendor/protect_s/md/SUB") == 0);

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\*", wp, sizeof(wp));
	put_unaligned_le32(0U, attr);
	put_unaligned_le32(0U, mask);
	put_unaligned_le32(64U, maxc);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDFIRST,
			wp, (u32)wp_len, attr, 4U, mask, 4U, maxc, 4U, 4U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 20 && strcmp(pclass, "real:z") == 0);
	fh = fs_status;
	put_unaligned_le32((u32)fh, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDNEXT,
			hword, 4U, maxc, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_NO_MORE_FILES);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDCLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	wp_len = encode_ascii_utf16le("V:\\TMP", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_FILE_TYPE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_XDELETE,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 1 && re.deleted_x);

	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\MP0B_001", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RESTORE,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && re.restored_called);

	/* U:/S:, OTP_*, BIN_REGION_ACCESS, T: write all stay denied; CMPT returns -EOPNOTSUPP */
	for (u32 op_deny = 0; op_deny < 2; op_deny++) {
		u32 op = (op_deny == 0) ? MTK_CCCI_FS_OP_OTP_READ : MTK_CCCI_FS_OP_BIN_REGION_ACCESS;

		q4_dispatch_one(&fs_env, &tx_seq, op, NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, 0U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);
	}
	wp_len = encode_ascii_utf16le("U:\\mdlpm.cfg", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

	wp_len = encode_ascii_utf16le("T:\\config\\mcfg.xml", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

	wp_len = encode_ascii_utf16le("T:\\sub", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_READ_ONLY_ERROR);

	/* LOCKFAT / CLEARDISKFLAG succeed safely as no-op in real mode */
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_LOCKFAT,
			NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, 0U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "real:noop") == 0);

	/* RESTORE denied when allow_real_roots=false */
	fs_env.allow_real_roots = false;
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\MP0B_001", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RESTORE,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

	/* CMPT_READ & CMPT_WRITE on real root succeed with exact wire layout */
	fs_env.allow_real_roots = true;
	{
		u8 cmpt_para[MTK_CCCI_FS_CMPT_PARA_SIZE];
		u8 cmptw_para[MTK_CCCI_FS_CMPTW_PARA_SIZE];
		static const u8 cmpt_payload[] = "CMPT_NVDATA_OK";

		memset(cmptw_para, 0, sizeof(cmptw_para));
		put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_SEEK |
				   MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE,
				   cmptw_para + 0x00U);
		put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS, cmptw_para + 0x0cU);
		put_unaligned_le32(0U, cmptw_para + 0x10U);
		put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, cmptw_para + 0x14U);
		put_unaligned_le32((u32)sizeof(cmpt_payload), cmptw_para + 0x1cU);
		put_unaligned_le32((u32)-1, cmptw_para + 0x20U);
		re.data_len = 0U;
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				wp, (u32)wp_len, cmptw_para, sizeof(cmptw_para),
				cmpt_payload, (u32)sizeof(cmpt_payload), NULL, 0U, 3U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(!denied && fs_status == 0 && strcmp(pclass, "real:z") == 0);
		assert(get_unaligned_le32(rep_pkt + 0x1c) ==
		       (MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_SEEK |
			MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE));
		assert(get_unaligned_le32(rep_pkt + 0x20) == 0U);
		assert(get_unaligned_le32(rep_pkt + 0x28) == 10U);
		assert(get_unaligned_le32(rep_pkt + 0x30) == (u32)sizeof(cmpt_payload));

		memset(cmpt_para, 0, sizeof(cmpt_para));
		put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE |
				   MTK_CCCI_FS_CMPT_SEEK | MTK_CCCI_FS_CMPT_READ |
				   MTK_CCCI_FS_CMPT_CLOSE, cmpt_para + 0x00U);
		put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt_para + 0x0cU);
		put_unaligned_le32(0U, cmpt_para + 0x14U);
		put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, cmpt_para + 0x18U);
		put_unaligned_le32((u32)sizeof(cmpt_payload), cmpt_para + 0x20U);
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				wp, (u32)wp_len, cmpt_para, sizeof(cmpt_para),
				NULL, 0U, NULL, 0U, 2U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(!denied && fs_status == 0 && strcmp(pclass, "real:z") == 0);
		assert(get_unaligned_le32(rep_pkt + 0x1c) == 0x1fU);
		assert(get_unaligned_le32(rep_pkt + 0x20) == 0U);
		assert(get_unaligned_le32(rep_pkt + 0x28) == (u32)sizeof(cmpt_payload));
		assert(get_unaligned_le32(rep_pkt + 0x30) == (u32)sizeof(cmpt_payload));
		assert(memcmp(rep_pkt + 0x38, cmpt_payload, sizeof(cmpt_payload)) == 0);

		/* CMPT_READ on T: (allowed-ro:mdota) allowed RO, denied on write flags */
		wp_len = encode_ascii_utf16le("T:\\test.mcfota", wp, sizeof(wp));
		fs_env.open_file = NULL;
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				wp, (u32)wp_len, cmpt_para, sizeof(cmpt_para),
				NULL, 0U, NULL, 0U, 2U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(!denied && fs_status == MTK_CCCI_FS_FILE_NOT_FOUND);
		assert(strcmp(pclass, "allowed-ro:mdota") == 0);

		put_unaligned_le32(0U, cmpt_para + 0x0cU);
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				wp, (u32)wp_len, cmpt_para, sizeof(cmpt_para),
				NULL, 0U, NULL, 0U, 2U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);
		assert(strcmp(pclass, "allowed-ro:write-flag") == 0);
	}
	(void)req_buf;
	(void)off;
	(void)read_scratch;
	(void)req;
}

static void cmpt_build_and_dispatch(struct mtk_md1_fs_env *fs_env, u16 *tx_seq,
				    u32 op_id, const char *path_ascii,
				    const void *para, size_t para_len,
				    const void *wbuf, size_t wlen, u32 argc,
				    u8 *read_scratch, size_t read_cap,
				    u8 *rep_pkt, size_t rep_cap, size_t *rep_len,
				    int *fs_status, bool *denied, const char **pclass)
{
	u8 *req_buf = calloc(1, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 wp[256];
	size_t wp_len = 0U, off = MTK_CCCI_FS_HDR_SIZE;
	struct mtk_ccci_fs_req req;

	assert(req_buf != NULL);
	if (path_ascii)
		wp_len = encode_ascii_utf16le(path_ascii, wp, sizeof(wp));
	if (argc >= 1U) {
		put_unaligned_le32((u32)wp_len, req_buf + off);
		off += 4U;
		if (wp_len > 0U)
			memcpy(req_buf + off, wp, wp_len);
		off += (wp_len + 3U) & ~3U;
	}
	if (argc >= 2U) {
		put_unaligned_le32((u32)para_len, req_buf + off);
		off += 4U;
		if (para_len > 0U)
			memcpy(req_buf + off, para, para_len);
		off += (para_len + 3U) & ~3U;
	}
	if (argc >= 3U) {
		put_unaligned_le32((u32)wlen, req_buf + off);
		off += 4U;
		if (wlen > 0U)
			memcpy(req_buf + off, wbuf, wlen);
		off += (wlen + 3U) & ~3U;
	}
	write_ccci_hdr_le(req_buf, 0U, (u32)off, MTK_CCCI_CH_FS_RX, 0U, true, 0U);
	put_unaligned_le32(op_id, req_buf + 0x10);
	put_unaligned_le32(argc, req_buf + 0x14);
	assert(mtk_ccci_fs_parse_req_full(req_buf, off, &req) == 0);
	assert(mtk_md1_dispatch_fs_req(&req, fs_env, *tx_seq, true,
				       read_scratch, read_cap,
				       rep_pkt, rep_cap, rep_len,
				       fs_status, denied, pclass) == 0);
	*tx_seq = (u16)((*tx_seq + 1U) & 0x7fffU);
	free(req_buf);
}

static void test_q4_fs_cmpt_ops(void)
{
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	u8 cmpt[MTK_CCCI_FS_CMPT_PARA_SIZE];
	u8 cmptw[MTK_CCCI_FS_CMPTW_PARA_SIZE];
	u8 *read_scratch = calloc(1, MTK_CCCI_FS_MAX_DATA_CHUNK);
	u8 *rep_pkt = calloc(1, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *big_data = calloc(1, 8192U);
	static const u8 small_data[] = "SHORT_READ_NV";
	const u32 small_len = 13U;
	const char *pclass = NULL;
	size_t rep_len = 0U;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	u32 i;

	assert(read_scratch && rep_pkt && big_data);
	memset(&re, 0, sizeof(re));
	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.allow_real_roots = true;
	fs_env.open_file = synth_real_open_file;
	fs_env.handle_class = synth_real_handle_class;
	fs_env.get_size = synth_real_get_size;
	fs_env.seek = synth_real_seek;
	fs_env.read = synth_real_read;
	fs_env.write = synth_real_write;
	fs_env.close = synth_real_close;

	for (i = 0; i < 8192U; i++)
		big_data[i] = (u8)((i * 19U + 5U) & 0xffU);

	/* 1. CMPT_READ short read + seek + reply layout */
	memcpy(re.data, small_data, small_len);
	re.data_len = small_len;
	memset(cmpt, 0, sizeof(cmpt));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE |
			   MTK_CCCI_FS_CMPT_SEEK | MTK_CCCI_FS_CMPT_READ |
			   MTK_CCCI_FS_CMPT_CLOSE, cmpt + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt + 0x0cU);
	put_unaligned_le32(6U, cmpt + 0x14U);
	put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, cmpt + 0x18U);
	put_unaligned_le32(64U, cmpt + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"X:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "real:x") == 0);
	assert(get_unaligned_le32(rep_pkt + 0x10) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CMPT_READ));
	assert(get_unaligned_le32(rep_pkt + 0x14) == 4U);
	assert(get_unaligned_le32(rep_pkt + 0x18) == 8U);
	assert(get_unaligned_le32(rep_pkt + 0x1c) == 0x1fU);
	assert(get_unaligned_le32(rep_pkt + 0x20) == 0U);
	assert(get_unaligned_le32(rep_pkt + 0x24) == 4U && get_unaligned_le32(rep_pkt + 0x28) == 13U);
	assert(get_unaligned_le32(rep_pkt + 0x2c) == 4U && get_unaligned_le32(rep_pkt + 0x30) == 7U);
	assert(get_unaligned_le32(rep_pkt + 0x34) == 7U && memcmp(rep_pkt + 0x38, "READ_NV", 7U) == 0);
	assert(rep_len == 64U && re.open_calls == re.close_calls);

	/* 1b. GPL ccci_fsd consecutive-backslash normalization in real:x */
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"X:\\\\NVRAM\\\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "real:x") == 0);
	assert(strcmp(re.last_host, "/mnt/vendor/protect_f/md/NVRAM/SHORT") == 0);
	assert(get_unaligned_le32(rep_pkt + 0x34) == 7U && memcmp(rep_pkt + 0x38, "READ_NV", 7U) == 0);
	assert(rep_len == 64U && re.open_calls == re.close_calls);

	/* 2. CMPT_READ error statuses & parameter/bounds validation (no handle leaks) */
	re.fail_open_not_found = true;
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\MISSING", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_FILE_NOT_FOUND);
	assert(get_unaligned_le32(rep_pkt + 0x1c) == 0U);
	assert((s32)get_unaligned_le32(rep_pkt + 0x20) == MTK_CCCI_FS_FILE_NOT_FOUND);
	assert(get_unaligned_le32(rep_pkt + 0x34) == 0U && rep_len == 56U);
	re.fail_open_not_found = false;

	re.fail_get_size = true;
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_GENERAL_FAILURE);
	assert(get_unaligned_le32(rep_pkt + 0x1c) == MTK_CCCI_FS_CMPT_OPEN);
	assert(re.open_calls == re.close_calls);
	re.fail_get_size = false;

	put_unaligned_le32(999U, cmpt + 0x14U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_INVALID_FILE_POS);
	assert(get_unaligned_le32(rep_pkt + 0x1c) == (MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE));
	assert(re.open_calls == re.close_calls);
	put_unaligned_le32(0U, cmpt + 0x14U);

	re.fail_read_err = true;
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_GENERAL_FAILURE && re.open_calls == re.close_calls);
	re.fail_read_err = false;

	/* Missing OPEN -> FS_GENERAL_FAILURE (-18); missing CLOSE -> FS_PARAM_ERROR (-2) + closes */
	put_unaligned_le32(MTK_CCCI_FS_CMPT_READ, cmpt + 0x00U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_GENERAL_FAILURE);

	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_READ, cmpt + 0x00U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_PARAM_ERROR && re.open_calls == re.close_calls);

	/* Short param struct (< 40 B) and oversized read length (> MAX_DATA_CHUNK) */
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_READ | MTK_CCCI_FS_CMPT_CLOSE,
			   cmpt + 0x00U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, 16U,
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_PARAM_ERROR);

	put_unaligned_le32(MTK_CCCI_FS_MAX_DATA_CHUNK + 1U, cmpt + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_PARAM_ERROR && re.open_calls == re.close_calls);

	/* 3. CMPT_WRITE two-step persistent handle + 8 KiB CMPT_READ verification */
	re.data_len = 0U;
	memset(cmptw, 0, sizeof(cmptw));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE, cmptw + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS, cmptw + 0x0cU);
	put_unaligned_le32(4096U, cmptw + 0x1cU);
	put_unaligned_le32((u32)-1, cmptw + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"Y:\\NVRAM\\BIG", cmptw, sizeof(cmptw),
				big_data, 4096U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "real:y") == 0);
	assert(get_unaligned_le32(rep_pkt + 0x1c) == (MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE));
	assert(get_unaligned_le32(rep_pkt + 0x28) == 10U);
	assert(get_unaligned_le32(rep_pkt + 0x30) == 4096U);
	assert(re.open_calls == re.close_calls + 1U);

	put_unaligned_le32(MTK_CCCI_FS_CMPT_SEEK | MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE,
			   cmptw + 0x00U);
	put_unaligned_le32(4096U, cmptw + 0x10U);
	put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, cmptw + 0x14U);
	put_unaligned_le32(4096U, cmptw + 0x1cU);
	put_unaligned_le32(10U, cmptw + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"Y:\\NVRAM\\BIG", cmptw, sizeof(cmptw),
				big_data + 4096U, 4096U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);
	assert(get_unaligned_le32(rep_pkt + 0x1c) ==
	       (MTK_CCCI_FS_CMPT_SEEK | MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE));
	assert(get_unaligned_le32(rep_pkt + 0x28) == 10U);
	assert(get_unaligned_le32(rep_pkt + 0x30) == 4096U);
	assert(re.open_calls == re.close_calls && re.data_len == 8192U);

	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE |
			   MTK_CCCI_FS_CMPT_READ | MTK_CCCI_FS_CMPT_CLOSE, cmpt + 0x00U);
	put_unaligned_le32(8192U, cmpt + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Y:\\NVRAM\\BIG", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && rep_len == 8248U);
	assert(get_unaligned_le32(rep_pkt + 0x28) == 8192U);
	assert(get_unaligned_le32(rep_pkt + 0x30) == 8192U);
	assert(memcmp(rep_pkt + 0x38, big_data, 8192U) == 0);

	/* 4. CMPT_WRITE error statuses & bounds */
	put_unaligned_le32(MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE, cmptw + 0x00U);
	put_unaligned_le32(16U, cmptw + 0x1cU);
	put_unaligned_le32((u32)-1, cmptw + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"V:\\CMN\\F", cmptw, sizeof(cmptw),
				big_data, 16U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_PARAM_ERROR);
	assert((s32)get_unaligned_le32(rep_pkt + 0x28) == -1);

	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE | MTK_CCCI_FS_CMPT_CLOSE,
			   cmptw + 0x00U);
	put_unaligned_le32(64U, cmptw + 0x1cU);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"V:\\CMN\\F", cmptw, sizeof(cmptw),
				big_data, 8U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_PARAM_ERROR && re.open_calls == re.close_calls);

	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"V:\\CMN\\F", cmptw, 20U,
				big_data, 8U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_PARAM_ERROR);

	re.fail_write_err = true;
	put_unaligned_le32(16U, cmptw + 0x1cU);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"V:\\CMN\\F", cmptw, sizeof(cmptw),
				big_data, 16U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
				rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
				&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_DISK_FULL && re.open_calls == re.close_calls);
	re.fail_write_err = false;

	/* 5. Confinement & escape rejection in both allow_real_roots=true and false */
	{
		static const char *const ro_paths[] = {
			"T:\\config\\mcfg.xml",
			"W:\\mt6855.bin",
		};
		static const char *const bad_paths[] = {
			"U:\\mdlpm.cfg",
			"U:\\mdlpm\\a",
			"Z:\\..\\etc\\passwd",
			"Z:\\.\\a",
			"P:\\other\\cfg",
		};
		static const int exp_read_err[] = {
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_PATH_NOT_FOUND,
		};
		static const int exp_write_err[] = {
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_ACCESS_DENIED,
			MTK_CCCI_FS_PATH_NOT_FOUND,
		};

		put_unaligned_le32(8U, cmpt + 0x20U);
		put_unaligned_le32(8U, cmptw + 0x1cU);
		for (i = 0; i < (u32)(sizeof(ro_paths) / sizeof(ro_paths[0])); i++) {
			put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt + 0x0cU);
			cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
						ro_paths[i], cmpt, sizeof(cmpt),
						NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
						rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
						&fs_status, &denied, &pclass);
			assert(!denied && fs_status == 0);

			put_unaligned_le32(0U, cmpt + 0x0cU);
			cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
						ro_paths[i], cmpt, sizeof(cmpt),
						NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
						rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
						&fs_status, &denied, &pclass);
			assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

			cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
						ro_paths[i], cmptw, sizeof(cmptw),
						big_data, 8U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
						rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
						&fs_status, &denied, &pclass);
			assert(denied && fs_status == MTK_CCCI_FS_READ_ONLY_ERROR);
		}
		put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt + 0x0cU);
		for (i = 0; i < (u32)(sizeof(bad_paths) / sizeof(bad_paths[0])); i++) {
			cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
						bad_paths[i], cmpt, sizeof(cmpt),
						NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
						rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
						&fs_status, &denied, &pclass);
			assert(denied && fs_status == exp_read_err[i]);

			cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
						bad_paths[i], cmptw, sizeof(cmptw),
						big_data, 8U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
						rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
						&fs_status, &denied, &pclass);
			assert(denied && fs_status == exp_write_err[i]);
		}

		fs_env.allow_real_roots = false;
		cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
					"Z:\\NVRAM\\SHORT", cmpt, sizeof(cmpt),
					NULL, 0U, 2U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
					rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
					&fs_status, &denied, &pclass);
		assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

		cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
					"Z:\\NVRAM\\SHORT", cmptw, sizeof(cmptw),
					big_data, 8U, 3U, read_scratch, MTK_CCCI_FS_MAX_DATA_CHUNK,
					rep_pkt, MTK_CCCI_FS_MAX_FULL_BUF_SIZE, &rep_len,
					&fs_status, &denied, &pclass);
		assert(denied && fs_status == MTK_CCCI_FS_READ_ONLY_ERROR);
	}

	free(read_scratch);
	free(rep_pkt);
	free(big_data);
}

struct q4_frag_seq_track {
	u32 send_calls;
	u32 done_calls;
	u32 last_frags;
	u16 last_first_seq;
	u16 last_last_seq;
};

static int q4_frag_send_cb(void *priv)
{
	struct q4_frag_seq_track *tr = priv;

	tr->send_calls++;
	return 0;
}

static void q4_frag_done_cb(void *priv, u32 handled_idx, size_t full_len,
			    const struct mtk_ccci_fs_req *req,
			    int fs_status, size_t reply_len,
			    const char *path_class, bool denied,
			    u32 tx_frags, u16 first_tx_seq,
			    u16 last_tx_seq)
{
	struct q4_frag_seq_track *tr = priv;

	(void)handled_idx;
	(void)full_len;
	(void)req;
	(void)fs_status;
	(void)reply_len;
	(void)path_class;
	(void)denied;
	tr->done_calls++;
	tr->last_frags = tx_frags;
	tr->last_first_seq = first_tx_seq;
	tr->last_last_seq = last_tx_seq;
}

static void q4_push_rx_raw(u8 *q4_buf, const void *pkt, size_t pkt_len)
{
	u32 rx_len = get_unaligned_le32(q4_buf + 0x10);
	u32 w = get_unaligned_le32(q4_buf + 0x0c);
	u32 padded = ((u32)pkt_len + 16U + 7U) & ~7U;
	u32 avail;
	u32 r = get_unaligned_le32(q4_buf + 0x08);

	avail = (r == w) ? (rx_len - 1U) :
		((r < w) ? (rx_len - w - 1U + r) : (r - w - 1U));
	assert(padded < avail);
	if (w + padded <= rx_len) {
		put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, q4_buf + 0x20 + w);
		put_unaligned_le32((u32)pkt_len, q4_buf + 0x20 + w + 4U);
		memcpy(q4_buf + 0x20 + w + 8U, pkt, pkt_len);
		if (padded > pkt_len + 16U)
			memset(q4_buf + 0x20 + w + 8U + pkt_len, 0,
			       padded - pkt_len - 16U);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC,
				   q4_buf + 0x20 + w + padded - 8U);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC,
				   q4_buf + 0x20 + w + padded - 4U);
		put_unaligned_le32((w + padded) % rx_len, q4_buf + 0x0c);
	} else {
		u32 first = rx_len - w;
		u8 *tmp = calloc(1U, padded);

		assert(tmp != NULL);
		put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, tmp);
		put_unaligned_le32((u32)pkt_len, tmp + 4U);
		memcpy(tmp + 8U, pkt, pkt_len);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, tmp + padded - 8U);
		put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, tmp + padded - 4U);
		memcpy(q4_buf + 0x20 + w, tmp, first);
		memcpy(q4_buf + 0x20, tmp + first, padded - first);
		put_unaligned_le32((w + padded) % rx_len, q4_buf + 0x0c);
		free(tmp);
	}
}

static size_t q4_pop_tx_pkt_wrap(u8 *q4_buf, u8 *out_pkt, size_t cap)
{
	u32 rx_len = get_unaligned_le32(q4_buf + 0x10);
	u32 tx_read = get_unaligned_le32(q4_buf + 0x14);
	u32 tx_write = get_unaligned_le32(q4_buf + 0x18);
	u32 tx_len = get_unaligned_le32(q4_buf + 0x1c);
	u8 *tx_base = q4_buf + 0x20 + rx_len;
	u8 hdr[8], ftr[8];
	u32 pkt_len, padded, i;

	assert(tx_read != tx_write);
	for (i = 0U; i < 8U; i++)
		hdr[i] = tx_base[(tx_read + i) % tx_len];
	assert(get_unaligned_le32(hdr) == MTK_CCCI_RB_PKT_HDR_MAGIC);
	pkt_len = get_unaligned_le32(hdr + 4U);
	assert(pkt_len <= cap);
	for (i = 0U; i < pkt_len; i++)
		out_pkt[i] = tx_base[(tx_read + 8U + i) % tx_len];
	padded = (pkt_len + 16U + 7U) & ~7U;
	for (i = 0U; i < 8U; i++)
		ftr[i] = tx_base[(tx_read + padded - 8U + i) % tx_len];
	assert(get_unaligned_le32(ftr) == MTK_CCCI_RB_PKT_FTR_MAGIC);
	assert(get_unaligned_le32(ftr + 4U) == MTK_CCCI_RB_PKT_FTR_MAGIC);
	tx_read = (tx_read + padded) % tx_len;
	put_unaligned_le32(tx_read, q4_buf + 0x14);
	return pkt_len;
}

static size_t build_cmpt_req_pkt(u8 *buf, size_t cap, u32 op_id,
				 const char *path_ascii,
				 const void *para, size_t para_len,
				 const void *wbuf, size_t wlen, u32 argc,
				 u32 data0, u16 seq, u32 reserved)
{
	u8 wp[256];
	size_t wp_len = 0U, off = MTK_CCCI_FS_HDR_SIZE;

	if (path_ascii)
		wp_len = encode_ascii_utf16le(path_ascii, wp, sizeof(wp));
	if (argc >= 1U) {
		put_unaligned_le32((u32)wp_len, buf + off);
		off += 4U;
		if (wp_len > 0U)
			memcpy(buf + off, wp, wp_len);
		off += (wp_len + 3U) & ~3U;
	}
	if (argc >= 2U) {
		put_unaligned_le32((u32)para_len, buf + off);
		off += 4U;
		if (para_len > 0U)
			memcpy(buf + off, para, para_len);
		off += (para_len + 3U) & ~3U;
	}
	if (argc >= 3U) {
		put_unaligned_le32((u32)wlen, buf + off);
		off += 4U;
		if (wlen > 0U)
			memcpy(buf + off, wbuf, wlen);
		off += (wlen + 3U) & ~3U;
	}
	assert(off <= cap);
	write_ccci_hdr_le(buf, data0, (u32)off, MTK_CCCI_CH_FS_RX, seq, true, reserved);
	put_unaligned_le32(op_id, buf + 0x10);
	put_unaligned_le32(argc, buf + 0x14);
	return off;
}

static void test_q4_fs_tx_frag_seq_and_wrap(void)
{
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	struct mtk_ccci_fs_rx_slots *rx_slots;
	struct q4_frag_seq_track tr;
	struct mtk_md1_q4_fs_io io;
	u8 *smem_0x13 = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	u8 *rx_pkt_buf = calloc(1U, MTK_CCCI_FS_MAX_BUF_SIZE);
	u8 *read_buf = calloc(1U, MTK_CCCI_FS_MAX_DATA_CHUNK);
	u8 *reply_buf = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *tx_frag_buf = calloc(1U, 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
	u8 *req_full = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *reasm = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *pattern = calloc(1U, 9000U);
	u8 cmpt[MTK_CCCI_FS_CMPT_PARA_SIZE];
	u8 cmptw[MTK_CCCI_FS_CMPTW_PARA_SIZE];
	u8 tx_pkt[20U + MTK_CCCI_FS_MAX_PKT_SIZE];
	u32 q4_off = 0U, q4_rx = 0U, q4_tx = 0U, q4_span, total = 0U;
	u32 handled = 0U, handled_cnt = 0U, denied_cnt = 0U, i;
	u16 tx_seq = 35U;
	bool policy_stop = false;
	size_t req_len, pkt_len, reasm_off;

	rx_slots = calloc(1U, sizeof(*rx_slots));
	assert(smem_0x13 && rx_slots && rx_pkt_buf && read_buf &&
	       reply_buf && tx_frag_buf && req_full && reasm && pattern);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(
		smem_0x13, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE, false, &total) == 0);
	assert(mtk_ccci_ccism_queue_geom_gen97(
		MTK_CCCI_FS_Q_IDX, false, &q4_off, &q4_rx, &q4_tx) == 0);
	q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;

	memset(&re, 0, sizeof(re));
	for (i = 0U; i < 9000U; i++)
		pattern[i] = (u8)((i * 29U + 7U) & 0xffU);
	memcpy(re.data, pattern, 5036U);
	re.data_len = 5036U;

	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.allow_real_roots = true;
	fs_env.open_file = synth_real_open_file;
	fs_env.handle_class = synth_real_handle_class;
	fs_env.get_size = synth_real_get_size;
	fs_env.seek = synth_real_seek;
	fs_env.read = synth_real_read;
	fs_env.write = synth_real_write;
	fs_env.close = synth_real_close;

	memset(&tr, 0, sizeof(tr));
	memset(&io, 0, sizeof(io));
	io.priv = &tr;
	io.q4_rb = smem_0x13 + q4_off;
	io.q4_span = q4_span;
	io.fs_env = &fs_env;
	io.rx_slots = rx_slots;
	io.rx_pkt_buf = rx_pkt_buf;
	io.rx_pkt_cap = MTK_CCCI_FS_MAX_BUF_SIZE;
	io.read_buf = read_buf;
	io.read_cap = MTK_CCCI_FS_MAX_DATA_CHUNK;
	io.reply_buf = reply_buf;
	io.reply_cap = MTK_CCCI_FS_MAX_FULL_BUF_SIZE;
	io.tx_frag_buf = tx_frag_buf;
	io.tx_frag_cap = 20U + MTK_CCCI_FS_MAX_PKT_SIZE;
	io.tx_seq_io = &tx_seq;
	io.assert_bit = true;
	io.handled_cnt_io = &handled_cnt;
	io.denied_cnt_io = &denied_cnt;
	io.max_poll_pkts = MD1_FS_MAX_POLL_PKTS;
	io.max_denied_pkts = MD1_FS_MAX_DENIED_PKTS;
	io.send_q4 = q4_frag_send_cb;
	io.on_fs_done = q4_frag_done_cb;

	/* 1. Single-fragment op at seq=35, then 5092-byte FS[37] reply at seq=36..37, then seq=38 */
	q4_write_fs_req(smem_0x13 + q4_off, MTK_CCCI_FS_OP_CLOSEALL, 35U,
			NULL, 0U, NULL, 0U, NULL, 0U, 0U);
	memset(cmpt, 0, sizeof(cmpt));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE |
			   MTK_CCCI_FS_CMPT_SEEK | MTK_CCCI_FS_CMPT_READ |
			   MTK_CCCI_FS_CMPT_CLOSE, cmpt + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt + 0x0cU);
	put_unaligned_le32(5036U, cmpt + 0x20U);
	req_len = build_cmpt_req_pkt(req_full, MTK_CCCI_FS_MAX_FULL_BUF_SIZE,
				     MTK_CCCI_FS_OP_CMPT_READ, "X:\\NVRAM\\F37",
				     cmpt, sizeof(cmpt), NULL, 0U, 2U,
				     0x00001234U, 36U, 3U);
	q4_push_rx_raw(smem_0x13 + q4_off, req_full, req_len);
	q4_write_fs_req(smem_0x13 + q4_off, MTK_CCCI_FS_OP_CLOSEALL, 37U,
			NULL, 0U, NULL, 0U, NULL, 0U, 0U);

	assert(mtk_md1_handle_q4_fs(&io, &handled, &policy_stop) == 0);
	assert(handled == 3U && handled_cnt == 3U && !policy_stop);
	assert(tr.send_calls == 4U && tr.done_calls == 3U && tx_seq == 39U);

	/* Pop seq=35 (CLOSEALL) */
	pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
	assert(pkt_len == 32U);
	assert((get_unaligned_le32(tx_pkt) & MTK_CCCI_FS_REQ_SEND_AGAIN) == 0U);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
	assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 35U);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_ASSERT_BIT) != 0U);

	/* Pop FS[37] frag 0 (seq=36, SEND_AGAIN=1) & frag 1 (seq=37, SEND_AGAIN=0) */
	pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
	assert(pkt_len == 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
	assert(get_unaligned_le32(tx_pkt) == (0x00001234U | MTK_CCCI_FS_REQ_SEND_AGAIN));
	assert(get_unaligned_le32(tx_pkt + 0x04U) == pkt_len);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
	assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 36U);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_ASSERT_BIT) != 0U);
	assert(get_unaligned_le32(tx_pkt + 0x0cU) == 3U);
	assert(get_unaligned_le32(tx_pkt + 0x10U) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CMPT_READ));
	memcpy(reasm, tx_pkt, pkt_len);
	reasm_off = pkt_len;

	pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
	assert(pkt_len == 20U + (5092U - 20U - MTK_CCCI_FS_MAX_PKT_SIZE));
	assert(get_unaligned_le32(tx_pkt) == 0x00001234U);
	assert(get_unaligned_le32(tx_pkt + 0x04U) == pkt_len);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_CH_MASK) == MTK_CCCI_CH_FS_TX);
	assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 37U);
	assert((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_ASSERT_BIT) != 0U);
	assert(get_unaligned_le32(tx_pkt + 0x0cU) == 3U);
	assert(get_unaligned_le32(tx_pkt + 0x10U) == (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_CMPT_READ));
	memcpy(reasm + reasm_off, tx_pkt + 20U, pkt_len - 20U);
	reasm_off += pkt_len - 20U;
	assert(reasm_off == 5092U);
	assert(get_unaligned_le32(reasm + 0x34U) == 5036U);
	assert(memcmp(reasm + 0x38U, pattern, 5036U) == 0);

	/* Pop seq=38 (follow-up CLOSEALL) */
	pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
	assert(pkt_len == 32U);
	assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 38U);

	/* 2. Multi-fragment RX reassembly (CMPT_WRITE 5000 B across 2 RX fragments) -> single TX seq=39 */
	re.data_len = 0U;
	memset(re.data, 0, sizeof(re.data));
	memset(cmptw, 0, sizeof(cmptw));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE |
			   MTK_CCCI_FS_CMPT_CLOSE, cmptw + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS, cmptw + 0x0cU);
	put_unaligned_le32(5000U, cmptw + 0x1cU);
	put_unaligned_le32((u32)-1, cmptw + 0x20U);
	req_len = build_cmpt_req_pkt(req_full, MTK_CCCI_FS_MAX_FULL_BUF_SIZE,
				     MTK_CCCI_FS_OP_CMPT_WRITE, "Y:\\NVRAM\\RXFRAG",
				     cmptw, sizeof(cmptw), pattern, 5000U, 3U,
				     0U, 38U, 4U);
	{
		u32 rx_off = 0U, data_len = (u32)(req_len - 20U);
		u8 rx_frag[20U + MTK_CCCI_FS_MAX_PKT_SIZE];

		while (rx_off < data_len) {
			u32 rem = data_len - rx_off;
			u32 chunk = rem > MTK_CCCI_FS_MAX_PKT_SIZE ?
				    MTK_CCCI_FS_MAX_PKT_SIZE : rem;
			bool again = rem > MTK_CCCI_FS_MAX_PKT_SIZE;
			size_t flen = 20U + chunk;

			memcpy(rx_frag, req_full, 20U);
			write_ccci_hdr_le(rx_frag, again ? MTK_CCCI_FS_REQ_SEND_AGAIN : 0U,
					  (u32)flen, MTK_CCCI_CH_FS_RX, 38U, true, 4U);
			memcpy(rx_frag + 20U, req_full + 20U + rx_off, chunk);
			q4_push_rx_raw(smem_0x13 + q4_off, rx_frag, flen);
			rx_off += chunk;
		}
	}
	assert(mtk_md1_handle_q4_fs(&io, &handled, &policy_stop) == 0);
	assert(handled == 1U && tx_seq == 40U && re.data_len == 5000U);
	assert(memcmp(re.data, pattern, 5000U) == 0);
	pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
	assert(pkt_len == 52U);
	assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == 39U);
	assert(get_unaligned_le32(tx_pkt + 0x0cU) == 4U);

	/* 3. Sequence wraparound (0x7ffe -> 0x7fff -> 0) across 3 TX fragments in Q4 handler */
	memcpy(re.data, pattern, 9000U);
	re.data_len = 9000U;
	put_unaligned_le32(9000U, cmpt + 0x20U);
	req_len = build_cmpt_req_pkt(req_full, MTK_CCCI_FS_MAX_FULL_BUF_SIZE,
				     MTK_CCCI_FS_OP_CMPT_READ, "Z:\\NVRAM\\WRAP",
				     cmpt, sizeof(cmpt), NULL, 0U, 2U,
				     0U, 40U, 1U);
	q4_push_rx_raw(smem_0x13 + q4_off, req_full, req_len);
	/* Denied path still increments seq monotonically after wrap */
	req_len = build_cmpt_req_pkt(req_full, MTK_CCCI_FS_MAX_FULL_BUF_SIZE,
				     MTK_CCCI_FS_OP_CMPT_READ, "U:\\mdlpm\\denied",
				     cmpt, sizeof(cmpt), NULL, 0U, 2U,
				     0U, 41U, 2U);
	q4_push_rx_raw(smem_0x13 + q4_off, req_full, req_len);

	tx_seq = 0x7ffeU;
	assert(mtk_md1_handle_q4_fs(&io, &handled, &policy_stop) == 0);
	assert(handled == 2U && denied_cnt == 1U && !policy_stop && tx_seq == 2U);
	{
		static const u16 exp_seq[4] = { 0x7ffeU, 0x7fffU, 0U, 1U };
		u32 k;

		for (k = 0U; k < 4U; k++) {
			u32 w2;

			pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
			w2 = get_unaligned_le32(tx_pkt + 0x08U);
			assert(((w2 & MTK_CCCI_HDR_SEQ_MASK) >> MTK_CCCI_HDR_SEQ_SHIFT) == exp_seq[k]);
			if (k < 2U)
				assert((get_unaligned_le32(tx_pkt) & MTK_CCCI_FS_REQ_SEND_AGAIN) != 0U);
			else
				assert((get_unaligned_le32(tx_pkt) & MTK_CCCI_FS_REQ_SEND_AGAIN) == 0U);
			if (k == 3U)
				assert((s32)get_unaligned_le32(tx_pkt + 0x20U) == MTK_CCCI_FS_ACCESS_DENIED);
		}
	}

	free(smem_0x13);
	free(rx_slots);
	free(rx_pkt_buf);
	free(read_buf);
	free(reply_buf);
	free(tx_frag_buf);
	free(req_full);
	free(reasm);
	free(pattern);
}

static void test_q4_fs_getfiledetail(void)
{
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	u8 wp[700], rep_pkt[256];
	u8 *smem_0x13, *rx_pkt_buf, *reply_buf, *tx_frag_buf;
	struct mtk_ccci_fs_rx_slots *rx_slots;
	struct mtk_md1_q4_fs_io io;
	struct synth_fs_hs_env fenv;
	const char *pclass = NULL;
	size_t wp_len, rep_len = 0U;
	u32 q4_rx, q4_tx, handled_cnt = 0U, denied_cnt = 0U, handled_now = 0U;
	u16 tx_seq = 40U;
	int fs_status = 0;
	bool denied = false, pol_stop = false;
	struct mtk_ccci_fs_req req;
	u8 zero24[MTK_CCCI_FS_FILE_DETAIL_SIZE];

	memset(zero24, 0, sizeof(zero24));
	memset(&re, 0, sizeof(re));
	re.detail_mtime = 0x000000017A8B9C0DULL;
	re.detail_atime = 0x0000000211223344ULL;
	re.detail_ctime = 0x0000000355667788ULL;

	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.allow_real_roots = true;
	fs_env.get_file_detail = synth_real_get_file_detail;

	/* 1. Authorized real roots (Z:/X:/Y:/V:/S: + double-backslash + root dir + T:/W: RO) */
	{
		static const struct {
			const char *wpath;
			const char *exp_host;
			const char *exp_cls;
		} ok_cases[7] = {
			{ "Z:\\\\NVRAM\\\\MP0B_001", "/mnt/vendor/nvdata/md/NVRAM/MP0B_001", "real:z" },
			{ "X:\\\\SUB\\\\ITEM", "/mnt/vendor/protect_f/md/SUB/ITEM", "real:x" },
			{ "Y:\\\\SUB\\\\ITEM", "/mnt/vendor/protect_s/md/SUB/ITEM", "real:y" },
			{ "V:\\\\CMN", "/mnt/vendor/nvdata/md_cmn/CMN", "real:v" },
			{ "S:\\mdota\\cfg", "/mnt/vendor/nvcfg/mdota/cfg", "real:s" },
			{ "Z:\\", "/mnt/vendor/nvdata/md", "real:z" },
			{ "W:\\modem.bin", "/vendor/firmware/modem.bin", "allowed-ro:firmware" },
		};
		u32 k;

		for (k = 0U; k < 7U; k++) {
			wp_len = encode_ascii_utf16le(ok_cases[k].wpath, wp, sizeof(wp));
			q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
					wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
					rep_pkt, sizeof(rep_pkt), &rep_len,
					&fs_status, &denied, &pclass);
			assert(fs_status == MTK_CCCI_FS_NO_ERROR && !denied);
			assert(strcmp(pclass, ok_cases[k].exp_cls) == 0);
			assert(strcmp(re.last_host, ok_cases[k].exp_host) == 0);
			assert(rep_len == 60U);
			assert(get_unaligned_le32(rep_pkt + 0x10U) ==
			       (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETFILEDETAIL));
			assert(get_unaligned_le32(rep_pkt + 0x14U) == 2U);
			assert(get_unaligned_le32(rep_pkt + 0x18U) == 4U);
			assert(get_unaligned_le32(rep_pkt + 0x1cU) == 0U);
			assert(get_unaligned_le32(rep_pkt + 0x20U) == MTK_CCCI_FS_FILE_DETAIL_SIZE);
			assert(get_unaligned_le64(rep_pkt + 0x24U) == re.detail_mtime);
			assert(get_unaligned_le64(rep_pkt + 0x2cU) == re.detail_atime);
			assert(get_unaligned_le64(rep_pkt + 0x34U) == re.detail_ctime);
		}
	}

	/* 2. Missing file (-9), missing parent (-19), symlink (-9), mount escape (-16) zero FS_FileDetail */
	{
		static const struct {
			const char *wpath;
			int exp_rc;
		} err_cases[4] = {
			{ "Z:\\MISSING", MTK_CCCI_FS_FILE_NOT_FOUND },
			{ "Z:\\NO_DIR\\F", MTK_CCCI_FS_PATH_NOT_FOUND },
			{ "Z:\\SYMLINK", MTK_CCCI_FS_FILE_NOT_FOUND },
			{ "Z:\\MNT_ESC", MTK_CCCI_FS_ACCESS_DENIED },
		};
		u32 k;

		for (k = 0U; k < 4U; k++) {
			wp_len = encode_ascii_utf16le(err_cases[k].wpath, wp, sizeof(wp));
			q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
					wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
					rep_pkt, sizeof(rep_pkt), &rep_len,
					&fs_status, &denied, &pclass);
			assert(fs_status == err_cases[k].exp_rc && !denied);
			assert(rep_len == 60U);
			assert((s32)get_unaligned_le32(rep_pkt + 0x1cU) == err_cases[k].exp_rc);
			assert(get_unaligned_le32(rep_pkt + 0x20U) == MTK_CCCI_FS_FILE_DETAIL_SIZE);
			assert(memcmp(rep_pkt + 0x24U, zero24, sizeof(zero24)) == 0);
		}
	}

	/* 3. Denied roots (U:/unknown), traversal escapes, embedded NUL, and bounds */
	{
		u32 before_calls = re.detail_calls;
		static const struct {
			const char *wpath;
			int exp_rc;
			const char *exp_cls;
		} deny_cases[7] = {
			{ "U:\\mdlpm.cfg", MTK_CCCI_FS_ACCESS_DENIED, "sensitive:mdlpm" },
			{ "P:\\outside", MTK_CCCI_FS_PATH_NOT_FOUND, "unknown-drive" },
			{ "Z:\\..\\etc\\passwd", MTK_CCCI_FS_ACCESS_DENIED, "invalid:traversal" },
			{ "X:\\SUB\\..\\..\\protect_f", MTK_CCCI_FS_ACCESS_DENIED, "invalid:traversal" },
			{ "Y:./rel", MTK_CCCI_FS_ACCESS_DENIED, "invalid:traversal" },
			{ "T:\\nvram\\secret", MTK_CCCI_FS_ACCESS_DENIED, "sensitive:token" },
			{ "T:\\", MTK_CCCI_FS_INVALID_FILENAME, "invalid:syntax" },
		};
		u32 k;

		for (k = 0U; k < 7U; k++) {
			wp_len = encode_ascii_utf16le(deny_cases[k].wpath, wp, sizeof(wp));
			q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
					wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
					rep_pkt, sizeof(rep_pkt), &rep_len,
					&fs_status, &denied, &pclass);
			assert(fs_status == deny_cases[k].exp_rc && denied);
			assert(strcmp(pclass, deny_cases[k].exp_cls) == 0);
			assert(rep_len == 60U);
			assert(memcmp(rep_pkt + 0x24U, zero24, sizeof(zero24)) == 0);
		}

		/* Missing/short arg0, missing NUL, embedded NUL, and overlong path */
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, 0U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_PARAM_ERROR && denied && rep_len == 60U);

		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				"Z", 1U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_PARAM_ERROR && denied && rep_len == 60U);

		wp_len = encode_ascii_utf16le("Z:\\NVRAM\\A", wp, sizeof(wp));
		/* Drop trailing UTF-16 NUL */
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				wp, (u32)(wp_len - 2U), NULL, 0U, NULL, 0U, NULL, 0U, 1U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_INVALID_FILENAME && denied && rep_len == 60U);

		/* Embedded NUL smuggling: "Z:\A\0B\0" */
		wp_len = encode_ascii_utf16le("Z:\\A_B", wp, sizeof(wp));
		wp[6] = 0U;
		wp[7] = 0U;
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_INVALID_FILENAME && denied && rep_len == 60U);

		/* Overlong path (> MTK_CCCI_FS_PATH_MAX chars) */
		memset(wp, 0, sizeof(wp));
		wp[0] = (u8)'Z'; wp[2] = (u8)':'; wp[4] = (u8)'\\';
		for (k = 3U; k < 270U; k++)
			wp[k * 2U] = (u8)'A';
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				wp, 271U * 2U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_INVALID_FILENAME && denied && rep_len == 60U);

		/* Default deny mode (allow_real_roots=false) denies Z:/X:/Y:/V: */
		fs_env.allow_real_roots = false;
		wp_len = encode_ascii_utf16le("Z:\\NVRAM\\MP0B_001", wp, sizeof(wp));
		q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETFILEDETAIL,
				wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
				rep_pkt, sizeof(rep_pkt), &rep_len,
				&fs_status, &denied, &pclass);
		assert(fs_status == MTK_CCCI_FS_ACCESS_DENIED && denied &&
		       strcmp(pclass, "sensitive:nvdata") == 0);

		/* Ensure none of the denied/invalid queries invoked VFS stat callback */
		assert(re.detail_calls == before_calls);
	}

	/* 4. Q4 ring integration via mtk_md1_handle_q4_fs() */
	fs_env.allow_real_roots = true;
	smem_0x13 = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	rx_slots = calloc(1U, sizeof(*rx_slots));
	rx_pkt_buf = calloc(1U, MTK_CCCI_FS_MAX_BUF_SIZE);
	reply_buf = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	tx_frag_buf = calloc(1U, 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
	assert(smem_0x13 && rx_slots && rx_pkt_buf && reply_buf && tx_frag_buf);

	{
		struct q4_frag_seq_track tr;
		u32 q4_off = 0U, q4_span = 0U, total = 0U;
		u8 req_pkt_raw[256], tx_pkt[256];
		size_t req_len_raw, tx_len;

		assert(mtk_ccci_ccism_ringbuf_init_gen97(
			smem_0x13, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE, false, &total) == 0);
		assert(mtk_ccci_ccism_queue_geom_gen97(
			MTK_CCCI_FS_Q_IDX, false, &q4_off, &q4_rx, &q4_tx) == 0);
		q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;

		memset(&tr, 0, sizeof(tr));
		memset(&io, 0, sizeof(io));
		io.priv = &tr;
		io.q4_rb = smem_0x13 + q4_off;
		io.q4_span = q4_span;
		io.fs_env = &fs_env;
		io.rx_slots = rx_slots;
		io.rx_pkt_buf = rx_pkt_buf;
		io.rx_pkt_cap = MTK_CCCI_FS_MAX_BUF_SIZE;
		io.reply_buf = reply_buf;
		io.reply_cap = MTK_CCCI_FS_MAX_FULL_BUF_SIZE;
		io.tx_frag_buf = tx_frag_buf;
		io.tx_frag_cap = 20U + MTK_CCCI_FS_MAX_PKT_SIZE;
		io.tx_seq_io = &tx_seq;
		io.handled_cnt_io = &handled_cnt;
		io.denied_cnt_io = &denied_cnt;
		io.max_poll_pkts = 4U;
		io.max_denied_pkts = 4U;
		io.send_q4 = q4_frag_send_cb;
		io.on_fs_done = q4_frag_done_cb;

		tx_seq = 40U;
		req_len_raw = build_cmpt_req_pkt(
			req_pkt_raw, sizeof(req_pkt_raw),
			MTK_CCCI_FS_OP_GETFILEDETAIL, "Z:\\NVRAM\\MP0B_001",
			NULL, 0U, NULL, 0U, 1U, 0U, 40U, 0U);
		q4_push_rx_raw(smem_0x13 + q4_off, req_pkt_raw, req_len_raw);
		assert(mtk_md1_handle_q4_fs(&io, &handled_now, &pol_stop) == 0);
		assert(handled_now == 1U && !pol_stop && tx_seq == 41U);
		assert(tr.send_calls == 1U && tr.done_calls == 1U);
		assert(tr.last_frags == 1U && tr.last_first_seq == 40U &&
		       tr.last_last_seq == 40U);

		tx_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
		assert(tx_len == 60U);
		assert(((get_unaligned_le32(tx_pkt + 0x08U) & MTK_CCCI_HDR_SEQ_MASK) >>
			MTK_CCCI_HDR_SEQ_SHIFT) == 40U);
		assert(get_unaligned_le32(tx_pkt + 0x10U) ==
		       (MTK_CCCI_FS_API_RESP_ID | MTK_CCCI_FS_OP_GETFILEDETAIL));
		assert(get_unaligned_le32(tx_pkt + 0x1cU) == 0U);
		assert(get_unaligned_le64(tx_pkt + 0x24U) == re.detail_mtime);
		assert(get_unaligned_le64(tx_pkt + 0x2cU) == re.detail_atime);
		assert(get_unaligned_le64(tx_pkt + 0x34U) == re.detail_ctime);
	}
	(void)req;
	(void)fenv;

	free(smem_0x13);
	free(rx_slots);
	free(rx_pkt_buf);
	free(reply_buf);
	free(tx_frag_buf);
}

static void test_ccb_split_geometry(void)
{
	struct mtk_md1_lk_layout layout;
	u32 uid, i;
	u64 prev_end;

	memset(&layout, 0, sizeof(layout));
	layout.has_bank4_c = true;
	layout.bank4_c_ap_phy = 0x8a000000ULL;
	layout.bank4_c_md_phy = 0x48000000U;
	layout.bank4_c_size = 0x02960000U;

	/* Negative bounds/alignment checks leave CCB entries invalid */
	mtk_md1_populate_ccb_split(&layout, 0x8a900800ULL, 0x02000000U);
	assert(!layout.c_smem[MTK_SMEM_USER_CCB_DHL].valid);
	mtk_md1_populate_ccb_split(&layout, 0x8a900000ULL, 0x00200000U);
	assert(!layout.c_smem[MTK_SMEM_USER_CCB_DHL].valid);
	mtk_md1_populate_ccb_split(&layout, 0x89f00000ULL, 0x02000000U);
	assert(!layout.c_smem[MTK_SMEM_USER_CCB_DHL].valid);
	mtk_md1_populate_ccb_split(&layout, 0x8b000000ULL, 0x02000000U);
	assert(!layout.c_smem[MTK_SMEM_USER_CCB_DHL].valid);

	/* Valid KingKong 11 ccb_info: 0x8a900000 + 0x2000000 */
	mtk_md1_populate_ccb_split(&layout, 0x8a900000ULL, 0x02000000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_DHL].valid);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_DHL].ap_phy == 0x8a900000ULL);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_DHL].md_view_phy == 0x48900000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_DHL].size == 0x72000U);

	assert(layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].valid);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].ap_phy == 0x8a972000ULL);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].md_view_phy == 0x48972000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].size == 0x8000U);

	assert(layout.c_smem[MTK_SMEM_USER_CCB_META].valid);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_META].ap_phy == 0x8a97a000ULL);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_META].md_view_phy == 0x4897a000U);
	assert(layout.c_smem[MTK_SMEM_USER_CCB_META].size == 0x104000U);

	prev_end = 0x8a900000ULL;
	for (uid = MTK_SMEM_USER_CCB_DHL; uid <= MTK_SMEM_USER_CCB_META; uid++) {
		assert((layout.c_smem[uid].ap_phy & 0xfffULL) == 0ULL);
		assert((layout.c_smem[uid].size & 0xfffU) == 0U);
		assert(layout.c_smem[uid].ap_phy == prev_end);
		prev_end += layout.c_smem[uid].size;
	}
	assert(prev_end == 0x8a900000ULL + 0x17e000ULL);
	assert(prev_end <= layout.c_smem[MTK_SMEM_USER_RAW_DHL].ap_phy);

	for (i = 0; i < 2U; i++) {
		uid = MTK_SMEM_USER_RAW_DHL + i;
		assert(layout.c_smem[uid].valid);
		assert(layout.c_smem[uid].ap_phy == 0x8ab00000ULL);
		assert(layout.c_smem[uid].md_view_phy == 0x48b00000U);
		assert(layout.c_smem[uid].size == 0x1e00000U);
	}
}

static void test_smem_clear_rules_and_bounds(void)
{
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_smem_clear_plan plan;
	u64 expected_nc_bytes = 0, expected_c_bytes = 0;
	u32 i;
	static const u32 nc_clear_ids[] = {
		MTK_SMEM_USER_RAW_DBM, MTK_SMEM_USER_RAW_NETD,
		MTK_SMEM_USER_RAW_USB, MTK_SMEM_USER_RAW_DFD,
		MTK_SMEM_USER_RAW_LWA, MTK_SMEM_USER_RAW_MDCCCI_DBG,
		MTK_SMEM_USER_RAW_MDSS_DBG, MTK_SMEM_USER_RAW_RUNTIME_DATA,
		MTK_SMEM_USER_RAW_FORCE_ASSERT, MTK_SMEM_USER_CCISM_SCP,
		MTK_SMEM_USER_RAW_RESERVED, MTK_SMEM_USER_SMART_LOGGING,
		MTK_SMEM_USER_RAW_UDC_DATA, MTK_SMEM_USER_MD_WIFI_PROXY,
		MTK_SMEM_USER_LOW_POWER, MTK_SMEM_USER_RESERVED,
	};
	static const u32 nc_skip_nclr_ids[] = {
		MTK_SMEM_USER_RAW_CCB_CTRL, MTK_SMEM_USER_RAW_AUDIO,
		MTK_SMEM_USER_CCISM_MCU, MTK_SMEM_USER_CCISM_MCU_EXP,
		MTK_SMEM_USER_RAW_PHY_CAP, MTK_SMEM_USER_RAW_AMMS_POS,
		MTK_SMEM_USER_RAW_ALIGN_PADDING, MTK_SMEM_USER_SECURITY_SMEM,
		MTK_SMEM_USER_MD_DRDI, MTK_SMEM_USER_MD_DATA,
	};
	static const u32 c_clear_ids[] = {
		MTK_SMEM_USER_CCB_DHL, MTK_SMEM_USER_CCB_MD_MONITOR,
		MTK_SMEM_USER_CCB_META, MTK_SMEM_USER_RAW_DHL,
		MTK_SMEM_USER_RAW_MDM, MTK_SMEM_USER_RAW_UDC_DESCTAB,
		MTK_SMEM_USER_MD_NVRAM_CACHE,
	};

	for (i = 0; i < sizeof(nc_clear_ids) / sizeof(nc_clear_ids[0]); i++)
		assert(mtk_md1_smem_clear_policy(false, nc_clear_ids[i]) ==
		       MTK_MD1_SMEM_CLEAR);
	for (i = 0; i < sizeof(nc_skip_nclr_ids) / sizeof(nc_skip_nclr_ids[0]); i++)
		assert(mtk_md1_smem_clear_policy(false, nc_skip_nclr_ids[i]) ==
		       MTK_MD1_SMEM_SKIP_NCLR_FIRST);
	assert(mtk_md1_smem_clear_policy(false, MTK_SMEM_USER_RAW_MD2MD) ==
	       MTK_MD1_SMEM_SKIP_MD3_RELATED);
	assert(mtk_md1_smem_clear_policy(false, 99U) ==
	       MTK_MD1_SMEM_SKIP_UNKNOWN_USER);

	for (i = 0; i < sizeof(c_clear_ids) / sizeof(c_clear_ids[0]); i++)
		assert(mtk_md1_smem_clear_policy(true, c_clear_ids[i]) ==
		       MTK_MD1_SMEM_CLEAR);
	assert(mtk_md1_smem_clear_policy(true, MTK_SMEM_USER_RAW_MD_CONSYS) ==
	       MTK_MD1_SMEM_SKIP_NCLR_FIRST);
	assert(mtk_md1_smem_clear_policy(true, MTK_SMEM_USER_RAW_USIP) ==
	       MTK_MD1_SMEM_SKIP_NCLR_FIRST);
	assert(mtk_md1_smem_clear_policy(true, MTK_SMEM_USER_RAW_MDCCCI_DBG) ==
	       MTK_MD1_SMEM_SKIP_UNKNOWN_USER);

	/* Full measured KK11-shaped NC (17) + C layout */
	memset(&layout, 0, sizeof(layout));
	layout.has_nc_layout = true;
	layout.nc_ap_base = 0x8e000000ULL;
	layout.nc_md_base = 0x40000000U;
	layout.nc_total_size = 0x120000U;

	layout.nc_smem[MTK_SMEM_USER_MD_WIFI_PROXY] =
		(struct mtk_md1_smem_entry_info){ 0x8e000000ULL, 0x40000000U, 0x10000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_MDCCCI_DBG] =
		(struct mtk_md1_smem_entry_info){ 0x8e010000ULL, 0x40010000U, 0x800U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_MDSS_DBG] =
		(struct mtk_md1_smem_entry_info){ 0x8e010800ULL, 0x40010800U, 0x3800U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_RESERVED] =
		(struct mtk_md1_smem_entry_info){ 0x8e014000ULL, 0x40014000U, 0xa800U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_RUNTIME_DATA] =
		(struct mtk_md1_smem_entry_info){ 0x8e01e800ULL, 0x4001e800U, 0x1000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_FORCE_ASSERT] =
		(struct mtk_md1_smem_entry_info){ 0x8e01f800ULL, 0x4001f800U, 0x400U, true };
	layout.nc_smem[MTK_SMEM_USER_LOW_POWER] =
		(struct mtk_md1_smem_entry_info){ 0x8e01fc00ULL, 0x4001fc00U, 0x200U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_DBM] =
		(struct mtk_md1_smem_entry_info){ 0x8e01fe00ULL, 0x4001fe00U, 0x200U, true };
	layout.nc_smem[MTK_SMEM_USER_CCISM_SCP] =
		(struct mtk_md1_smem_entry_info){ 0x8e020000ULL, 0x40020000U, 0x8000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_CCB_CTRL] =
		(struct mtk_md1_smem_entry_info){ 0x8e028000ULL, 0x40028000U, 0x1000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_NETD] =
		(struct mtk_md1_smem_entry_info){ 0x8e029000ULL, 0x40029000U, 0x2000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_USB] =
		(struct mtk_md1_smem_entry_info){ 0x8e02b000ULL, 0x4002b000U, 0x1000U, true };
	layout.nc_smem[MTK_SMEM_USER_RAW_AUDIO] =
		(struct mtk_md1_smem_entry_info){ 0x8e02c000ULL, 0x4002c000U, 0xd000U, true };
	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU] =
		(struct mtk_md1_smem_entry_info){ 0x8e039000ULL, 0x40039000U, 0xb4400U, true };
	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU_EXP] =
		(struct mtk_md1_smem_entry_info){ 0x8e0ed400ULL, 0x400ed400U, 0x1e400U, true };
	layout.nc_smem[MTK_SMEM_USER_RESERVED] =
		(struct mtk_md1_smem_entry_info){ 0x8e10b800ULL, 0x4010b800U, 0x4800U, true };
	layout.nc_smem[MTK_SMEM_USER_MD_DRDI] =
		(struct mtk_md1_smem_entry_info){ 0x8e110000ULL, 0x40110000U, 0x10000U, true };

	layout.has_bank4_c = true;
	layout.bank4_c_ap_phy = 0x8a000000ULL;
	layout.bank4_c_md_phy = 0x48000000U;
	layout.bank4_c_size = 0x02960000U;
	layout.c_smem[MTK_SMEM_USER_RAW_MD_CONSYS] =
		(struct mtk_md1_smem_entry_info){ 0x8a000000ULL, 0x48000000U, 0x180000U, true };
	layout.c_smem[MTK_SMEM_USER_MD_NVRAM_CACHE] =
		(struct mtk_md1_smem_entry_info){ 0x8a180000ULL, 0x48180000U, 0x700000U, true };
	layout.c_smem[MTK_SMEM_USER_RAW_USIP] =
		(struct mtk_md1_smem_entry_info){ 0x8c900000ULL, 0x4a900000U, 0x60000U, true };
	mtk_md1_populate_ccb_split(&layout, 0x8a900000ULL, 0x02000000U);

	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0x8a000000ULL, 0x02960000ULL, true,
					     &plan) == 0);
	assert(plan.nc_clear_cnt == 12U);
	assert(plan.c_clear_cnt == 5U);
	assert(plan.count == 17U);
	assert(plan.nclr_first_skip_cnt == 7U);

	expected_nc_bytes = 0x10000ULL + 0x800ULL + 0x3800ULL + 0xa800ULL +
			    0x1000ULL + 0x400ULL + 0x200ULL + 0x200ULL +
			    0x8000ULL + 0x2000ULL + 0x1000ULL + 0x4800ULL;
	expected_c_bytes = 0x700000ULL + 0x72000ULL + 0x8000ULL +
			   0x104000ULL + 0x1e00000ULL;
	assert(plan.total_clear_bytes == expected_nc_bytes + expected_c_bytes);

	for (i = 0; i < plan.count; i++) {
		if (!plan.items[i].is_cacheable) {
			assert(plan.items[i].uid != MTK_SMEM_USER_RAW_CCB_CTRL &&
			       plan.items[i].uid != MTK_SMEM_USER_RAW_AUDIO &&
			       plan.items[i].uid != MTK_SMEM_USER_CCISM_MCU &&
			       plan.items[i].uid != MTK_SMEM_USER_CCISM_MCU_EXP &&
			       plan.items[i].uid != MTK_SMEM_USER_MD_DRDI);
		} else {
			assert(plan.items[i].uid != MTK_SMEM_USER_RAW_MD_CONSYS &&
			       plan.items[i].uid != MTK_SMEM_USER_RAW_USIP);
		}
	}

	/* Reservation/no-map proofs */
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, false,
					     0x8a000000ULL, 0x02960000ULL, true,
					     &plan) == -ENODEV);
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0x8a000000ULL, 0x02960000ULL, false,
					     &plan) == -ENODEV);
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0x8e000000ULL, 0x02960000ULL, true,
					     &plan) == -EFAULT);

	/* Out-of-bounds NC region proof */
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x110000ULL, true,
					     0x8a000000ULL, 0x02960000ULL, true,
					     &plan) == -ERANGE);

	/* Out-of-bounds C region proof */
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0x8a000000ULL, 0x02900000ULL, true,
					     &plan) == -ERANGE);

	/* Non-alias overlap proof (e.g., overlapping CCB_MD_MONITOR onto CCB_DHL) */
	layout.c_smem[MTK_SMEM_USER_CCB_MD_MONITOR].ap_phy = 0x8a900000ULL;
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0x8a000000ULL, 0x02960000ULL, true,
					     &plan) == -EFAULT);
}

static bool find_smem_tlv(const u8 *buf, size_t total_len, u8 target_fid,
			  u8 *mask_out, u8 *ver_out, u32 *dlen_out,
			  u32 *w0_out, u32 *w1_out)
{
	size_t pos = 0;

	while (pos + 8U <= total_len) {
		u8 fid = buf[pos + 0U];
		u8 sinfo = buf[pos + 1U];
		u32 dlen = get_unaligned_le32(buf + pos + 4U);

		pos += 8U;
		if (dlen > total_len - pos)
			return false;
		if (fid == target_fid) {
			*mask_out = sinfo & 0x0fU;
			*ver_out = (sinfo >> 4) & 0x0fU;
			*dlen_out = dlen;
			if (dlen >= 8U) {
				*w0_out = get_unaligned_le32(buf + pos + 0U);
				*w1_out = get_unaligned_le32(buf + pos + 4U);
			}
			return true;
		}
		pos += dlen;
	}
	return false;
}

static void test_ccism_scp_feature14(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;
	struct mtk_md1_smem_clear_plan plan;
	u8 mask = 0, ver = 0;
	u32 dlen = 0, w0 = 0, w1 = 0;
	u8 *ent;
	u32 nent;

	/* 1. Valid LK 0x10 region (0x8e020000+0x8000 -> 0x40020000+0x8000) */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	layout.nc_smem[MTK_SMEM_USER_CCISM_SCP] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8e020000ULL,
		.md_view_phy = 0x40020000U,
		.size = 0x8000U,
		.valid = true,
	};
	assert(mtk_md1_build_smem_clear_plan(&layout,
					     0x8e000000ULL, 0x120000ULL, true,
					     0ULL, 0ULL, false, &plan) == 0);
	add_full_synth_runtime_fields(&layout);

	/* Supported (MUST_SUPPORT) and Optional (OPTIONAL_SUPPORT) yield 8B TLV */
	for (nent = 0; nent < 2U; nent++) {
		memset(feats, 0, sizeof(feats));
		feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
		feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
		feats[MTK_CCCI_FT_CCISM_SMEM] = (nent == 0U) ?
			MTK_CCCI_FEAT_MUST_SUPPORT : MTK_CCCI_FEAT_OPTIONAL_SUPPORT;

		memset(&env, 0, sizeof(env));
		env.now_ms = 1000ULL;
		env.hs1_advance_ms = 50ULL;
		env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
		build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
				MTK_CCCI_MD_FEATURE_PATTERN);
		env.ctrl_count = 1U;
		env.ctrl_advance_ms[0] = 50ULL;
		env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
		write_ccci_hdr_le(env.ctrl_pkts[0], 0x11112222U,
				  MTK_CCCI_MSG_MD_NORMAL_BOOT,
				  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
		init_default_ops(&env, &ops);
		assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
		assert(hs.hs2_sent && hs.hs3_verified);
		assert((hs.hs2_res.announced_smem_mask &
			(1ULL << MTK_SMEM_USER_CCISM_SCP)) != 0ULL);
		assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
				     MTK_CCCI_FT_CCISM_SMEM, &mask, &ver,
				     &dlen, &w0, &w1));
		assert(mask == MTK_CCCI_FEAT_MUST_SUPPORT && ver == 0U && dlen == 8U);
		assert(w0 == 0x40020000U && w1 == 0x8000U);
	}

	/* 2. Unsupported by modem (NOT_SUPPORT) stays 0B even without 0x10 */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	add_full_synth_runtime_fields(&layout);
	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCISM_SMEM] = MTK_CCCI_FEAT_NOT_SUPPORT;
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x11112222U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert((hs.hs2_res.announced_smem_mask &
		(1ULL << MTK_SMEM_USER_CCISM_SCP)) == 0ULL);
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_CCISM_SMEM, &mask, &ver, &dlen, &w0, &w1));
	assert(mask == MTK_CCCI_FEAT_NOT_SUPPORT && dlen == 0U);

	/* 3. Missing 0x10 when MD wants OPTIONAL or MUST -> -ENODATA, no HS2 TX */
	for (nent = 0; nent < 2U; nent++) {
		memset(&env, 0, sizeof(env));
		env.now_ms = 1000ULL;
		env.hs1_advance_ms = 50ULL;
		env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
		feats[MTK_CCCI_FT_CCISM_SMEM] = (nent == 0U) ?
			MTK_CCCI_FEAT_OPTIONAL_SUPPORT : MTK_CCCI_FEAT_MUST_SUPPORT;
		build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
				MTK_CCCI_MD_FEATURE_PATTERN);
		init_default_ops(&env, &ops);
		assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
		assert((hs.unknowns.missing_feature_mask &
			(1ULL << MTK_CCCI_FT_CCISM_SMEM)) != 0ULL);
		assert((hs.unknowns.missing_smem_user_mask &
			(1ULL << MTK_SMEM_USER_CCISM_SCP)) != 0ULL);
		assert(!hs.hs2_sent && env.send_hs2_calls == 0U);
	}

	/* 4. Invalid/out-of-bounds/c_smem-only 0x10 -> -ENODATA, no HS2 TX */
	layout.nc_smem[MTK_SMEM_USER_CCISM_SCP] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8e020000ULL,
		.md_view_phy = 0x48000000U, /* exceeds Bank4 NC window */
		.size = 0x8000U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	layout.nc_smem[MTK_SMEM_USER_CCISM_SCP].valid = false;
	layout.c_smem[MTK_SMEM_USER_CCISM_SCP] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8a020000ULL,
		.md_view_phy = 0x48020000U,
		.size = 0x8000U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	/* 5. Malformed LK nc_smem_layout (zero ap_phy/size ignored; overflow -> -EFAULT) */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	ent = tag_buf + 240U + 10U * MD1_LK_SMEM_ENTRY_BYTES;
	put_smem_ent(ent, 0ULL, MTK_SMEM_USER_CCISM_SCP, 0x8000U, 1U, 0x20000U);
	put_lk_tag(tag_buf, 164U, "nc_smem_layout", 240U,
		   11U * MD1_LK_SMEM_ENTRY_BYTES, 240U + 11U * MD1_LK_SMEM_ENTRY_BYTES);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	assert(!layout.nc_smem[MTK_SMEM_USER_CCISM_SCP].valid);

	put_smem_ent(ent, 0xffffffffffffc000ULL, MTK_SMEM_USER_CCISM_SCP,
		     0x8000U, 1U, 0x20000U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == -EFAULT);

	put_smem_ent(ent, 0x8e020000ULL, MTK_SMEM_USER_CCISM_SCP,
		     0x8000U, 1U, 0xbffffff0U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == -EFAULT);
}

static void test_ccif_smem_feature2(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;
	u8 mask = 0, ver = 0;
	u32 dlen = 0, w0 = 0, w1 = 0, total_ring = 0;
	u32 ring_expected = mtk_ccci_ccism_ringbuf_total_size_gen97(false);
	u8 *smem_0x13;
	u8 *ent;

	assert(ring_expected == MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	assert(ring_expected == 737920U);

	/* 1. Valid KK11 LK 0x13 (0x8e039000+0xb4400) announces ring total 0xb4280 */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	add_full_synth_runtime_fields(&layout);

	smem_0x13 = calloc(1U, layout.nc_smem[MTK_SMEM_USER_CCISM_MCU].size);
	assert(smem_0x13 != NULL);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(
		       smem_0x13, layout.nc_smem[MTK_SMEM_USER_CCISM_MCU].size,
		       false, &total_ring) == 0);
	assert(total_ring == ring_expected);
	free(smem_0x13);

	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_EXCEPTION_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_CCISM_SMEM_EXP] = MTK_CCCI_FEAT_MUST_SUPPORT;

	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x11112222U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs2_sent && hs.hs3_verified);
	assert((hs.hs2_res.announced_smem_mask &
		(1ULL << MTK_SMEM_USER_CCISM_MCU)) != 0ULL);
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_CCIF_SMEM, &mask, &ver,
			     &dlen, &w0, &w1));
	assert(mask == MTK_CCCI_FEAT_MUST_SUPPORT && ver == 0U && dlen == 8U);
	assert(w0 == 0x40039000U && w1 == 0x000b4280U);
	/* Regression: EXP region stays 0x1e400 */
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_CCISM_SMEM_EXP, &mask, &ver,
			     &dlen, &w0, &w1));
	assert(w0 == 0x400ed400U && w1 == 0x0001e400U);

	/* 2. Unsupported by modem (NOT_SUPPORT) stays 0B even without 0x13 */
	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU].valid = false;
	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU].size = 0U;
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_NOT_SUPPORT;
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x11112222U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert((hs.hs2_res.announced_smem_mask &
		(1ULL << MTK_SMEM_USER_CCISM_MCU)) == 0ULL);
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_CCIF_SMEM, &mask, &ver,
			     &dlen, &w0, &w1));
	assert(mask == MTK_CCCI_FEAT_NOT_SUPPORT && dlen == 0U);

	/* 3. Missing, undersized (< 0xb4280), out-of-bounds, or c_smem-only 0x13 -> -ENODATA */
	feats[MTK_CCCI_FT_CCIF_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert((hs.unknowns.missing_feature_mask &
		(1ULL << MTK_CCCI_FT_CCIF_SMEM)) != 0ULL);
	assert((hs.unknowns.missing_smem_user_mask &
		(1ULL << MTK_SMEM_USER_CCISM_MCU)) != 0ULL);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8e039000ULL,
		.md_view_phy = 0x40039000U,
		.size = ring_expected - 1U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8e039000ULL,
		.md_view_phy = 0x48000000U,
		.size = 0xb4400U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	layout.nc_smem[MTK_SMEM_USER_CCISM_MCU].valid = false;
	layout.c_smem[MTK_SMEM_USER_CCISM_MCU] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8a039000ULL,
		.md_view_phy = 0x48039000U,
		.size = 0xb4400U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	/* 4. LK layout overflow for 0x13 -> -EFAULT */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	ent = tag_buf + 240U + 7U * MD1_LK_SMEM_ENTRY_BYTES;
	put_smem_ent(ent, 0x8e039000ULL, MTK_SMEM_USER_CCISM_MCU,
		     0xb4400U, 1U, 0xbffffff0U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == -EFAULT);
}

static void test_lwa_smem_feature25(void)
{
	u8 tag_buf[2048];
	u8 feats[MTK_CCCI_FEATURE_COUNT];
	struct mtk_md1_lk_layout layout;
	struct mtk_md1_hs_ctx hs;
	struct synth_ccif_env env;
	struct mtk_md1_ccif_ops ops;
	u8 mask = 0, ver = 0;
	u32 dlen = 0, w0 = 1U, w1 = 1U;
	u32 smem_len_no_lwa;

	/* 1. Unmapped 0x0b (KK11): MUST_SUPPORT + {0, 0} (8B) and no -ENODATA */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	add_full_synth_runtime_fields(&layout);
	assert(!layout.nc_smem[MTK_SMEM_USER_RAW_LWA].valid);

	memset(feats, 0, sizeof(feats));
	feats[MTK_CCCI_FT_BOOT_INFO] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_EXCEPTION_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	feats[MTK_CCCI_FT_LWA_SMEM] = MTK_CCCI_FEAT_OPTIONAL_SUPPORT;

	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x12345678U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs2_sent && hs.hs3_verified);
	assert(hs.unknowns.missing_feature_mask == 0ULL);
	assert(hs.unknowns.missing_smem_user_mask == 0ULL);
	assert((hs.hs2_res.announced_smem_mask &
		(1ULL << MTK_SMEM_USER_RAW_LWA)) == 0ULL);
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_LWA_SMEM, &mask, &ver,
			     &dlen, &w0, &w1));
	assert(mask == MTK_CCCI_FEAT_MUST_SUPPORT && ver == 0U && dlen == 8U);
	assert(w0 == 0U && w1 == 0U);
	smem_len_no_lwa = hs.hs2_res.smem_len;

	/* 2. MD MUST_SUPPORT with unmapped 0x0b succeeds with {0, 0} */
	feats[MTK_CCCI_FT_LWA_SMEM] = MTK_CCCI_FEAT_MUST_SUPPORT;
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x12345678U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert(hs.hs2_res.smem_len == smem_len_no_lwa);

	/* 3. Valid Bank4-NC 0x0b announces {md_view_phy, size} */
	layout.nc_smem[MTK_SMEM_USER_RAW_LWA] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8e0f0000ULL,
		.md_view_phy = 0x400f0000U,
		.size = 0x8000U,
		.valid = true,
	};
	memset(&env, 0, sizeof(env));
	env.now_ms = 1000ULL;
	env.hs1_advance_ms = 50ULL;
	env.hs1_len = MTK_CCCI_HS1_FULL_SIZE;
	build_synth_hs1(env.hs1_pkt, feats, MTK_CCCI_MD_FEATURE_PATTERN,
			MTK_CCCI_MD_FEATURE_PATTERN);
	env.ctrl_count = 1U;
	env.ctrl_advance_ms[0] = 50ULL;
	env.ctrl_lens[0] = MTK_CCCI_HDR_SIZE;
	write_ccci_hdr_le(env.ctrl_pkts[0], 0x12345678U,
			  MTK_CCCI_MSG_MD_NORMAL_BOOT,
			  MTK_CCCI_CH_CONTROL_RX, 0U, false, 0x00010001U);
	init_default_ops(&env, &ops);
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == 0);
	assert((hs.hs2_res.announced_smem_mask &
		(1ULL << MTK_SMEM_USER_RAW_LWA)) != 0ULL);
	assert(find_smem_tlv(env.sent_smem, env.sent_smem_len,
			     MTK_CCCI_FT_LWA_SMEM, &mask, &ver,
			     &dlen, &w0, &w1));
	assert(mask == MTK_CCCI_FEAT_MUST_SUPPORT && dlen == 8U);
	assert(w0 == 0x400f0000U && w1 == 0x8000U);

	/* 4. Non-empty out-of-bounds or c_smem-only 0x0b -> -ENODATA */
	env.send_hs2_calls = 0U;
	layout.nc_smem[MTK_SMEM_USER_RAW_LWA].md_view_phy = 0x48000000U;
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert((hs.unknowns.missing_feature_mask &
		(1ULL << MTK_CCCI_FT_LWA_SMEM)) != 0ULL);
	assert((hs.unknowns.missing_smem_user_mask &
		(1ULL << MTK_SMEM_USER_RAW_LWA)) != 0ULL);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);

	layout.nc_smem[MTK_SMEM_USER_RAW_LWA].valid = false;
	layout.c_smem[MTK_SMEM_USER_RAW_LWA] = (struct mtk_md1_smem_entry_info){
		.ap_phy = 0x8a0f0000ULL,
		.md_view_phy = 0x480f0000U,
		.size = 0x8000U,
		.valid = true,
	};
	assert(mtk_md1_run_hs_sequence(&hs, &layout, &ops, true) == -ENODATA);
	assert(!hs.hs2_sent && env.send_hs2_calls == 0U);
}

static void put_le32_buf(u8 *dst, u32 v)
{
	dst[0] = (u8)(v & 0xffU);
	dst[1] = (u8)((v >> 8) & 0xffU);
	dst[2] = (u8)((v >> 16) & 0xffU);
	dst[3] = (u8)((v >> 24) & 0xffU);
}

static void put_le64_buf(u8 *dst, u64 v)
{
	put_le32_buf(dst, (u32)(v & 0xffffffffULL));
	put_le32_buf(dst + 4, (u32)(v >> 32));
}

static void test_phy_cap_indicators(void)
{
	u8 tag_buf[2048];
	u8 *ent;
	char msg[160];
	struct mtk_md1_lk_layout layout;
	struct mtk_ccci_hs2_cfg cfg;

	/* 1. Absent md1_sib_info / md1_phy_cap / RAW_PHY_CAP slot */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 3U, &layout) == 0);
	assert(!layout.has_sib_tag && !layout.has_sib_size && layout.sib_size == 0U);
	assert(!layout.has_phy_cap_tag && layout.phy_cap_size == 0U);
	assert(!layout.nc_smem[MTK_SMEM_USER_RAW_PHY_CAP].valid);
	assert(mtk_md1_format_phy_cap_indicators(&layout, msg, sizeof(msg)) > 0);
	assert(strcmp(msg,
		      "md1_sib_info=(tag=0,nz=0,size=0) md1_phy_cap=(tag=0,size=0) smem_phy_cap=(valid=0,size=0)") == 0);

	/* 2. Present zero-sized md1_sib_info and md1_phy_cap */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	put_lk_tag(tag_buf, 164U, "nc_smem_layout", 240U,
		   10U * MD1_LK_SMEM_ENTRY_BYTES, 1280U);
	memset(tag_buf + 1440U, 0, 24U);
	put_lk_tag(tag_buf, 1280U, "md1_sib_info", 1440U, 16U, 1360U);
	put_lk_tag(tag_buf, 1360U, "md1_phy_cap", 1460U, 4U, 0U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 5U, &layout) == 0);
	assert(layout.has_sib_tag && !layout.has_sib_size && layout.sib_size == 0U);
	assert(layout.has_phy_cap_tag && layout.phy_cap_size == 0U);
	assert(mtk_md1_format_phy_cap_indicators(&layout, msg, sizeof(msg)) > 0);
	assert(strcmp(msg,
		      "md1_sib_info=(tag=1,nz=0,size=0) md1_phy_cap=(tag=1,size=0) smem_phy_cap=(valid=0,size=0)") == 0);

	/* 3. Non-zero tags + RAW_PHY_CAP SMEM slot; sanitized output & unchanged HS2 FT */
	build_synth_lk_tags(tag_buf, true, MTK_CCCI_SMEM_RUNTIME_TOTAL_SZ);
	ent = tag_buf + 240U + 10U * MD1_LK_SMEM_ENTRY_BYTES;
	put_smem_ent(ent, 0x8e0f8000ULL, MTK_SMEM_USER_RAW_PHY_CAP,
		     0x100000U, 1U, 0xf8000U);
	put_lk_tag(tag_buf, 164U, "nc_smem_layout", 240U,
		   11U * MD1_LK_SMEM_ENTRY_BYTES, 1280U);
	put_le64_buf(tag_buf + 1440U, 0x8f000000ULL);
	put_le32_buf(tag_buf + 1448U, 0x1800000U);
	put_lk_tag(tag_buf, 1280U, "md1_sib_info", 1440U, 16U, 1360U);
	put_le32_buf(tag_buf + 1460U, 0x200000U);
	put_lk_tag(tag_buf, 1360U, "md1_phy_cap", 1460U, 4U, 0U);
	assert(mtk_md1_parse_lk_layout_buf(tag_buf, sizeof(tag_buf), 5U, &layout) == 0);
	assert(layout.has_sib_tag && layout.has_sib_size && layout.sib_size == 0x1800000U);
	assert(layout.has_phy_cap_tag && layout.phy_cap_size == 0x200000U);
	assert(layout.nc_smem[MTK_SMEM_USER_RAW_PHY_CAP].valid);
	assert(layout.nc_smem[MTK_SMEM_USER_RAW_PHY_CAP].size == 0x100000U);
	assert(mtk_md1_format_phy_cap_indicators(&layout, msg, sizeof(msg)) > 0);
	assert(strcmp(msg,
		      "md1_sib_info=(tag=1,nz=1,size=25165824) md1_phy_cap=(tag=1,size=2097152) smem_phy_cap=(valid=1,size=1048576)") == 0);
	assert(strstr(msg, "8f000000") == NULL && strstr(msg, "8e0f8000") == NULL);

	mtk_ccci_hs2_cfg_init_gen97(&cfg);
	assert(cfg.ap_features[MTK_CCCI_FT_MD_PHY_CAPTURE].support_mask ==
	       MTK_CCCI_FEAT_NOT_SUPPORT);
}

static void test_q4_fs_rx_frag_poll_boundary(void)
{
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	struct q4_frag_seq_track tr;
	struct mtk_md1_q4_fs_io io;
	struct mtk_ccci_fs_rx_slots *rx_slots;
	u8 *smem_0x13 = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	u8 *rx_pkt_buf = calloc(1U, MTK_CCCI_FS_MAX_BUF_SIZE);
	u8 *read_buf = calloc(1U, MTK_CCCI_FS_MAX_DATA_CHUNK);
	u8 *reply_buf = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *tx_frag_buf = calloc(1U, 20U + MTK_CCCI_FS_MAX_PKT_SIZE);
	u8 *req_full = calloc(1U, MTK_CCCI_FS_MAX_FULL_BUF_SIZE);
	u8 *pattern = calloc(1U, 5000U);
	u8 cmptw[MTK_CCCI_FS_CMPTW_PARA_SIZE];
	u8 tx_pkt[20U + MTK_CCCI_FS_MAX_PKT_SIZE];
	u32 q4_off = 0U, q4_rx = 0U, q4_tx = 0U, q4_span, total = 0U;
	u32 handled = 0U, handled_cnt = 0U, denied_cnt = 0U, i;
	u16 tx_seq = 0U;
	bool policy_stop = false;
	size_t req_len, pkt_len;

	rx_slots = calloc(1U, sizeof(*rx_slots));
	assert(smem_0x13 && rx_slots && rx_pkt_buf && read_buf &&
	       reply_buf && tx_frag_buf && req_full && pattern);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(
		smem_0x13, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE, false, &total) == 0);
	assert(mtk_ccci_ccism_queue_geom_gen97(
		MTK_CCCI_FS_Q_IDX, false, &q4_off, &q4_rx, &q4_tx) == 0);
	q4_span = MTK_CCCI_RINGBUF_CTL_LEN + q4_rx + q4_tx;

	memset(&re, 0, sizeof(re));
	for (i = 0U; i < 5000U; i++)
		pattern[i] = (u8)((i * 17U + 3U) & 0xffU);

	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.allow_real_roots = true;
	fs_env.open_file = synth_real_open_file;
	fs_env.handle_class = synth_real_handle_class;
	fs_env.get_size = synth_real_get_size;
	fs_env.seek = synth_real_seek;
	fs_env.read = synth_real_read;
	fs_env.write = synth_real_write;
	fs_env.close = synth_real_close;

	memset(&tr, 0, sizeof(tr));
	memset(&io, 0, sizeof(io));
	io.priv = &tr;
	io.q4_rb = smem_0x13 + q4_off;
	io.q4_span = q4_span;
	io.fs_env = &fs_env;
	io.rx_slots = rx_slots;
	io.rx_pkt_buf = rx_pkt_buf;
	io.rx_pkt_cap = MTK_CCCI_FS_MAX_BUF_SIZE;
	io.read_buf = read_buf;
	io.read_cap = MTK_CCCI_FS_MAX_DATA_CHUNK;
	io.reply_buf = reply_buf;
	io.reply_cap = MTK_CCCI_FS_MAX_FULL_BUF_SIZE;
	io.tx_frag_buf = tx_frag_buf;
	io.tx_frag_cap = 20U + MTK_CCCI_FS_MAX_PKT_SIZE;
	io.tx_seq_io = &tx_seq;
	io.assert_bit = true;
	io.handled_cnt_io = &handled_cnt;
	io.denied_cnt_io = &denied_cnt;
	io.max_poll_pkts = MD1_FS_MAX_POLL_PKTS;
	io.max_denied_pkts = MD1_FS_MAX_DENIED_PKTS;
	io.send_q4 = q4_frag_send_cb;
	io.on_fs_done = q4_frag_done_cb;

	/* Fill max_poll_pkts - 1 single-packet ops, then a 2-frag CMPT_WRITE */
	for (i = 0U; i < MD1_FS_MAX_POLL_PKTS - 1U; i++) {
		q4_write_fs_req(smem_0x13 + q4_off, MTK_CCCI_FS_OP_CLOSEALL,
				(u16)i, NULL, 0U, NULL, 0U, NULL, 0U, 0U);
	}

	memset(cmptw, 0, sizeof(cmptw));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE |
			   MTK_CCCI_FS_CMPT_CLOSE, cmptw + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS, cmptw + 0x0cU);
	put_unaligned_le32(5000U, cmptw + 0x1cU);
	put_unaligned_le32((u32)-1, cmptw + 0x20U);
	req_len = build_cmpt_req_pkt(req_full, MTK_CCCI_FS_MAX_FULL_BUF_SIZE,
				     MTK_CCCI_FS_OP_CMPT_WRITE, "Z:\\NVRAM\\BNDY",
				     cmptw, sizeof(cmptw), pattern, 5000U, 3U,
				     0U, (u16)(MD1_FS_MAX_POLL_PKTS - 1U), 4U);
	{
		u32 rx_off = 0U, data_len = (u32)(req_len - 20U);
		u8 rx_frag[20U + MTK_CCCI_FS_MAX_PKT_SIZE];

		while (rx_off < data_len) {
			u32 rem = data_len - rx_off;
			u32 chunk = rem > MTK_CCCI_FS_MAX_PKT_SIZE ?
				    MTK_CCCI_FS_MAX_PKT_SIZE : rem;
			bool again = rem > MTK_CCCI_FS_MAX_PKT_SIZE;
			size_t flen = 20U + chunk;

			memcpy(rx_frag, req_full, 20U);
			write_ccci_hdr_le(rx_frag, again ? MTK_CCCI_FS_REQ_SEND_AGAIN : 0U,
					  (u32)flen, MTK_CCCI_CH_FS_RX,
					  (u16)(MD1_FS_MAX_POLL_PKTS - 1U), true, 4U);
			memcpy(rx_frag + 20U, req_full + 20U + rx_off, chunk);
			q4_push_rx_raw(smem_0x13 + q4_off, rx_frag, flen);
			rx_off += chunk;
		}
	}

	/* Batch 1 hits SEND_AGAIN on packet #16: must return 0, never -EAGAIN */
	assert(mtk_md1_handle_q4_fs(&io, &handled, &policy_stop) == 0);
	assert(handled == MD1_FS_MAX_POLL_PKTS - 1U);
	assert(handled_cnt == MD1_FS_MAX_POLL_PKTS - 1U);
	assert(io.err_stage == MTK_MD1_Q4_ERR_NONE);
	assert(!policy_stop && re.data_len == 0U);

	/* Batch 2 consumes final fragment and completes the CMPT_WRITE */
	handled = 0U;
	assert(mtk_md1_handle_q4_fs(&io, &handled, &policy_stop) == 0);
	assert(handled == 1U && handled_cnt == MD1_FS_MAX_POLL_PKTS);
	assert(io.err_stage == MTK_MD1_Q4_ERR_NONE && !policy_stop);
	assert(re.data_len == 5000U);
	assert(memcmp(re.data, pattern, 5000U) == 0);

	for (i = 0U; i < MD1_FS_MAX_POLL_PKTS; i++) {
		pkt_len = q4_pop_tx_pkt_wrap(smem_0x13 + q4_off, tx_pkt, sizeof(tx_pkt));
		assert(pkt_len >= 32U);
	}

	free(smem_0x13);
	free(rx_slots);
	free(rx_pkt_buf);
	free(read_buf);
	free(reply_buf);
	free(tx_frag_buf);
	free(req_full);
	free(pattern);
}

struct synth_q5_env {
	size_t rx_delivered[MTK_CCCI_Q5_PORT_COUNT];
	u8 last_payload[MTK_CCCI_Q5_PORT_COUNT][256];
	size_t last_len[MTK_CCCI_Q5_PORT_COUNT];
	bool last_open[MTK_CCCI_Q5_PORT_COUNT];
	u32 ccif_send_cnt;
};

static int synth_q5_deliver(void *priv, size_t port_idx, const u8 *payload,
			    size_t payload_len, bool is_open)
{
	struct synth_q5_env *env = priv;

	assert(port_idx < MTK_CCCI_Q5_PORT_COUNT);
	env->rx_delivered[port_idx]++;
	env->last_open[port_idx] = is_open;
	env->last_len[port_idx] = payload_len;
	if (payload_len && payload_len <= sizeof(env->last_payload[port_idx]))
		memcpy(env->last_payload[port_idx], payload, payload_len);
	return 0;
}

static int synth_q5_send_doorbell(void *priv)
{
	struct synth_q5_env *env = priv;

	env->ccif_send_cnt++;
	return 0;
}

static void q5_sim_md_push_rx(u8 *q5_rb, u32 q5_rx_size, u32 *rx_w,
			      u16 rx_ch, u16 rx_seq, const void *payload,
			      size_t payload_len)
{
	u8 rec[MTK_CCCI_Q5_MAX_PKT_SIZE + 32U];
	u8 *pkt = rec + 8U;
	size_t total = MTK_CCCI_HDR_SIZE + payload_len;
	size_t padded = (total + 16U + 7U) & ~7U;
	u8 *ring_base = q5_rb + 0x20U;
	u32 pos = *rx_w;
	size_t first;

	assert(padded <= sizeof(rec) && padded < q5_rx_size);
	memset(rec, 0, padded);
	put_unaligned_le32(MTK_CCCI_RB_PKT_HDR_MAGIC, rec + 0U);
	put_unaligned_le32((u32)total, rec + 4U);
	put_unaligned_le32(0U, pkt + 0U);
	put_unaligned_le32((u32)total, pkt + 4U);
	pkt[8] = (u8)(rx_ch & 0xffU);
	pkt[9] = (u8)(rx_ch >> 8);
	pkt[10] = (u8)(rx_seq & 0xffU);
	pkt[11] = (u8)(rx_seq >> 8);
	if (payload_len)
		memcpy(pkt + MTK_CCCI_HDR_SIZE, payload, payload_len);
	put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, rec + padded - 8U);
	put_unaligned_le32(MTK_CCCI_RB_PKT_FTR_MAGIC, rec + padded - 4U);

	first = q5_rx_size - pos;
	if (first > padded)
		first = padded;
	memcpy(ring_base + pos, rec, first);
	if (padded > first)
		memcpy(ring_base, rec + first, padded - first);
	*rx_w = (pos + (u32)padded) % q5_rx_size;
	put_unaligned_le32(*rx_w, q5_rb + 0x0cU); /* rx.write */
}

static void q5_sim_md_pop_tx(u8 *q5_rb, u32 q5_rx_size, u32 q5_tx_size,
			     u32 *tx_r, u16 *ch_out, u16 *seq_out,
			     bool *assert_out, u8 *payload_out,
			     size_t *payload_len_out)
{
	u8 *tx_base = q5_rb + 0x20U + q5_rx_size;
	u32 tx_w = get_unaligned_le32(q5_rb + 0x18U);
	u32 pos = *tx_r;
	u8 rb_hdr[8];
	u8 hdr[MTK_CCCI_HDR_SIZE];
	u32 i, data1, padded, word2;

	assert(pos != tx_w);
	for (i = 0U; i < 8U; i++) {
		rb_hdr[i] = tx_base[pos];
		pos = (pos + 1U) % q5_tx_size;
	}
	assert(get_unaligned_le32(rb_hdr + 0U) == MTK_CCCI_RB_PKT_HDR_MAGIC);
	data1 = get_unaligned_le32(rb_hdr + 4U);
	assert(data1 >= MTK_CCCI_HDR_SIZE && data1 <= MTK_CCCI_Q5_MAX_PKT_SIZE);
	padded = (data1 + 16U + 7U) & ~7U;

	for (i = 0U; i < MTK_CCCI_HDR_SIZE; i++) {
		hdr[i] = tx_base[pos];
		pos = (pos + 1U) % q5_tx_size;
	}
	assert(get_unaligned_le32(hdr + 4U) == data1);
	word2 = get_unaligned_le32(hdr + 8U);
	*ch_out = (u16)(word2 & MTK_CCCI_HDR_CH_MASK);
	*seq_out = (u16)((word2 & MTK_CCCI_HDR_SEQ_MASK) >>
			 MTK_CCCI_HDR_SEQ_SHIFT);
	*assert_out = !!(word2 & MTK_CCCI_HDR_ASSERT_BIT);
	*payload_len_out = data1 - MTK_CCCI_HDR_SIZE;
	for (i = 0U; i < *payload_len_out; i++) {
		payload_out[i] = tx_base[pos];
		pos = (pos + 1U) % q5_tx_size;
	}
	*tx_r = (*tx_r + padded) % q5_tx_size;
	put_unaligned_le32(*tx_r, q5_rb + 0x14U); /* tx.read */
}

static void test_q5_port_lifecycle(void)
{
	u8 *smem;
	u32 q5_off = 0U, q5_rx = 0U, q5_tx = 0U, q5_span, total_bytes = 0U;
	u32 rx_w = 0U, tx_r = 0U, handled = 0U, i;
	const struct mtk_ccci_q5_port_cfg *cfgs;
	size_t cnt = 0U, plen = 0U;
	struct mtk_md1_q5_port_io_state states[MTK_CCCI_Q5_PORT_COUNT];
	u8 rx_pkt_buf[MTK_CCCI_Q5_MAX_PKT_SIZE];
	u8 tx_pkt_buf[MTK_CCCI_Q5_MAX_PKT_SIZE];
	struct synth_q5_env env;
	struct mtk_md1_q5_io io;
	u8 md_payload[43];
	u8 tx_out[64];
	u16 ch = 0U, seq = 0U;
	bool tx_assert = false;

	smem = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	assert(smem != NULL);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(smem, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE,
						 false, &total_bytes) == 0);
	assert(total_bytes > 0U);
	assert(mtk_ccci_ccism_queue_geom_gen97(MTK_CCCI_Q5_IDX, false,
					       &q5_off, &q5_rx, &q5_tx) == 0);
	q5_span = MTK_CCCI_RINGBUF_CTL_LEN + q5_rx + q5_tx;

	cfgs = mtk_ccci_q5_port_cfgs(&cnt);
	assert(cnt == MTK_CCCI_Q5_PORT_COUNT);

	memset(&env, 0, sizeof(env));
	memset(states, 0, sizeof(states));
	for (i = 0U; i < cnt; i++)
		states[i].cfg = &cfgs[i];

	memset(&io, 0, sizeof(io));
	io.priv = &env;
	io.q5_rb = smem + q5_off;
	io.q5_span = q5_span;
	io.rx_pkt_buf = rx_pkt_buf;
	io.rx_pkt_cap = sizeof(rx_pkt_buf);
	io.tx_pkt_buf = tx_pkt_buf;
	io.tx_pkt_cap = sizeof(tx_pkt_buf);
	io.max_rx_pkts = 64U;
	io.ports = states;
	io.port_cnt = cnt;
	io.deliver_rx = synth_q5_deliver;
	io.send_q5 = synth_q5_send_doorbell;

	/* 1. Pre-open: ch=10 AT 59 B delivered ready for read; ch=214 MIPC dropped */
	memset(md_payload, 'A', sizeof(md_payload));
	q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 10U, 0U,
			  md_payload, sizeof(md_payload));
	q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 214U, 0U,
			  "MIPC", 4U);
	q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 999U, 0U,
			  "UNKN", 4U);

	assert(mtk_md1_q5_drain_rx(&io, &handled) == 0);
	assert(handled == 3U && io.unhandled_ch_cnt == 1U);
	assert(io.unhandled_ch_cnt <= 4U && io.ch_seen[0] == 999U);
	assert(states[0].preopen_rx_cnt == 1U && states[0].rx_pkts == 1U);
	assert(states[0].rx_bytes == 43U && env.rx_delivered[0] == 1U && !env.last_open[0]);
	assert(memcmp(env.last_payload[0], md_payload, sizeof(md_payload)) == 0);
	assert(states[1].rx_pkts == 0U && states[1].rx_drop_cnt == 1U);
	assert(env.rx_delivered[1] == 0U);

	/* 2. Pre-open AT cap at MTK_CCCI_CHAR_MAX_QUEUE_LEN (32) */
	for (i = 1U; i <= MTK_CCCI_CHAR_MAX_QUEUE_LEN; i++)
		q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 10U, (u16)i,
				  "PING", 4U);
	assert(mtk_md1_q5_drain_rx(&io, &handled) == 0);
	assert(states[0].preopen_rx_cnt == MTK_CCCI_CHAR_MAX_QUEUE_LEN);
	assert(states[0].rx_drop_cnt == 1U);

	/* 3. Open both ports: TX/RX AT & MIPC (assert_bit=1 per ccci_hif_internal.h:162) */
	states[0].open = true;
	states[1].open = true;

	assert(mtk_md1_q5_send_payload(&io, 0U, (const u8 *)"AT\r", 3U, true) == 0);
	assert(mtk_md1_q5_send_payload(&io, 0U, (const u8 *)"AT+CGMM\r", 8U, true) == 0);
	assert(mtk_md1_q5_send_payload(&io, 1U, (const u8 *)"MIPC_TX", 7U, true) == 0);
	assert(env.ccif_send_cnt == 3U);
	assert(states[0].tx_seq == 2U && states[0].tx_pkts == 2U && states[0].tx_bytes == 11U);
	assert(states[1].tx_seq == 1U && states[1].tx_pkts == 1U && states[1].tx_bytes == 7U);

	q5_sim_md_pop_tx(smem + q5_off, q5_rx, q5_tx, &tx_r, &ch, &seq, &tx_assert, tx_out, &plen);
	assert(ch == 12U && seq == 0U && tx_assert && plen == 3U && memcmp(tx_out, "AT\r", 3U) == 0);
	q5_sim_md_pop_tx(smem + q5_off, q5_rx, q5_tx, &tx_r, &ch, &seq, &tx_assert, tx_out, &plen);
	assert(ch == 12U && seq == 1U && tx_assert && plen == 8U && memcmp(tx_out, "AT+CGMM\r", 8U) == 0);
	q5_sim_md_pop_tx(smem + q5_off, q5_rx, q5_tx, &tx_r, &ch, &seq, &tx_assert, tx_out, &plen);
	assert(ch == 215U && seq == 0U && tx_assert && plen == 7U && memcmp(tx_out, "MIPC_TX", 7U) == 0);

	q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 10U, 40U, "\r\nOK\r\n", 6U);
	q5_sim_md_push_rx(smem + q5_off, q5_rx, &rx_w, 214U, 41U, "MIPC_RX", 7U);
	assert(mtk_md1_q5_drain_rx(&io, &handled) == 0);
	assert(handled == 2U && env.last_open[0] && env.last_open[1]);
	assert(env.rx_delivered[1] == 1U && env.last_len[1] == 7U);
	assert(memcmp(env.last_payload[1], "MIPC_RX", 7U) == 0);

	free(smem);
}

static void test_q1_non_rpc_classify_and_skip(void)
{
	u8 *smem;
	u32 q1_off = 0U, q1_rx = 0U, q1_tx = 0U, q1_span, total_bytes = 0U;
	u32 rx_w = 0U;
	u8 buf[256];
	u8 rpc_payload[8];
	size_t pkt_len = 0U;
	u16 ch = 0U, seq = 0U;
	bool is_rpc = true;
	struct mtk_ccci_rpc_req rpc;

	assert(mtk_md1_q1_classify_rx(NULL, 32U, &ch, &seq, &is_rpc) == -EPROTO);
	assert(!is_rpc);
	assert(mtk_md1_q1_classify_rx(buf, MTK_CCCI_HDR_SIZE - 1U, &ch, &seq,
				      &is_rpc) == -EPROTO);
	assert(!is_rpc);

	smem = calloc(1U, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE);
	assert(smem != NULL);
	assert(mtk_ccci_ccism_ringbuf_init_gen97(
		smem, MTK_CCIF_GEN97_SMEM_TOTAL_SIZE, false, &total_bytes) == 0);
	assert(mtk_ccci_ccism_queue_geom_gen97(
		MTK_CCCI_RPC_Q_IDX, false, &q1_off, &q1_rx, &q1_tx) == 0);
	q1_span = MTK_CCCI_RINGBUF_CTL_LEN + q1_rx + q1_tx;

	/* Push ch=200 (CCCI_MD_DIRC_RX, 32 B total) followed by ch=32 RPC */
	memset(buf, 0, 16U);
	q5_sim_md_push_rx(smem + q1_off, q1_rx, &rx_w, 200U, 7U, buf, 16U);
	put_unaligned_le32(MTK_CCCI_RPC_OP_TRNG, rpc_payload + 0U);
	put_unaligned_le32(0U, rpc_payload + 4U);
	q5_sim_md_push_rx(smem + q1_off, q1_rx, &rx_w, MTK_CCCI_CH_RPC_RX, 5U,
			  rpc_payload, sizeof(rpc_payload));

	assert(mtk_ccci_ringbuf_dequeue_rx(smem + q1_off, q1_span, buf,
					   sizeof(buf), &pkt_len) == 0);
	assert(pkt_len == 32U);
	assert(mtk_md1_q1_classify_rx(buf, pkt_len, &ch, &seq, &is_rpc) == 0);
	assert(ch == 200U && seq == 7U && !is_rpc);

	assert(mtk_ccci_ringbuf_dequeue_rx(smem + q1_off, q1_span, buf,
					   sizeof(buf), &pkt_len) == 0);
	assert(mtk_md1_q1_classify_rx(buf, pkt_len, &ch, &seq, &is_rpc) == 0);
	assert(ch == MTK_CCCI_CH_RPC_RX && seq == 5U && is_rpc);
	assert(mtk_ccci_rpc_parse_req(buf, pkt_len, &rpc) == 0);
	assert(rpc.op_id == MTK_CCCI_RPC_OP_TRNG);

	free(smem);
}

static void test_q_drive_scratch_alongside_real_roots(void)
{
	struct synth_scratch_alloc_tracker tr = { 0 };
	struct mtk_ccci_scratch_mem_ops mops = {
		synth_scratch_zalloc, synth_scratch_free, &tr
	};
	struct synth_real_env re;
	struct mtk_md1_fs_env fs_env;
	struct mtk_ccci_scratch_fs *sfs;
	struct mtk_ccci_scratch_teardown_stats td_stats;
	u8 cmpt[MTK_CCCI_FS_CMPT_PARA_SIZE];
	u8 cmptw[MTK_CCCI_FS_CMPTW_PARA_SIZE];
	u8 wp[256], wp2[256], fl[4], hword[4], offw[4], whw[4], lenw[4], attr[4], mask[4], maxc[4];
	u8 rep_pkt[1024], cmpt_rep[MTK_CCCI_FS_MAX_FULL_BUF_SIZE], read_scratch[MTK_CCCI_FS_MAX_DATA_CHUNK];
	static const u8 q_data[] = "Q_SCRATCH_PARITY_OK";
	const char *pclass = NULL;
	size_t wp_len, wp2_len, rep_len = 0U;
	u16 tx_seq = 0U;
	int fs_status = 0;
	bool denied = false;
	s32 q_h, z_h, q_find_h;

	sfs = mtk_ccci_scratch_fs_create(&mops);
	assert(sfs != NULL);

	memset(&re, 0, sizeof(re));
	memset(&fs_env, 0, sizeof(fs_env));
	fs_env.priv = &re;
	fs_env.scratch = sfs;
	fs_env.allow_real_roots = true;
	fs_env.open_file = synth_real_open_file;
	fs_env.handle_class = synth_real_handle_class;
	fs_env.get_size = synth_real_get_size;
	fs_env.seek = synth_real_seek;
	fs_env.read = synth_real_read;
	fs_env.write = synth_real_write;
	fs_env.close = synth_real_close;
	fs_env.get_attributes = synth_real_get_attr;
	fs_env.get_file_detail = synth_real_get_file_detail;
	fs_env.get_disk_info = synth_real_get_disk_info;
	fs_env.get_cluster_size = synth_real_get_cluster_size;
	fs_env.mkdir = synth_real_mkdir;
	fs_env.xdelete = synth_real_xdelete;
	fs_env.find_first = synth_real_find_first;
	fs_env.find_next = synth_real_find_next;
	fs_env.find_close = synth_real_find_close;
	fs_env.restore_file = synth_real_restore_file;

	/* Q: CREATEDIR + OPEN + WRITE + SEEK + READ + CLOSE + FINDFIRST + GETDISKINFO + GETCLUSTERSIZE */
	wp_len = encode_ascii_utf16le("Q:\\TEMP", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "scratch:q") == 0);

	wp_len = encode_ascii_utf16le("Q:\\TEMP\\SUB", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CREATEDIR,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "scratch:q") == 0);

	wp_len = encode_ascii_utf16le("Q:\\TEMP\\SUB\\ITEM", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS | MTK_CCCI_FS_COMMITTED, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status >= (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
	assert(strcmp(pclass, "scratch:q") == 0);
	q_h = fs_status;

	put_unaligned_le32((u32)q_h, hword);
	put_unaligned_le32((u32)sizeof(q_data), lenw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_WRITE,
			hword, 4U, q_data, (u32)sizeof(q_data), lenw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);

	put_unaligned_le32(0U, offw);
	put_unaligned_le32(MTK_CCCI_FS_SEEK_SET, whw);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_SEEK,
			hword, 4U, offw, 4U, whw, 4U, NULL, 0U, 3U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_READ,
			hword, 4U, lenw, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);
	assert(get_unaligned_le32(rep_pkt + 0x24U) == (u32)sizeof(q_data));
	assert(memcmp(rep_pkt + 0x2cU, q_data, sizeof(q_data)) == 0);

	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);

	/* CMPT_WRITE and CMPT_READ work on Q: in allow_real_roots mode */
	memset(cmptw, 0, sizeof(cmptw));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_WRITE |
			   MTK_CCCI_FS_CMPT_CLOSE, cmptw + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS | MTK_CCCI_FS_COMMITTED, cmptw + 0x0cU);
	put_unaligned_le32((u32)sizeof(q_data), cmptw + 0x1cU);
	put_unaligned_le32(0xffffffffU, cmptw + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_WRITE,
				"Q:\\TEMP\\SUB\\CMPT", cmptw, sizeof(cmptw),
				q_data, sizeof(q_data), 3U, read_scratch, sizeof(read_scratch),
				cmpt_rep, sizeof(cmpt_rep), &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "scratch:q") == 0);

	memset(cmpt, 0, sizeof(cmpt));
	put_unaligned_le32(MTK_CCCI_FS_CMPT_OPEN | MTK_CCCI_FS_CMPT_GETFILESIZE |
			   MTK_CCCI_FS_CMPT_READ | MTK_CCCI_FS_CMPT_CLOSE, cmpt + 0x00U);
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, cmpt + 0x0cU);
	put_unaligned_le32((u32)sizeof(q_data), cmpt + 0x20U);
	cmpt_build_and_dispatch(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CMPT_READ,
				"Q:\\TEMP\\SUB\\CMPT", cmpt, sizeof(cmpt),
				NULL, 0U, 2U, read_scratch, sizeof(read_scratch),
				cmpt_rep, sizeof(cmpt_rep), &rep_len,
				&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "scratch:q") == 0);
	assert(get_unaligned_le32(cmpt_rep + 0x28U) == (u32)sizeof(q_data));
	assert(get_unaligned_le32(cmpt_rep + 0x30U) == (u32)sizeof(q_data));
	assert(memcmp(cmpt_rep + 0x38U, q_data, sizeof(q_data)) == 0);

	/* GETDISKINFO / GETCLUSTERSIZE / FINDFIRST / FINDNEXT / FINDCLOSE on Q: */
	wp_len = encode_ascii_utf16le("Q:", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETDISKINFO,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "scratch:q") == 0);

	put_unaligned_le32((u32)'Q', fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETCLUSTERSIZE,
			fl, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == (int)MTK_CCCI_SCRATCH_BLK_SIZE && strcmp(pclass, "scratch:q") == 0);

	wp_len = encode_ascii_utf16le("Q:\\TEMP\\SUB\\*", wp, sizeof(wp));
	attr[0] = 0U;
	mask[0] = 0U;
	put_unaligned_le32(64U, maxc);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDFIRST,
			wp, (u32)wp_len, attr, 1U, mask, 1U, maxc, 4U, 4U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status >= (s32)MTK_CCCI_FS_HANDLE_SCRATCH_BASE);
	assert(strcmp(pclass, "scratch:q") == 0);
	q_find_h = fs_status;
	put_unaligned_le32((u32)q_find_h, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDCLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);

	/* Z: still routes through real callbacks alongside Q: scratch */
	wp_len = encode_ascii_utf16le("Z:\\NVRAM\\MP0B_001", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE_ALWAYS | MTK_CCCI_FS_COMMITTED, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 10 && strcmp(pclass, "real:z") == 0);
	z_h = fs_status;

	put_unaligned_le32((u32)'Z', fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETCLUSTERSIZE,
			fl, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 4096 && strcmp(pclass, "real:z") == 0);

	/* U: stays closed, P: stays unknown-drive, R: is allowed-ro:md with FINDFIRST, RESTORE on Q: and cross-root RENAME stay denied */
	wp_len = encode_ascii_utf16le("U:\\mdlpm\\item", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_READ_ONLY, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED && strcmp(pclass, "sensitive:mdlpm") == 0);

	wp_len = encode_ascii_utf16le("P:\\unknown\\x", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_PATH_NOT_FOUND && strcmp(pclass, "unknown-drive") == 0);

	wp_len = encode_ascii_utf16le("R:\\cacerts\\tls\\*", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDFIRST,
			wp, (u32)wp_len, attr, 1U, mask, 1U, maxc, 4U, 4U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 20 && strcmp(pclass, "allowed-ro:md") == 0);
	put_unaligned_le32((u32)fs_status, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDNEXT,
			hword, 4U, maxc, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == MTK_CCCI_FS_NO_MORE_FILES);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_FINDCLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(fs_status == 0);

	wp_len = encode_ascii_utf16le("R:\\cacerts\\tls\\x", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_CREATE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED && strcmp(pclass, "allowed-ro:write-flag") == 0);

	wp_len = encode_ascii_utf16le("R:", wp, sizeof(wp));
	put_unaligned_le32(MTK_CCCI_FS_DI_BASIC_INFO | MTK_CCCI_FS_DI_FREE_SPACE, fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETDISKINFO,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0 && strcmp(pclass, "allowed-ro:md") == 0);

	put_unaligned_le32((u32)'R', fl);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_GETCLUSTERSIZE,
			fl, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == MTK_CCCI_FS_UNSUPPORTED_FUNC && strcmp(pclass, "unsupported") == 0);

	wp_len = encode_ascii_utf16le("Q:\\TEMP\\SUB\\ITEM", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RESTORE,
			wp, (u32)wp_len, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED);

	wp2_len = encode_ascii_utf16le("Z:\\NVRAM\\CROSS", wp2, sizeof(wp2));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_RENAME,
			wp, (u32)wp_len, wp2, (u32)wp2_len, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED &&
	       strcmp(pclass, "cross-root:write-op") == 0);

	/* CLOSEALL closes real handle z_h + scratch handles cleanly */
	put_unaligned_le32((u32)z_h, hword);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSE,
			hword, 4U, NULL, 0U, NULL, 0U, NULL, 0U, 1U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_CLOSEALL,
			NULL, 0U, NULL, 0U, NULL, 0U, NULL, 0U, 0U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(!denied && fs_status == 0);

	/* DENY mode denies Q: without modifying scratch */
	fs_env.allow_real_roots = false;
	fs_env.scratch = NULL;
	wp_len = encode_ascii_utf16le("Q:\\TEMP\\DENY", wp, sizeof(wp));
	q4_dispatch_one(&fs_env, &tx_seq, MTK_CCCI_FS_OP_OPEN,
			wp, (u32)wp_len, fl, 4U, NULL, 0U, NULL, 0U, 2U,
			rep_pkt, sizeof(rep_pkt), &rep_len,
			&fs_status, &denied, &pclass);
	assert(denied && fs_status == MTK_CCCI_FS_ACCESS_DENIED &&
	       strcmp(pclass, "sensitive:vendor-de") == 0);

	memset(&td_stats, 0, sizeof(td_stats));
	assert(mtk_ccci_scratch_fs_destroy(sfs, &td_stats) == 0);
	assert(tr.live == 0);
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	if (strcmp(argv[1], "default_off") == 0) {
		test_default_off();
	} else if (strcmp(argv[1], "malformed_hs1") == 0) {
		test_malformed_hs1();
	} else if (strcmp(argv[1], "valid_hs2_hs3") == 0) {
		test_valid_hs2_hs3();
	} else if (strcmp(argv[1], "timeouts") == 0) {
		test_timeouts();
	} else if (strcmp(argv[1], "insufficient_layout") == 0) {
		test_insufficient_layout_and_unknowns();
	} else if (strcmp(argv[1], "q0_unknown") == 0) {
		test_q0_ring_unknown_disables_hs3();
	} else if (strcmp(argv[1], "kingkong11_lk_dt_q0") == 0) {
		test_kingkong11_lk_dt_and_q0_ring();
	} else if (strcmp(argv[1], "q1_rpc_to_hs3") == 0) {
		test_q1_rpc_to_hs3();
	} else if (strcmp(argv[1], "q4_fs_ro_to_hs3") == 0) {
		test_q4_fs_ro_to_hs3();
	} else if (strcmp(argv[1], "q4_fs_policy_deny") == 0) {
		test_q4_fs_policy_deny();
	} else if (strcmp(argv[1], "q4_fs_scratch_roundtrip") == 0) {
		test_q4_fs_scratch_roundtrip();
	} else if (strcmp(argv[1], "q4_fs_scratch_fault_injection") == 0) {
		test_q4_fs_scratch_fault_injection();
	} else if (strcmp(argv[1], "q4_fs_real_roundtrip") == 0) {
		test_q4_fs_real_roundtrip();
	} else if (strcmp(argv[1], "q4_fs_cmpt_ops") == 0) {
		test_q4_fs_cmpt_ops();
	} else if (strcmp(argv[1], "q4_fs_tx_frag_seq_and_wrap") == 0) {
		test_q4_fs_tx_frag_seq_and_wrap();
	} else if (strcmp(argv[1], "q4_fs_getfiledetail") == 0) {
		test_q4_fs_getfiledetail();
	} else if (strcmp(argv[1], "ccb_split_geometry") == 0) {
		test_ccb_split_geometry();
	} else if (strcmp(argv[1], "smem_clear_rules_and_bounds") == 0) {
		test_smem_clear_rules_and_bounds();
	} else if (strcmp(argv[1], "ccism_scp_feature14") == 0) {
		test_ccism_scp_feature14();
	} else if (strcmp(argv[1], "ccif_smem_feature2") == 0) {
		test_ccif_smem_feature2();
	} else if (strcmp(argv[1], "lwa_smem_feature25") == 0) {
		test_lwa_smem_feature25();
	} else if (strcmp(argv[1], "phy_cap_indicators") == 0) {
		test_phy_cap_indicators();
	} else if (strcmp(argv[1], "q4_fs_rx_frag_poll_boundary") == 0) {
		test_q4_fs_rx_frag_poll_boundary();
	} else if (strcmp(argv[1], "q5_port_lifecycle") == 0) {
		test_q5_port_lifecycle();
	} else if (strcmp(argv[1], "q1_non_rpc_demux") == 0) {
		test_q1_non_rpc_classify_and_skip();
	} else if (strcmp(argv[1], "q_drive_scratch_real") == 0) {
		test_q_drive_scratch_alongside_real_roots();
	} else {
		return 2;
	}
	return 0;
}
"""


class TestMtkMd1BootIntegration(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls._tmpdir = tempfile.TemporaryDirectory()
        td = pathlib.Path(cls._tmpdir.name)
        inc_dir = td / "include"
        linux_dir = inc_dir / "linux"
        linux_dir.mkdir(parents=True)
        (linux_dir / "types.h").write_text(SHIM_TYPES_H)
        (linux_dir / "errno.h").write_text(SHIM_ERRNO_H)
        (linux_dir / "string.h").write_text("#include <string.h>\n")
        (linux_dir / "export.h").write_text("#define EXPORT_SYMBOL_GPL(sym)\n")
        (linux_dir / "module.h").write_text(
            "#define MODULE_AUTHOR(x)\n"
            "#define MODULE_DESCRIPTION(x)\n"
            "#define MODULE_LICENSE(x)\n"
        )
        (linux_dir / "mutex.h").write_text(
            "#ifndef _SHIM_LINUX_MUTEX_H\n"
            "#define _SHIM_LINUX_MUTEX_H\n"
            "#include <pthread.h>\n"
            "struct mutex { pthread_mutex_t m; };\n"
            "static inline void mutex_init(struct mutex *l) { pthread_mutex_init(&l->m, NULL); }\n"
            "static inline void mutex_lock(struct mutex *l) { pthread_mutex_lock(&l->m); }\n"
            "static inline void mutex_unlock(struct mutex *l) { pthread_mutex_unlock(&l->m); }\n"
            "static inline void mutex_destroy(struct mutex *l) { pthread_mutex_destroy(&l->m); }\n"
            "#endif\n"
        )
        (linux_dir / "unaligned.h").write_text(SHIM_UNALIGNED_H)

        src_dir = td / "src"
        src_dir.mkdir()
        shutil.copy2(REPO / "drivers/soc/mediatek/mtk-ccci-hs.c", src_dir / "mtk-ccci-hs.c")
        shutil.copy2(REPO / "drivers/soc/mediatek/mtk-ccci-hs.h", src_dir / "mtk-ccci-hs.h")

        drv_src = DRV.read_text()
        m_types = re.search(RE_INTEGRATION_TYPES, drv_src, re.S)
        m_funcs = re.search(RE_INTEGRATION_FUNCS, drv_src, re.S)
        assert m_types and m_funcs, "Failed to extract integration blocks from mtk-md1-boot.c"

        harness_src = INTEGRATION_HARNESS_C.replace("{TYPES_BLOCK}", m_types.group(1)).replace(
            "{FUNCS_BLOCK}", m_funcs.group(1)
        )
        harness_c = src_dir / "test_integration.c"
        harness_c.write_text(harness_src)

        cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        assert cc, "Need a host C compiler to execute integration tests"
        cls.bin_path = td / "test_integration"
        subprocess.run(
            [
                cc,
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-pthread",
                f"-I{inc_dir}",
                f"-I{src_dir}",
                str(harness_c),
                str(src_dir / "mtk-ccci-hs.c"),
                "-o",
                str(cls.bin_path),
            ],
            check=True,
        )

    @classmethod
    def tearDownClass(cls) -> None:
        cls._tmpdir.cleanup()

    def test_hs_integration_default_off(self):
        subprocess.run([str(self.bin_path), "default_off"], check=True)

    def test_hs_integration_malformed_hs1(self):
        subprocess.run([str(self.bin_path), "malformed_hs1"], check=True)

    def test_hs_integration_valid_hs2_hs3(self):
        subprocess.run([str(self.bin_path), "valid_hs2_hs3"], check=True)

    def test_hs_integration_timeouts(self):
        subprocess.run([str(self.bin_path), "timeouts"], check=True)

    def test_hs_integration_insufficient_layout_and_unknowns(self):
        subprocess.run([str(self.bin_path), "insufficient_layout"], check=True)

    def test_hs_integration_q0_ring_unknown_disables_hs3(self):
        subprocess.run([str(self.bin_path), "q0_unknown"], check=True)

    def test_hs_integration_kingkong11_lk_dt_and_q0_ring(self):
        subprocess.run([str(self.bin_path), "kingkong11_lk_dt_q0"], check=True)

    def test_hs_integration_q1_rpc_to_hs3(self):
        subprocess.run([str(self.bin_path), "q1_rpc_to_hs3"], check=True)

    def test_hs_integration_q4_fs_ro_to_hs3(self):
        subprocess.run([str(self.bin_path), "q4_fs_ro_to_hs3"], check=True)

    def test_hs_integration_q4_fs_policy_deny(self):
        subprocess.run([str(self.bin_path), "q4_fs_policy_deny"], check=True)

    def test_hs_integration_q4_fs_scratch_roundtrip(self):
        subprocess.run([str(self.bin_path), "q4_fs_scratch_roundtrip"], check=True)

    def test_hs_integration_q4_fs_scratch_fault_injection(self):
        subprocess.run([str(self.bin_path), "q4_fs_scratch_fault_injection"], check=True)

    def test_hs_integration_q4_fs_real_roundtrip(self):
        subprocess.run([str(self.bin_path), "q4_fs_real_roundtrip"], check=True)

    def test_hs_integration_q4_fs_cmpt_ops(self):
        subprocess.run([str(self.bin_path), "q4_fs_cmpt_ops"], check=True)

    def test_hs_integration_q4_fs_tx_frag_seq_and_wrap(self):
        subprocess.run([str(self.bin_path), "q4_fs_tx_frag_seq_and_wrap"], check=True)

    def test_hs_integration_q4_fs_getfiledetail(self):
        subprocess.run([str(self.bin_path), "q4_fs_getfiledetail"], check=True)

    def test_hs_integration_ccb_split_geometry(self):
        subprocess.run([str(self.bin_path), "ccb_split_geometry"], check=True)

    def test_hs_integration_smem_clear_rules_and_bounds(self):
        subprocess.run([str(self.bin_path), "smem_clear_rules_and_bounds"], check=True)

    def test_hs_integration_ccism_scp_feature14(self):
        subprocess.run([str(self.bin_path), "ccism_scp_feature14"], check=True)

    def test_hs_integration_ccif_smem_feature2(self):
        subprocess.run([str(self.bin_path), "ccif_smem_feature2"], check=True)

    def test_hs_integration_lwa_smem_feature25(self):
        subprocess.run([str(self.bin_path), "lwa_smem_feature25"], check=True)

    def test_hs_integration_phy_cap_indicators(self):
        subprocess.run([str(self.bin_path), "phy_cap_indicators"], check=True)

    def test_hs_integration_q4_fs_rx_frag_poll_boundary(self):
        subprocess.run([str(self.bin_path), "q4_fs_rx_frag_poll_boundary"], check=True)

    def test_q1_rpc_unhandled_op_drift_guard_static(self):
        src = DRV.read_text()
        self.assertIn("mtk_md1_record_unhandled_rpc_op", src)
        self.assertIn("rpc_unhandled_ops", src)
        self.assertIn(
            'Q1 RPC op=0x%04x unsupported/err (%d); stopping without guessing',
            src,
        )
        # Ensure unhandled Q1 RPC logs only numeric op/status keys, never payload dumps
        m = re.search(
            r"if\s*\(rc\)\s*\{\s*if\s*\(rc\s*==\s*-EOPNOTSUPP.*?break;\s*\}",
            src,
            re.S,
        )
        self.assertIsNotNone(m)
        block = m.group(0)
        self.assertIn("*unhandled_op_out = req.op_id", block)
        self.assertNotIn("arg_name", block)
        self.assertNotIn("rpc_req_buf", block)

    def test_hs_integration_q5_port_lifecycle(self):
        subprocess.run([str(self.bin_path), "q5_port_lifecycle"], check=True)

    def test_q5_port_default_off_and_teardown_static(self):
        src = DRV.read_text()
        self.assertIn("mtk_md1_teardown_q5_ports(ctx);", src)
        unmap_body = src.split("static void unmap_all_resources(", 1)[1].split("\n}\n", 1)[0]
        self.assertLess(
            unmap_body.find("mtk_md1_teardown_q5_ports(ctx)"),
            unmap_body.find("mtk_md1_teardown_dpmaif(ctx)"),
        )
        rm_body = src.split("static void mtk_md1_boot_remove(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_teardown_q5_ports(ctx);", rm_body)
        td_body = src.split("static void mtk_md1_teardown_q5_ports(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("wwan_remove_port(", td_body)
        self.assertIn("cancel_work_sync(&ctx->q5_rx_work);", td_body)
        self.assertIn("destroy_workqueue(q5_wq);", td_body)
        for fn in ("mtk_md1_q5_rx_work_fn", "mtk_md1_post_hs3_work_fn"):
            fn_body = src.split(f"static void {fn}(", 1)[1].split("\n}\n", 1)[0]
            self.assertIn("!allow_md1_release", fn_body)

    def test_q5_tx_assert_and_busy_matches_gpl_static(self):
        src = DRV.read_text()
        tx_fn = src.split("static int mtk_md1_q5_port_tx_common(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_q5_send_payload(&io, port_idx, skb->data, skb->len,\n\t\t\t\t\t     true);", tx_fn)
        ccif_fn = src.split("static int mtk_md1_q5_send_ccif(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("!allow_md1_release", ccif_fn)
        self.assertIn("BIT(MTK_CCIF_H2D_RINGQ5)", ccif_fn)
        self.assertNotIn("mtk_md1_ccif_send_q(", ccif_fn)
        self.assertIn("ctx->md_ccif + CCIF_BUSY", ccif_fn)

    def test_post_hs3_ccif_exception_dispatch_matches_gpl_static(self):
        src = DRV.read_text()
        irq1_fn = src.split("static irqreturn_t mtk_md1_ccif_irq1(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("rchnum & CCIF_EX_CH_MASK", irq1_fn)
        self.assertIn("ctx->post_hs3_active", irq1_fn)
        self.assertIn("queue_work(post_hs3_wq, &ctx->post_hs3_ee_work);", irq1_fn)

        ee_fn = src.split("static void mtk_md1_post_hs3_ee_work_fn(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("!allow_md1_release", ee_fn)
        self.assertIn("MTK_CCCI_FSM_EV_MD_EX", ee_fn)
        self.assertIn("CCIF exception channel raised post-HS3", ee_fn)
        self.assertIn('mtk_md1_dump_ee_and_queues(ctx, "post-hs3-ee");', ee_fn)

        teardown_fn = src.split("static void mtk_md1_teardown_q5_ports(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("cancel_work_sync(&ctx->post_hs3_ee_work);", teardown_fn)

    def test_hs_integration_q1_non_rpc_demux(self):
        subprocess.run([str(self.bin_path), "q1_non_rpc_demux"], check=True)

    def test_q1_non_rpc_demux_matches_gpl_static(self):
        src = DRV.read_text()
        poll_fn = src.split("static int mtk_md1_ccif_poll_rpc(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_q1_classify_rx(", poll_fn)
        self.assertIn("Q1 RX non-RPC ch=%u seq=%u len=%zu (dropped)", poll_fn)
        self.assertLess(
            poll_fn.find("mtk_md1_q1_classify_rx("),
            poll_fn.find("mtk_ccci_rpc_parse_req("),
        )
        self.assertIn(
            "continue;",
            poll_fn.split("if (!is_rpc)", 1)[1].split("mtk_ccci_rpc_parse_req", 1)[0],
        )

    def test_q4_fs_create_open_and_sanitized_diag_static(self):
        src = DRV.read_text()
        open_fn = src.split("static int mtk_md1_fs_open_file(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("!(flags & (MTK_CCCI_FS_CREATE |", open_fn)
        self.assertIn("MTK_CCCI_FS_CREATE_ALWAYS))", open_fn)

        done_fn = src.split("static void mtk_md1_q4_on_fs_done(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("Q4 FS[%u] GETDRIVE args: type=0x%x serial=0x%x alt=0x%x status=%d", done_fn)
        self.assertIn("Q4 FS[%u] unknown-drive: op=0x%04x drv=0x%02x status=%d", done_fn)
        self.assertIn("Q4 FS[%u] OPEN err: op=0x%04x flags=0x%08x class=%s status=%d", done_fn)
        self.assertIn("Q4 FS[%u] CMPT_READ err: opid=0x%x flag=0x%x len=%u class=%s status=%d", done_fn)

        hs3_fn = src.split("static void mtk_md1_post_hs3_work_fn(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("Q0 post-HS3 ctrl: len=%zu rc=%d kind=%d ch=%u seq=%u msg=0x%08x resv=0x%08x", hs3_fn)

    def test_find_first_real_enoent_maps_to_file_not_found_static(self):
        src = DRV.read_text()
        ff_fn = src.split("static int mtk_md1_fs_find_first_real(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn(
            "mtk_md1_errno_to_fs_err((int)PTR_ERR(dir_filp),\n\t\t\t\t\t\t      false);",
            ff_fn,
        )
        err_fn = src.split("static int mtk_md1_errno_to_fs_err(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn(
            "if (err == -ENOENT || err == -ELOOP)\n"
            "\t\treturn is_parent_lookup ? MTK_CCCI_FS_PATH_NOT_FOUND :\n"
            "\t\t\t\t\t  MTK_CCCI_FS_FILE_NOT_FOUND;",
            err_fn,
        )

    def test_hs_integration_q_drive_scratch_alongside_real_roots(self):
        subprocess.run([str(self.bin_path), "q_drive_scratch_real"], check=True)

    def test_probe_fs_root_pinned_for_post_hs3_static(self):
        src = DRV.read_text()
        probe_fn = src.split("static int mtk_md1_boot_probe(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_fs_root_init(ctx)", probe_fn)
        self.assertLess(
            probe_fn.index("mtk_md1_fs_root_init(ctx)"),
            probe_fn.index("mtk_md1_real_roots_init(ctx)"),
        )
        unmap_fn = src.split("static void unmap_all_resources(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_fs_root_teardown(ctx)", unmap_fn)
        self.assertLess(
            unmap_fn.index("mtk_md1_teardown_q5_ports(ctx)"),
            unmap_fn.index("mtk_md1_fs_root_teardown(ctx)"),
        )
        lookup_fn = src.split("static int mtk_md1_fs_lookup_path(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("vfs_path_lookup(ctx->fs_root.dentry, ctx->fs_root.mnt", lookup_fn)
        open_helper = src.split("static struct file *mtk_md1_fs_open_host_path(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("file_open_root(&ctx->fs_root", open_helper)
        for fn_hdr in (
            "static int mtk_md1_real_mkdir_path(",
            "static int mtk_md1_fs_open_file(",
            "static int mtk_md1_fs_get_disk_info(",
            "static int mtk_md1_fs_stat_confined(",
            "static int mtk_md1_fs_remove_one(",
            "static int mtk_md1_fs_xdelete_real(",
            "static int mtk_md1_fs_rename_real(",
            "static int mtk_md1_fs_move_real(",
            "static int mtk_md1_fs_find_first_real(",
            "static int mtk_md1_fs_restore_real(",
        ):
            body = src.split(fn_hdr, 1)[1].split("\n}\n", 1)[0]
            self.assertNotIn("filp_open(", body, fn_hdr)
            self.assertNotIn("kern_path(", body, fn_hdr)
            self.assertNotIn("start_creating_path(", body, fn_hdr)

    def test_md1_power_on_restores_boot_regulator_voltages_static(self):
        src = DRV.read_text()
        self.assertIn("#define MD1_BOOT_VMODEM_UV\t\t825000", src)
        self.assertIn("#define MD1_BOOT_VSRAM_UV\t\t825000", src)
        pwr_fn = src.split("static int ensure_md1_power_and_clocks(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("restore_md_regulator_uv(ctx, ctx->reg_vmodem, \"md_vmodem\"", pwr_fn)
        self.assertIn("restore_md_regulator_uv(ctx, ctx->reg_vsram, \"md_vsram\"", pwr_fn)
        self.assertLess(
            pwr_fn.index("restore_md_regulator_uv(ctx, ctx->reg_vmodem"),
            pwr_fn.index("md1_topclkgen_set(ctx, false)"),
        )
        rest_fn = src.split("static int restore_md_regulator_uv(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("regulator_set_voltage(reg, target_uv, target_uv)", rest_fn)
        self.assertIn("regulator_sync_voltage(reg)", rest_fn)

    def test_q4_fs_quiet_per_op_and_summary_static(self):
        src = DRV.read_text()
        done_fn = src.split("static void mtk_md1_q4_on_fs_done(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (denied && ctx->fs_denied_cnt <= 40U)", done_fn)
        self.assertIn("Q4 FS[%u] DENIED: op=0x%04x class=%s status=%d", done_fn)
        self.assertIn("dev_dbg(ctx->dev,", done_fn)
        self.assertIn("ctx->fs_ok_cnt++", done_fn)
        self.assertIn("ctx->fs_err_cnt++", done_fn)
        self.assertIn("ctx->fs_unknown_drv_cnt++", done_fn)
        sum_fn = src.split("static void mtk_md1_log_fs_summary(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn(
            "Q4 FS summary (%s): total=%u ok=%u err=%u denied=%u unknown_drv=%u last_op=0x%04x last_st=%d",
            sum_fn,
        )
        rm_fn = src.split("static void mtk_md1_boot_remove(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("mtk_md1_log_fs_summary(ctx, \"teardown\")", rm_fn)
        self.assertLess(
            rm_fn.index("mtk_md1_teardown_q5_ports(ctx)"),
            rm_fn.index("mtk_md1_log_fs_summary(ctx, \"teardown\")"),
        )
        self.assertIn("mtk_md1_q4_record_fs_stat(", done_fn)
        self.assertIn("Q4 FS stat[%u]: op=0x%04x class=%s st=%d post_hs3=%u denied=%u cnt=%u", sum_fn)

    def test_q5_sync_io_back_does_not_overwrite_tx_counters(self):
        src = DRV.read_text()
        sync_fn = src.split("static void mtk_md1_q5_sync_io_back(", 1)[1].split("\n}\n", 1)[0]
        self.assertNotIn(".tx_seq", sync_fn)
        self.assertNotIn(".tx_pkts", sync_fn)
        self.assertNotIn(".tx_bytes", sync_fn)
        self.assertIn(".preopen_rx_cnt = st[i].preopen_rx_cnt", sync_fn)
        self.assertIn(".rx_pkts = st[i].rx_pkts", sync_fn)
        self.assertIn(".rx_bytes = st[i].rx_bytes", sync_fn)
        self.assertIn(".rx_drop_cnt = st[i].rx_drop_cnt", sync_fn)


if __name__ == "__main__":
    unittest.main()
