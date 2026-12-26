#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for AW88395 transient I2C retry and MT6855 card fallback.

Covers the boot a48c1d91 regression where aw88395 6-0035 hit -ENXIO (-6)
during aw_dev_reg_update() and left soc:sound deferred on unbind_card_list
with zero ALSA sound cards (/proc/asound/cards empty).

1. Static checks on:
   - sound/soc/codecs/aw88395/aw88395.c
   - sound/soc/codecs/aw88395/aw88395_device.c
   - sound/soc/mediatek/mt6855/mt6855-mt6369.c
   - sound/soc/codecs/mt6369-accdet.c
2. Host-side C harnesses extracting the real functions from those files and
   compiling them with minimal shims to verify retry, DSP error propagation,
   dummy speaker fallback, late speaker-codec rebind, rebind failure restore,
   removal guards, and accdet jack cleanup.

NOTE: Host-side verification only; not silicon boot proof (requires kernel /
module rebuild and flash).
"""

import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
AW88395_C = REPO_ROOT / "sound/soc/codecs/aw88395/aw88395.c"
AW88395_DEV_C = REPO_ROOT / "sound/soc/codecs/aw88395/aw88395_device.c"
MT6855_CARD_C = REPO_ROOT / "sound/soc/mediatek/mt6855/mt6855-mt6369.c"
MT6369_ACCDET_C = REPO_ROOT / "sound/soc/codecs/mt6369-accdet.c"


def _find_compiler():
    for cc in ("clang", "gcc"):
        path = shutil.which(cc)
        if path:
            return path
    return None


def _extract_c_block(src: str, signature_regex: str) -> str:
    """Extract a balanced-brace C block (struct/function) from src."""
    match = re.search(signature_regex, src, re.M)
    if not match:
        raise AssertionError(f"Could not locate pattern: {signature_regex}")
    start = match.start()
    brace_open = src.find("{", match.end() - 1)
    if brace_open == -1:
        raise AssertionError(f"Missing opening brace for: {signature_regex}")

    depth = 0
    i = brace_open
    n = len(src)
    while i < n:
        ch = src[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                while end < n and src[end] in " \t":
                    end += 1
                if end < n and src[end] == ";":
                    end += 1
                return src[start:end]
        i += 1
    raise AssertionError(f"Unbalanced braces for: {signature_regex}")


def _extract_define(src: str, name: str) -> str:
    match = re.search(rf"^\s*#define\s+{re.escape(name)}\b.*$", src, re.M)
    if not match:
        raise AssertionError(f"Could not locate #define {name}")
    return match.group(0)


class TestAw88395AndCardRecovery(unittest.TestCase):
    """Static and compiled host-harness tests for AW88395 + MT6855 card."""

    @classmethod
    def setUpClass(cls):
        cls.aw_src = AW88395_C.read_text(encoding="utf-8")
        cls.aw_dev_src = AW88395_DEV_C.read_text(encoding="utf-8")
        cls.card_src = MT6855_CARD_C.read_text(encoding="utf-8")
        cls.accdet_src = MT6369_ACCDET_C.read_text(encoding="utf-8")

    def test_static_aw88395_parses_cfg_once_and_retries_hw_init(self):
        fn = _extract_c_block(
            self.aw_src,
            r"static\s+int\s+aw88395_request_firmware_file\s*\([^)]*\)",
        )
        fn_code = re.sub(r"/\*.*?\*/", "", fn, flags=re.S)
        self.assertEqual(len(re.findall(r"\baw88395_dev_cfg_load\s*\(", fn_code)), 1)
        self.assertNotIn("aw88395_dev_init(", fn_code)
        self.assertIn("aw88395_dev_hw_init(", fn_code)
        self.assertIn("aw88395_is_transient_i2c_err(", fn_code)
        self.assertIn("aw88395_hw_reset(", fn_code)
        self.assertIn("msleep(", fn_code)
        self.assertLess(
            fn_code.index("aw88395_dev_cfg_load("),
            fn_code.index("for (attempt = 0;"),
        )

    def test_static_aw88395_dsp_update_propagates_container_error(self):
        for name in ("aw_dev_dsp_update_fw", "aw_dev_dsp_update_cfg"):
            fn = _extract_c_block(
                self.aw_dev_src,
                rf"static\s+int\s+{name}\s*\([^)]*\)",
            )
            self.assertRegex(fn, r"ret\s*=\s*aw_dev_dsp_update_container\s*\(")
            self.assertIn("if (ret)", fn)
            self.assertLess(fn.index("if (ret)"), fn.index("len = len;"))

    def test_static_mt6855_card_lifecycle_and_accdet_deinit(self):
        probe_fn = _extract_c_block(
            self.card_src,
            r"static\s+int\s+mt6855_mt6369_dev_probe\s*\([^)]*\)",
        )
        remove_fn = _extract_c_block(
            self.card_src,
            r"static\s+void\s+mt6855_mt6369_dev_remove\s*\([^)]*\)",
        )
        card_def = _extract_c_block(
            self.card_src,
            r"static\s+struct\s+snd_soc_card\s+mt6855_mt6369_card\s*=",
        )
        self.assertNotIn("devm_snd_soc_register_card(", probe_fn)
        self.assertIn("snd_soc_register_card(", probe_fn)
        self.assertIn("snd_soc_card_is_instantiated(", probe_fn)
        self.assertIn("bus_register_notifier(&i2c_bus_type", probe_fn)
        self.assertIn("schedule_delayed_work(&priv->fallback_work", probe_fn)
        # OF node refs must stay held until dev_remove for late rebind.
        self.assertNotIn("of_node_put(priv->platform_node)", probe_fn)
        self.assertNotIn("of_node_put(priv->pmic_codec_node)", probe_fn)
        self.assertIn("bus_unregister_notifier(&i2c_bus_type", remove_fn)
        self.assertIn("cancel_delayed_work_sync(&priv->fallback_work)", remove_fn)
        self.assertIn("cancel_delayed_work_sync(&priv->rebind_work)", remove_fn)
        self.assertIn("snd_soc_unregister_card(", remove_fn)
        self.assertIn("mt6855_mt6369_put_nodes(", remove_fn)
        self.assertIn(".remove = mt6855_mt6369_card_remove", card_def)
        # Probe must register notifier unconditionally, outside state_lock,
        # and before snd_soc_register_card() (unregistered on error path).
        probe_code = re.sub(r"/\*.*?\*/", "", probe_fn, flags=re.S)
        self.assertNotIn("scoped_guard(mutex, &priv->state_lock) {\n\t\tbus_register_notifier", probe_code)
        self.assertLess(
            probe_code.index("bus_register_notifier("),
            probe_code.index("snd_soc_register_card("),
        )
        self.assertLess(
            probe_code.index("bus_register_notifier("),
            probe_code.index("if (need_defer_setup)"),
        )
        self.assertIn("bus_unregister_notifier(&i2c_bus_type", probe_code)
        self.assertIn("cancel_delayed_work_sync(&priv->fallback_work)", probe_code)
        self.assertIn("cancel_delayed_work_sync(&priv->rebind_work)", probe_code)

        notify_fn = _extract_c_block(
            self.card_src,
            r"static\s+int\s+mt6855_mt6369_i2c_notify\s*\([^)]*\)",
        )
        self.assertIn("BUS_NOTIFY_BOUND_DRIVER", notify_fn)
        self.assertIn("BUS_NOTIFY_UNBOUND_DRIVER", notify_fn)
        self.assertIn("BUS_NOTIFY_REMOVED_DEVICE", notify_fn)
        self.assertIn("cancel_delayed_work(&priv->fallback_work)", notify_fn)
        self.assertIn("cancel_delayed_work(&priv->rebind_work)", notify_fn)
        self.assertNotIn("cancel_delayed_work_sync(", notify_fn)

        accdet_deinit = _extract_c_block(
            self.accdet_src,
            r"void\s+mt6369_accdet_deinit\s*\([^)]*\)",
        )
        self.assertIn("mutex_lock(&priv->lock)", accdet_deinit)
        self.assertIn("if (priv->jack == jack)", accdet_deinit)
        self.assertIn("priv->jack = NULL;", accdet_deinit)

    def test_host_harness_aw88395_retry_and_dsp_errors(self):
        cc = _find_compiler()
        if not cc:
            self.skipTest("no host C compiler available")

        defs = "\n".join(
            [
                _extract_define(self.aw_src, "AW88395_DEV_INIT_RETRIES"),
                _extract_define(self.aw_src, "AW88395_DEV_INIT_RETRY_MS"),
                _extract_c_block(
                    self.aw_src,
                    r"static\s+bool\s+aw88395_is_transient_i2c_err\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.aw_src,
                    r"static\s+int\s+aw88395_request_firmware_file\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.aw_dev_src,
                    r"static\s+int\s+aw_dev_dsp_update_fw\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.aw_dev_src,
                    r"static\s+int\s+aw_dev_dsp_update_cfg\s*\([^)]*\)",
                ),
            ]
        )

        harness = f"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AW88395_ACF_FILE "aw88395_acf.bin"
#define AW88395_DEV_FW_FAILED 0
#define AW88395_DEV_FW_OK 1
#define AW88395_DSP_FW_ADDR 0x8000
#define AW88395_DSP_CFG_ADDR 0x8100
#define AW88395_DSP_CRC_NA 0
#define GFP_KERNEL 0
#define __free(x) __attribute__((cleanup(__free_##x)))

struct firmware {{
\tsize_t size;
\tconst uint8_t *data;
}};
static inline void __free_firmware(const struct firmware **p) {{ (void)p; }}

struct aw_container {{
\tint len;
\tuint8_t data[];
}};

struct aw_vmax_desc {{
\tunsigned int init_vmax;
}};

struct aw_cali_desc {{
\tint ra;
}};

struct aw_device {{
\tvoid *dev;
\tint fw_status;
\tunsigned int dsp_fw_len;
\tunsigned int dsp_cfg_len;
\tstruct aw_cali_desc cali_desc;
\tstruct aw_vmax_desc vmax_desc;
\tint dsp_crc_st;
}};

struct aw88395 {{
\tint lock;
\tstruct aw_device *aw_pa;
\tstruct aw_container *aw_cfg;
}};

#define scoped_guard(kind, lck) for (int _sg = 1; _sg; _sg = 0)
#define dev_err(dev, fmt, ...) ((void)0)
#define dev_warn(dev, fmt, ...) ((void)0)
#define dev_info(dev, fmt, ...) ((void)0)
#define dev_dbg(dev, fmt, ...) ((void)0)
#define struct_size(p, member, count) (sizeof(*(p)) + (count))

static uint8_t g_fw_bytes[16] = {{ 1, 2, 3, 4 }};
static struct firmware g_fw = {{ .size = sizeof(g_fw_bytes), .data = g_fw_bytes }};
static int g_cfg_load_ret;
static int g_cfg_load_calls;
static int g_hw_init_rets[4];
static int g_hw_init_calls;
static int g_reset_calls;
static unsigned int g_sleep_ms[4];
static int g_sleep_calls;
static int g_container_ret;
static struct aw_container *g_alloc_cfg;

static void *devm_kzalloc(void *dev, size_t size, int gfp)
{{
\t(void)dev; (void)gfp;
\tfree(g_alloc_cfg);
\tg_alloc_cfg = calloc(1, size);
\treturn g_alloc_cfg;
}}

static int request_firmware(const struct firmware **fw, const char *name, void *dev)
{{
\t(void)name; (void)dev;
\t*fw = &g_fw;
\treturn 0;
}}

static int aw88395_dev_load_acf_check(struct aw_device *aw_dev, struct aw_container *cfg)
{{
\t(void)aw_dev; (void)cfg;
\treturn 0;
}}

static int aw88395_dev_cfg_load(struct aw_device *aw_dev, struct aw_container *cfg)
{{
\t(void)cfg;
\tg_cfg_load_calls++;
\tif (g_cfg_load_ret)
\t\treturn g_cfg_load_ret;
\taw_dev->fw_status = AW88395_DEV_FW_OK;
\treturn 0;
}}

static void msleep(unsigned int ms)
{{
\tif (g_sleep_calls < 4)
\t\tg_sleep_ms[g_sleep_calls] = ms;
\tg_sleep_calls++;
}}

static void aw88395_hw_reset(struct aw88395 *aw88395)
{{
\t(void)aw88395;
\tg_reset_calls++;
}}

static int aw88395_dev_hw_init(struct aw_device *aw_dev)
{{
\t(void)aw_dev;
\treturn g_hw_init_rets[g_hw_init_calls++];
}}

static int aw_dev_dsp_update_container(struct aw_device *aw_dev,
\t\t\t\t       unsigned char *data, unsigned int len,
\t\t\t\t       unsigned short base)
{{
\t(void)aw_dev; (void)data; (void)len; (void)base;
\treturn g_container_ret;
}}

static int aw_dev_copy_to_crc_dsp_cfg(struct aw_device *aw_dev,
\t\t\t\t      unsigned char *data, unsigned int size)
{{
\t(void)aw_dev; (void)data; (void)size;
\treturn 0;
}}
static int aw_dev_set_vcalb(struct aw_device *aw_dev) {{ (void)aw_dev; return 0; }}
static int aw_dev_get_ra(struct aw_cali_desc *c) {{ (void)c; return 0; }}
static int aw_dev_get_cali_f0_delay(struct aw_device *aw_dev) {{ (void)aw_dev; return 0; }}
static int aw_dev_get_vmax(struct aw_device *aw_dev, unsigned int *v)
{{
\t(void)aw_dev; *v = 0; return 0;
}}

{defs}

static void reset_env(struct aw88395 *aw, struct aw_device *dev)
{{
\tmemset(aw, 0, sizeof(*aw));
\tmemset(dev, 0, sizeof(*dev));
\taw->aw_pa = dev;
\tg_cfg_load_ret = 0;
\tg_cfg_load_calls = 0;
\tmemset(g_hw_init_rets, 0, sizeof(g_hw_init_rets));
\tg_hw_init_calls = 0;
\tg_reset_calls = 0;
\tmemset(g_sleep_ms, 0, sizeof(g_sleep_ms));
\tg_sleep_calls = 0;
\tg_container_ret = 0;
}}

int main(void)
{{
\tstruct aw88395 aw;
\tstruct aw_device dev;
\tunsigned char buf[8] = {{ 0 }};

\t/* 1. Single transient -ENXIO recovers on retry 2 without re-parsing ACF. */
\treset_env(&aw, &dev);
\tg_hw_init_rets[0] = -ENXIO;
\tg_hw_init_rets[1] = 0;
\tassert(aw88395_request_firmware_file(&aw) == 0);
\tassert(g_cfg_load_calls == 1);
\tassert(g_hw_init_calls == 2);
\tassert(g_reset_calls == 1);
\tassert(g_sleep_calls == 1 && g_sleep_ms[0] == 50);
\tassert(dev.fw_status == AW88395_DEV_FW_OK);

\t/* 2. Two transient errors (-ETIMEDOUT, -EIO) recover on attempt 3. */
\treset_env(&aw, &dev);
\tg_hw_init_rets[0] = -ETIMEDOUT;
\tg_hw_init_rets[1] = -EIO;
\tg_hw_init_rets[2] = 0;
\tassert(aw88395_request_firmware_file(&aw) == 0);
\tassert(g_cfg_load_calls == 1);
\tassert(g_hw_init_calls == 3);
\tassert(g_reset_calls == 2);
\tassert(g_sleep_calls == 2 && g_sleep_ms[0] == 50 && g_sleep_ms[1] == 100);

\t/* 3. Persistent -ENXIO stops after 3 attempts and marks FW failed. */
\treset_env(&aw, &dev);
\tg_hw_init_rets[0] = -ENXIO;
\tg_hw_init_rets[1] = -ENXIO;
\tg_hw_init_rets[2] = -ENXIO;
\tassert(aw88395_request_firmware_file(&aw) == -ENXIO);
\tassert(g_cfg_load_calls == 1);
\tassert(g_hw_init_calls == 3);
\tassert(g_reset_calls == 2);
\tassert(dev.fw_status == AW88395_DEV_FW_FAILED);

\t/* 4. Non-transient -EINVAL does not retry or reset. */
\treset_env(&aw, &dev);
\tg_hw_init_rets[0] = -EINVAL;
\tassert(aw88395_request_firmware_file(&aw) == -EINVAL);
\tassert(g_cfg_load_calls == 1);
\tassert(g_hw_init_calls == 1);
\tassert(g_reset_calls == 0);
\tassert(g_sleep_calls == 0);
\tassert(dev.fw_status == AW88395_DEV_FW_FAILED);

\t/* 5. cfg_load failure returns -EINVAL immediately without hw_init. */
\treset_env(&aw, &dev);
\tg_cfg_load_ret = -EILSEQ;
\tassert(aw88395_request_firmware_file(&aw) == -EINVAL);
\tassert(g_cfg_load_calls == 1);
\tassert(g_hw_init_calls == 0);
\tassert(g_reset_calls == 0);

\t/* 6. DSP FW/CFG update propagates container -ENXIO without updating len. */
\treset_env(&aw, &dev);
\tg_container_ret = -ENXIO;
\tassert(aw_dev_dsp_update_fw(&dev, buf, sizeof(buf)) == -ENXIO);
\tassert(dev.dsp_fw_len == 0);
\tassert(aw_dev_dsp_update_cfg(&dev, buf, sizeof(buf)) == -ENXIO);
\tassert(dev.dsp_cfg_len == 0);

\tg_container_ret = 0;
\tassert(aw_dev_dsp_update_fw(&dev, buf, sizeof(buf)) == 0);
\tassert(dev.dsp_fw_len == sizeof(buf));
\tassert(aw_dev_dsp_update_cfg(&dev, buf, sizeof(buf)) == 0);
\tassert(dev.dsp_cfg_len == sizeof(buf));

\tfree(g_alloc_cfg);
\tprintf("aw88395_harness_ok\\n");
\treturn 0;
}}
"""
        with tempfile.TemporaryDirectory() as tmp:
            c_file = Path(tmp) / "aw88395_harness.c"
            exe = Path(tmp) / "aw88395_harness"
            c_file.write_text(harness, encoding="utf-8")
            subprocess.run([cc, "-Wall", "-Wextra", "-Werror", str(c_file), "-o", str(exe)], check=True)
            res = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
            self.assertIn("aw88395_harness_ok", res.stdout)

    def test_host_harness_mt6855_card_fallback_and_rebind(self):
        cc = _find_compiler()
        if not cc:
            self.skipTest("no host C compiler available")

        priv_def = _extract_c_block(
            self.card_src,
            r"struct\s+mt6855_mt6369_priv\s*\{",
        )
        defs = "\n".join(
            [
                _extract_define(self.card_src, "MT6855_SPK_FALLBACK_DELAY_MS"),
                _extract_define(self.card_src, "MT6855_SPK_REBIND_DELAY_MS"),
                _extract_c_block(
                    self.card_src,
                    r"static\s+int\s+mt6855_mt6369_card_remove\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.card_src,
                    r"static\s+void\s+mt6855_mt6369_set_i2s3_dummy\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.card_src,
                    r"static\s+bool\s+mt6855_mt6369_is_spk_dai_ready\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.card_src,
                    r"static\s+void\s+mt6855_mt6369_fallback_work\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.card_src,
                    r"static\s+void\s+mt6855_mt6369_rebind_work\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.card_src,
                    r"static\s+int\s+mt6855_mt6369_i2c_notify\s*\([^)]*\)",
                ),
                _extract_c_block(
                    self.accdet_src,
                    r"void\s+mt6369_accdet_deinit\s*\([^)]*\)",
                ),
            ]
        )

        harness = f"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define BUS_NOTIFY_BOUND_DRIVER 1
#define BUS_NOTIFY_UNBIND_DRIVER 2
#define BUS_NOTIFY_UNBOUND_DRIVER 3
#define BUS_NOTIFY_REMOVED_DEVICE 4
#define NOTIFY_DONE 0
#define NOTIFY_OK 1
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define msecs_to_jiffies(ms) (ms)
#define dev_info(dev, fmt, ...) ((void)0)
#define dev_warn(dev, fmt, ...) ((void)0)
#define dev_err(dev, fmt, ...) ((void)0)

struct mutex {{ int held; }};
static void mutex_lock(struct mutex *m) {{ assert(!m->held); m->held = 1; }}
static void mutex_unlock(struct mutex *m) {{ assert(m->held); m->held = 0; }}
static inline void __guard_unlock_mutex(struct mutex **mp) {{ if (*mp) mutex_unlock(*mp); }}
static inline struct mutex *__guard_lock_mutex(struct mutex *m) {{ mutex_lock(m); return m; }}
#define guard(kind) __attribute__((cleanup(__guard_unlock_##kind))) struct kind *_gm = __guard_lock_##kind

struct work_struct {{ int dummy; }};
struct delayed_work {{ struct work_struct work; }};
struct notifier_block {{ int (*notifier_call)(struct notifier_block *, unsigned long, void *); }};
struct device_node {{ const char *name; }};
struct device {{ struct device_node *of_node; }};
struct snd_soc_jack {{ int id; }};
struct snd_soc_dai_link_component {{
\tstruct device_node *of_node;
\tconst char *name;
\tconst char *dai_name;
}};
struct snd_soc_dai_link {{
\tstruct snd_soc_dai_link_component *codecs;
\tint num_codecs;
}};
struct snd_soc_card {{
\tstruct device *dev;
\tstruct mt6855_mt6369_priv *drvdata;
\tint num_links;
\tint instantiated;
\tint (*remove)(struct snd_soc_card *);
}};
struct mt6369_accdet_priv {{
\tstruct mutex lock;
\tstruct snd_soc_jack *jack;
}};

{priv_def}

static struct snd_soc_dai_link_component snd_soc_dummy_dlc = {{
\t.name = "snd-soc-dummy",
\t.dai_name = "snd-soc-dummy-dai",
}};
static struct mt6369_accdet_priv g_accdet_obj;
static struct mt6369_accdet_priv *g_accdet = &g_accdet_obj;

static int g_spk_dai_ready;
static int g_register_calls;
static int g_unregister_calls;
static int g_register_ret_seq[4];
static int g_register_inst_seq[4];
static int g_sched_calls;
static unsigned long g_sched_delay;
static struct delayed_work *g_sched_work;
static int g_cancel_calls;
static struct delayed_work *g_cancel_work;

static struct device_node *dev_of_node(struct device *d) {{ return d->of_node; }}
static void *snd_soc_card_get_drvdata(struct snd_soc_card *c) {{ return c->drvdata; }}
static bool snd_soc_card_is_instantiated(struct snd_soc_card *c) {{ return c->instantiated != 0; }}
static void *snd_soc_find_dai_with_mutex(const struct snd_soc_dai_link_component *dlc)
{{
\treturn (g_spk_dai_ready && dlc->of_node != NULL) ? (void *)1 : NULL;
}}
static void schedule_delayed_work(struct delayed_work *w, unsigned long delay)
{{
\tg_sched_calls++;
\tg_sched_work = w;
\tg_sched_delay = delay;
}}
static bool cancel_delayed_work(struct delayed_work *w)
{{
\tg_cancel_calls++;
\tg_cancel_work = w;
\treturn true;
}}
static void snd_soc_unregister_card(struct snd_soc_card *c)
{{
\tg_unregister_calls++;
\tif (c->remove)
\t\tc->remove(c);
\tc->instantiated = 0;
}}
static int snd_soc_register_card(struct snd_soc_card *c)
{{
\tint idx = g_register_calls++;
\tint ret = g_register_ret_seq[idx];
\tif (!ret) {{
\t\tc->instantiated = g_register_inst_seq[idx];
\t\tif (c->instantiated)
\t\t\tg_accdet->jack = &c->drvdata->headset_jack;
\t}}
\treturn ret;
}}

void mt6369_accdet_deinit(struct snd_soc_jack *jack);

{defs}

static void init_env(struct mt6855_mt6369_priv *priv, struct snd_soc_card *card,
\t\t     struct snd_soc_dai_link *i2s3, struct device *card_dev,
\t\t     struct device_node *spk_np)
{{
\tmemset(priv, 0, sizeof(*priv));
\tmemset(card, 0, sizeof(*card));
\tmemset(i2s3, 0, sizeof(*i2s3));
\tmemset(&g_accdet_obj, 0, sizeof(g_accdet_obj));
\tg_accdet = &g_accdet_obj;
\tg_spk_dai_ready = 0;
\tg_register_calls = 0;
\tg_unregister_calls = 0;
\tmemset(g_register_ret_seq, 0, sizeof(g_register_ret_seq));
\tmemset(g_register_inst_seq, 0, sizeof(g_register_inst_seq));
\tg_sched_calls = 0;
\tg_sched_delay = 0;
\tg_sched_work = NULL;
\tg_cancel_calls = 0;
\tg_cancel_work = NULL;

\tpriv->card = card;
\tpriv->i2s3_link = i2s3;
\tpriv->spk_codec_node = spk_np;
\tpriv->spk_codecs[0].of_node = spk_np;
\tpriv->spk_codecs[0].dai_name = "aw88395-aif";
\tpriv->card_registered = true;
\tpriv->i2s3_link->codecs = priv->spk_codecs;
\tpriv->i2s3_link->num_codecs = 1;
\tpriv->i2c_nb.notifier_call = mt6855_mt6369_i2c_notify;
\tpriv->headset_jack.id = 42;

\tcard->dev = card_dev;
\tcard->drvdata = priv;
\tcard->num_links = 10;
\tcard->instantiated = 0;
\tcard->remove = mt6855_mt6369_card_remove;
}}

int main(void)
{{
\tstruct device_node spk_np = {{ .name = "aw883xx@35" }};
\tstruct device_node other_np = {{ .name = "cst816s@15" }};
\tstruct device card_dev = {{ 0 }};
\tstruct device spk_dev = {{ .of_node = &spk_np }};
\tstruct device other_dev = {{ .of_node = &other_np }};
\tstruct snd_soc_dai_link i2s3;
\tstruct snd_soc_card card;
\tstruct mt6855_mt6369_priv priv;
\tstruct snd_soc_jack foreign_jack = {{ .id = 99 }};

\t/* 1. Missing speaker codec at timeout -> falls back to snd-soc-dummy. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tg_register_inst_seq[0] = 1;
\tmt6855_mt6369_fallback_work(&priv.fallback_work.work);
\tassert(g_unregister_calls == 1 && g_register_calls == 1);
\tassert(priv.using_dummy_spk && priv.card_registered);
\tassert(i2s3.codecs == &snd_soc_dummy_dlc && i2s3.num_codecs == 1);
\tassert(card.instantiated == 1);
\tassert(g_accdet->jack == &priv.headset_jack);

\t/* 2. Unrelated I2C bind does not trigger rebind; matching bind schedules it. */
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_BOUND_DRIVER, &other_dev) == NOTIFY_DONE);
\tassert(g_sched_calls == 0);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_UNBIND_DRIVER, &spk_dev) == NOTIFY_DONE);
\tassert(g_sched_calls == 0);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_BOUND_DRIVER, &spk_dev) == NOTIFY_OK);
\tassert(g_sched_calls == 1 && g_sched_work == &priv.rebind_work && g_sched_delay == MT6855_SPK_REBIND_DELAY_MS);

\t/* 3. Non-matching jack deinit leaves active jack intact; matching clears it. */
\tmt6369_accdet_deinit(&foreign_jack);
\tassert(g_accdet->jack == &priv.headset_jack);
\tmt6369_accdet_deinit(&priv.headset_jack);
\tassert(g_accdet->jack == NULL);

\t/* 4. Speaker codec appears -> rebind_work upgrades card back to real codec. */
\tg_accdet->jack = &priv.headset_jack;
\tg_spk_dai_ready = 1;
\tg_register_inst_seq[1] = 1;
\tmt6855_mt6369_rebind_work(&priv.rebind_work.work);
\tassert(g_unregister_calls == 2 && g_register_calls == 2);
\tassert(!priv.using_dummy_spk && priv.card_registered);
\tassert(i2s3.codecs == priv.spk_codecs && i2s3.num_codecs == 1);
\tassert(card.instantiated == 1);
\tassert(g_accdet->jack == &priv.headset_jack);

\t/* 5. Real rebind fails to instantiate -> restores dummy fallback cleanly. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tmt6855_mt6369_set_i2s3_dummy(&priv, true);
\tcard.instantiated = 1;
\tg_spk_dai_ready = 1;
\tg_register_inst_seq[0] = 0; /* real codec bind still deferred */
\tg_register_inst_seq[1] = 1; /* dummy fallback restored */
\tmt6855_mt6369_rebind_work(&priv.rebind_work.work);
\tassert(g_unregister_calls == 2 && g_register_calls == 2);
\tassert(priv.using_dummy_spk && priv.card_registered);
\tassert(i2s3.codecs == &snd_soc_dummy_dlc && card.instantiated == 1);

\t/* 6. Deferred card with speaker DAI already ready does not fall back. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tg_spk_dai_ready = 1;
\tmt6855_mt6369_fallback_work(&priv.fallback_work.work);
\tassert(g_unregister_calls == 0 && g_register_calls == 0);
\tassert(!priv.using_dummy_spk);

\t/* 7. Already instantiated card is untouched by fallback_work. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tcard.instantiated = 1;
\tmt6855_mt6369_fallback_work(&priv.fallback_work.work);
\tassert(g_unregister_calls == 0 && g_register_calls == 0);

\t/* 8. removing=true suppresses fallback, notifier, and rebind. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tpriv.removing = true;
\tmt6855_mt6369_fallback_work(&priv.fallback_work.work);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_UNBOUND_DRIVER, &spk_dev) == NOTIFY_DONE);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_REMOVED_DEVICE, &spk_dev) == NOTIFY_DONE);
\tmt6855_mt6369_set_i2s3_dummy(&priv, true);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_BOUND_DRIVER, &spk_dev) == NOTIFY_DONE);
\tg_spk_dai_ready = 1;
\tmt6855_mt6369_rebind_work(&priv.rebind_work.work);
\tassert(g_unregister_calls == 0 && g_register_calls == 0 && g_sched_calls == 0 && g_cancel_calls == 0);

\t/* 9. Runtime unbind/remove while instantiated tears down card -> fallback -> rebind (2x). */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tcard.instantiated = 1;
\tg_spk_dai_ready = 1;
\tfor (int cycle = 0; cycle < 2; cycle++) {{
\t\tint base_unreg = g_unregister_calls;
\t\tint base_reg = g_register_calls;

\t\t/* Unrelated device unbind/remove is ignored. */
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_UNBOUND_DRIVER, &other_dev) == NOTIFY_DONE);
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_REMOVED_DEVICE, &other_dev) == NOTIFY_DONE);
\t\tassert(g_sched_calls == 0 && g_cancel_calls == 0);

\t\t/* soc-core unbinds card synchronously when speaker codec leaves. */
\t\tcard.instantiated = 0;
\t\tmt6855_mt6369_card_remove(&card);
\t\tg_accdet->jack = NULL;
\t\tg_spk_dai_ready = 0;

\t\t/* Cycle 0 tests UNBOUND_DRIVER, cycle 1 tests REMOVED_DEVICE. */
\t\tunsigned long ev = (cycle == 0) ? BUS_NOTIFY_UNBOUND_DRIVER : BUS_NOTIFY_REMOVED_DEVICE;
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, ev, &spk_dev) == NOTIFY_OK);
\t\tassert(g_cancel_calls == 1 && g_cancel_work == &priv.rebind_work);
\t\tassert(g_sched_calls == 1 && g_sched_work == &priv.fallback_work &&
\t\t       g_sched_delay == MT6855_SPK_FALLBACK_DELAY_MS);
\t\tg_sched_calls = 0; g_cancel_calls = 0;

\t\t/* fallback_work re-registers card in degraded dummy mode. */
\t\tg_register_inst_seq[base_reg] = 1;
\t\tmt6855_mt6369_fallback_work(&priv.fallback_work.work);
\t\tassert(g_unregister_calls == base_unreg + 1);
\t\tassert(g_register_calls == base_reg + 1);
\t\tassert(priv.using_dummy_spk && priv.card_registered);
\t\tassert(i2s3.codecs == &snd_soc_dummy_dlc && card.instantiated == 1);
\t\tassert(g_accdet->jack == &priv.headset_jack);

\t\t/* Duplicate UNBOUND/REMOVED while already on dummy is ignored. */
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_UNBOUND_DRIVER, &spk_dev) == NOTIFY_DONE);
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_REMOVED_DEVICE, &spk_dev) == NOTIFY_DONE);
\t\tassert(g_sched_calls == 0);
\t\tg_cancel_calls = 0;

\t\t/* Re-binding speaker codec schedules rebind_work and restores real DAI. */
\t\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_BOUND_DRIVER, &spk_dev) == NOTIFY_OK);
\t\tassert(g_cancel_calls == 1 && g_cancel_work == &priv.fallback_work);
\t\tassert(g_sched_calls == 1 && g_sched_work == &priv.rebind_work &&
\t\t       g_sched_delay == MT6855_SPK_REBIND_DELAY_MS);
\t\tg_sched_calls = 0; g_cancel_calls = 0;

\t\tg_spk_dai_ready = 1;
\t\tg_register_inst_seq[base_reg + 1] = 1;
\t\tmt6855_mt6369_rebind_work(&priv.rebind_work.work);
\t\tassert(g_unregister_calls == base_unreg + 2);
\t\tassert(g_register_calls == base_reg + 2);
\t\tassert(!priv.using_dummy_spk && priv.card_registered);
\t\tassert(i2s3.codecs == priv.spk_codecs && card.instantiated == 1);
\t\tassert(g_accdet->jack == &priv.headset_jack);
\t}}

\t/* 10. Quick bind while not yet on dummy cancels pending fallback_work. */
\tinit_env(&priv, &card, &i2s3, &card_dev, &spk_np);
\tassert(mt6855_mt6369_i2c_notify(&priv.i2c_nb, BUS_NOTIFY_BOUND_DRIVER, &spk_dev) == NOTIFY_DONE);
\tassert(g_cancel_calls == 1 && g_cancel_work == &priv.fallback_work);
\tassert(g_sched_calls == 0);

\tprintf("mt6855_card_harness_ok\\n");
\treturn 0;
}}
"""
        with tempfile.TemporaryDirectory() as tmp:
            c_file = Path(tmp) / "mt6855_card_harness.c"
            exe = Path(tmp) / "mt6855_card_harness"
            c_file.write_text(harness, encoding="utf-8")
            subprocess.run([cc, "-Wall", "-Wextra", "-Werror", str(c_file), "-o", str(exe)], check=True)
            res = subprocess.run([str(exe)], check=True, capture_output=True, text=True)
            self.assertIn("mt6855_card_harness_ok", res.stdout)


if __name__ == "__main__":
    unittest.main()
