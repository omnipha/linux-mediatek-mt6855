#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host unit tests for MT6855 INFRACFG_AO DPMAIF/CCIF clock gates (#97).

Verifies from source text that:
1. All confirmed DPMAIF (12, 22, 25) and CCIF (4, 5, 6, 8, 15, 24) gates plus
   the index-0 thermal stub (ifrao_therm) are present in
   drivers/clk/mediatek/clk-mt6855-peri.c with the exact expected indices,
   register offsets, bit shifts, and names (with zero speculative gates).
2. None of the registered clock names collide with any other clock registered
   in clk-mt6855-peri.c or fixed clocks in arch/arm64/boot/dts/mediatek/mt6855*.
3. The extracted C gate register structs and ifrao_clks[] table compile cleanly
   with -Wall -Wextra -Werror and pass runtime structural checks on the host.
"""

from __future__ import annotations

from collections import Counter
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
CLK_PERI_C = REPO_ROOT / "drivers/clk/mediatek/clk-mt6855-peri.c"
DTSI_FILES = sorted((REPO_ROOT / "arch/arm64/boot/dts/mediatek").glob("mt6855*"))

EXPECTED_IFRAO_GATES = {
    4: ("ifrao_ccif1_ap", "ifrao1_cg_regs", 0x88, 0x8C, 0x94, 12),
    5: ("ifrao_ccif1_md", "ifrao1_cg_regs", 0x88, 0x8C, 0x94, 13),
    6: ("ifrao_ccif_ap", "ifrao1_cg_regs", 0x88, 0x8C, 0x94, 23),
    8: ("ifrao_ccif_md", "ifrao1_cg_regs", 0x88, 0x8C, 0x94, 26),
    12: ("ifrao_cldmabclk", "ifrao2_cg_regs", 0xA4, 0xA8, 0xAC, 3),
    15: ("ifrao_ccif5_md", "ifrao3_cg_regs", 0xC0, 0xC4, 0xC8, 10),
    22: ("ifrao_dpmaif_main", "ifrao3_cg_regs", 0xC0, 0xC4, 0xC8, 26),
    24: ("ifrao_ccif4_md", "ifrao3_cg_regs", 0xC0, 0xC4, 0xC8, 29),
    25: ("ifrao_dpmaif_26m_set", "ifrao4_cg_regs", 0xE0, 0xE4, 0xE8, 17),
}


def _find_compiler() -> str | None:
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _parse_ifrao_defines(src: str) -> dict[str, int]:
    defs: dict[str, int] = {}
    for name, val in re.findall(
        r"^#define\s+(MT6855_(?:CLK_IFRAO|INFRACFG_AO)_[A-Z0-9_]+)\s+(0x[0-9a-fA-F]+|\d+)",
        src,
        re.MULTILINE,
    ):
        defs[name] = int(val, 0)
    return defs


def _parse_cg_regs(src: str) -> dict[str, tuple[int, int, int]]:
    regs: dict[str, tuple[int, int, int]] = {}
    pattern = re.compile(
        r"static\s+const\s+struct\s+mtk_gate_regs\s+(ifrao\d+_cg_regs)\s*=\s*\{(.*?)\};",
        re.DOTALL,
    )
    for var_name, body in pattern.findall(src):
        set_m = re.search(r"\.set_ofs\s*=\s*(0x[0-9a-fA-F]+|\d+)", body)
        clr_m = re.search(r"\.clr_ofs\s*=\s*(0x[0-9a-fA-F]+|\d+)", body)
        sta_m = re.search(r"\.sta_ofs\s*=\s*(0x[0-9a-fA-F]+|\d+)", body)
        if not (set_m and clr_m and sta_m):
            raise AssertionError(f"incomplete mtk_gate_regs in {var_name}")
        regs[var_name] = (
            int(set_m.group(1), 0),
            int(clr_m.group(1), 0),
            int(sta_m.group(1), 0),
        )
    return regs


def _parse_ifrao_table(src: str, defs: dict[str, int]) -> list[tuple[int, str, str, int]]:
    table_m = re.search(
        r"static\s+const\s+struct\s+mtk_gate\s+ifrao_clks\[\]\s*=\s*\{(.*?)\};",
        src,
        re.DOTALL,
    )
    if not table_m:
        raise AssertionError("ifrao_clks[] table not found in clk-mt6855-peri.c")

    entries: list[tuple[int, str, str, int]] = []
    entry_re = re.compile(
        r"GATE_IFRAO([1-4])\s*\(\s*([A-Z0-9_]+|\d+)\s*,\s*\"([a-zA-Z0-9_]+)\"\s*,"
        r"\s*\"([a-zA-Z0-9_]+)\"\s*,\s*(\d+)\s*\)"
    )
    for bank_num, id_tok, clk_name, _parent, shift_str in entry_re.findall(table_m.group(1)):
        idx = defs[id_tok] if id_tok in defs else int(id_tok, 0)
        entries.append((idx, clk_name, f"ifrao{bank_num}_cg_regs", int(shift_str, 10)))
    return entries


def _collect_all_registered_clock_names(src: str) -> list[str]:
    names: list[str] = []

    # Macros where the 2nd argument is the registered clock name:
    # GATE_*(id, name, ...), FIXED_CLK(id, name, ...), FACTOR(id, name, ...),
    # MUX_GATE_CLR_SET_UPD(id, name, ...), MUX(id, name, ...), DIV_GATE(id, name, ...)
    macro_re = re.compile(
        r"\b(?:GATE_PERAO[01]|GATE_IFRAO[1-4]|GATE_AFE[0-2]|GATE_CAM_M|GATE_MMINFRA[01]|"
        r"FIXED_CLK|FACTOR|MUX_GATE_CLR_SET_UPD|MUX|DIV_GATE)\s*\(\s*[^,]+,\s*\"([^\"]+)\""
    )
    names.extend(macro_re.findall(src))

    # PLL structs (.name = "apll1")
    names.extend(re.findall(r'\.name\s*=\s*"([^"]+)"', src))

    # Direct fixed-rate registrations (e.g. ifrao_therm)
    names.extend(
        re.findall(
            r'devm_clk_hw_register_fixed_rate\s*\(\s*[^,]+,\s*"([^"]+)"',
            src,
        )
    )

    # Dispsys generated stub names: "mm_disp_clk_%d" for 0..MT6855_DISPSYS_NR_CLK-1
    disp_nr_m = re.search(r"#define\s+MT6855_DISPSYS_NR_CLK\s+(\d+)", src)
    if disp_nr_m and '"mm_disp_clk_%d"' in src:
        for i in range(int(disp_nr_m.group(1), 10)):
            names.append(f"mm_disp_clk_{i}")

    # Fixed clocks from MT6855 DT files
    for dts in DTSI_FILES:
        if dts.is_file():
            dts_text = dts.read_text()
            names.extend(re.findall(r'clock-output-names\s*=\s*"([^"]+)"', dts_text))

    return names


def _extract_c_ifrao_slice(src: str) -> str:
    start_m = re.search(r"^#define\s+MT6855_CLK_IFRAO_THERM\b", src, re.MULTILINE)
    end_m = re.search(
        r"^static\s+int\s+clk_mt6855_infracfg_ao_probe\b",
        src,
        re.MULTILINE,
    )
    if not (start_m and end_m) or end_m.start() <= start_m.start():
        raise AssertionError("failed to locate infracfg_ao C block in clk-mt6855-peri.c")
    return src[start_m.start() : end_m.start()]


class TestMt6855InfracfgAoClks(unittest.TestCase):
    def setUp(self) -> None:
        self.src = CLK_PERI_C.read_text()
        self.defs = _parse_ifrao_defines(self.src)
        self.regs = _parse_cg_regs(self.src)
        self.entries = _parse_ifrao_table(self.src, self.defs)

    def test_expected_dpmaif_and_ccif_gates_in_probe_table(self) -> None:
        self.assertIn("MT6855_INFRACFG_AO_NR_CLK", self.defs)
        self.assertGreater(
            self.defs["MT6855_INFRACFG_AO_NR_CLK"],
            max(EXPECTED_IFRAO_GATES),
        )
        self.assertEqual(self.defs.get("MT6855_CLK_IFRAO_THERM"), 0)

        # Index 0 stub must remain registered in clk_mt6855_infracfg_ao_probe
        probe_m = re.search(
            r"static\s+int\s+clk_mt6855_infracfg_ao_probe\b.*?^\}",
            self.src,
            re.DOTALL | re.MULTILINE,
        )
        self.assertIsNotNone(probe_m)
        probe_body = probe_m.group(0)
        self.assertIn('"ifrao_therm"', probe_body)
        self.assertIn("mtk_clk_register_gates", probe_body)
        self.assertIn("ifrao_clks", probe_body)
        self.assertIn("MT6855_INFRACFG_AO_NR_CLK", probe_body)

        remove_m = re.search(
            r"static\s+void\s+clk_mt6855_infracfg_ao_remove\b.*?^\}",
            self.src,
            re.DOTALL | re.MULTILINE,
        )
        self.assertIsNotNone(remove_m)
        self.assertIn("mtk_clk_unregister_gates", remove_m.group(0))

        # Exact set of 9 confirmed gates — zero speculative entries
        by_id = {idx: (name, bank, shift) for idx, name, bank, shift in self.entries}
        self.assertEqual(len(self.entries), len(EXPECTED_IFRAO_GATES))
        self.assertEqual(set(by_id.keys()), set(EXPECTED_IFRAO_GATES.keys()))

        for idx, (exp_name, exp_bank, set_ofs, clr_ofs, sta_ofs, exp_shift) in (
            EXPECTED_IFRAO_GATES.items()
        ):
            name, bank, shift = by_id[idx]
            self.assertEqual(name, exp_name)
            self.assertEqual(bank, exp_bank)
            self.assertEqual(shift, exp_shift)
            self.assertIn(bank, self.regs)
            self.assertEqual(self.regs[bank], (set_ofs, clr_ofs, sta_ofs))

    def test_no_clock_name_collisions(self) -> None:
        all_names = _collect_all_registered_clock_names(self.src)
        self.assertIn("ifrao_therm", all_names)
        for exp_name, *_ in EXPECTED_IFRAO_GATES.values():
            self.assertIn(exp_name, all_names)

        counts = Counter(all_names)
        dups = {name: cnt for name, cnt in counts.items() if cnt > 1}
        self.assertEqual(dups, {}, f"duplicate registered clock names found: {dups}")

    def test_c_table_compiles_with_werror_and_validates(self) -> None:
        cc = _find_compiler()
        self.assertIsNotNone(cc, "neither clang nor gcc found on host")

        c_slice = _extract_c_ifrao_slice(self.src)
        harness = f"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;

struct clk_ops {{
    int dummy;
}};

static const struct clk_ops mtk_clk_gate_ops_setclr = {{ .dummy = 1 }};

struct mtk_gate_regs {{
    u32 sta_ofs;
    u32 clr_ofs;
    u32 set_ofs;
}};

struct mtk_gate {{
    int id;
    const char *name;
    const char *parent_name;
    const struct mtk_gate_regs *regs;
    const struct mtk_gate_regs *hwv_regs;
    int shift;
    const struct clk_ops *ops;
    unsigned long flags;
}};

#define GATE_MTK_FLAGS(_id, _name, _parent, _regs, _shift, _ops, _flags) {{ \\
    .id = _id,                                                              \\
    .name = _name,                                                          \\
    .parent_name = _parent,                                                 \\
    .regs = _regs,                                                          \\
    .shift = _shift,                                                        \\
    .ops = _ops,                                                            \\
    .flags = _flags,                                                        \\
}}

#define GATE_MTK(_id, _name, _parent, _regs, _shift, _ops) \\
    GATE_MTK_FLAGS(_id, _name, _parent, _regs, _shift, _ops, 0)

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

{c_slice}

int main(void)
{{
    size_t i, j;

    assert(ARRAY_SIZE(ifrao_clks) == 9);
    for (i = 0; i < ARRAY_SIZE(ifrao_clks); i++) {{
        const struct mtk_gate *g = &ifrao_clks[i];
        assert(g->id > 0 && g->id < MT6855_INFRACFG_AO_NR_CLK);
        assert(g->shift >= 0 && g->shift < 32);
        assert(g->name != NULL && g->name[0] != '\\0');
        assert(strcmp(g->parent_name, "clk26m") == 0);
        assert(g->ops == &mtk_clk_gate_ops_setclr);
        assert(g->regs != NULL);
        assert(g->regs->set_ofs + 4 == g->regs->clr_ofs);
        assert(g->regs->sta_ofs > g->regs->clr_ofs);
        for (j = i + 1; j < ARRAY_SIZE(ifrao_clks); j++) {{
            assert(g->id != ifrao_clks[j].id);
            assert(strcmp(g->name, ifrao_clks[j].name) != 0);
            assert(!(g->regs == ifrao_clks[j].regs && g->shift == ifrao_clks[j].shift));
        }}
    }}
    return 0;
}}
"""
        with tempfile.TemporaryDirectory() as tmpdir:
            src_path = Path(tmpdir) / "test_ifrao.c"
            bin_path = Path(tmpdir) / "test_ifrao"
            src_path.write_text(harness)
            subprocess.run(
                [cc, "-Wall", "-Wextra", "-Werror", str(src_path), "-o", str(bin_path)],
                check=True,
            )
            subprocess.run([str(bin_path)], check=True)


if __name__ == "__main__":
    unittest.main()
