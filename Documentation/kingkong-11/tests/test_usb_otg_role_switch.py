#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Host-side behavioral tests for the #111 USB-C OTG role-switch fixes.

Compiles the real mtk_otg_switch_apply_role() helpers extracted from
drivers/usb/musb/mediatek.c against lightweight C register/callback stubs to
verify ordering invariants (PHY IDDIG before SESSION, SOFTCONN cleared and
MUSB IRQs re-armed on host entry, root disconnect + gadget restore on exit,
no recursive lock/sleep when lock_held=true), and checks the companion guards
in musb_gadget.c, tcpci_mt6375.c, and mt6375-battery.c.

NOTE: Host-side verification only; physical OTG enumeration and VBUS boost
must be measured on KingKong 11 silicon.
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
MEDIATEK_C = REPO_ROOT / "drivers/usb/musb/mediatek.c"
MUSB_GADGET_C = REPO_ROOT / "drivers/usb/musb/musb_gadget.c"
TCPCI_C = REPO_ROOT / "drivers/usb/typec/tcpm/tcpci_mt6375.c"
BATTERY_C = REPO_ROOT / "drivers/power/supply/mt6375-battery.c"


def _extract_c_block(src: str, start_marker: str, end_marker: str) -> str:
    start = src.index(start_marker)
    end = src.index(end_marker, start)
    return src[start:end]


def _strip_c_comments(code: str) -> str:
    code = re.sub(r"/\*.*?\*/", "", code, flags=re.S)
    code = re.sub(r"//.*", "", code)
    return code


class TestUsbOtgRoleSwitch(unittest.TestCase):
    def setUp(self):
        self.cc = shutil.which("clang") or shutil.which("gcc")
        if not self.cc:
            self.fail("neither clang nor gcc is available on host PATH")
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-usb-otg-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.tmp_path = Path(self.tmpdir.name)

    def test_mediatek_role_switch_ordering_and_irq_rearm(self):
        src = MEDIATEK_C.read_text(encoding="utf-8")
        extracted = _extract_c_block(
            src,
            "static u8 mtk_musb_base_power(",
            "static int musb_usb_role_sx_set(",
        )
        harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define EAGAIN 11
#define EINVAL 22
#define CONFIG_USB_INVENTRA_DMA 1

#define USB_L1INTM 0x00a4
#define MUSB_POWER 0x01
#define MUSB_INTRTX 0x02
#define MUSB_INTRRX 0x04
#define MUSB_INTRTXE 0x06
#define MUSB_INTRRXE 0x08
#define MUSB_INTRUSB 0x0a
#define MUSB_INTRUSBE 0x0b
#define MUSB_DEVCTL 0x60
#define MUSB_HSDMA_INTR 0x200

#define MUSB_POWER_ISOUPDATE 0x80
#define MUSB_POWER_SOFTCONN 0x40
#define MUSB_POWER_HSENAB 0x20
#define MUSB_DEVCTL_BDEVICE 0x80
#define MUSB_DEVCTL_VBUS 0x18
#define MUSB_DEVCTL_SESSION 0x01
#define USB_SPEED_HIGH 3
#define USB_SPEED_UNKNOWN 0
#define USB_PORT_STAT_POWER 0x0100
#define USB_PORT_STAT_C_CONNECTION 0x0001
#define VBUSERR_RETRY_COUNT 3

#define TX_INT_STATUS (1u << 0)
#define RX_INT_STATUS (1u << 1)
#define USBCOM_INT_STATUS (1u << 2)
#define DMA_INT_STATUS (1u << 3)
#define DMA_INTR_STATUS_MSK 0xffu
#define DMA_INTR_UNMASK_SET_MSK (0xffu << 24)

enum usb_role { USB_ROLE_NONE = 0, USB_ROLE_HOST = 1, USB_ROLE_DEVICE = 2 };
enum phy_mode { PHY_MODE_USB_OTG = 0, PHY_MODE_USB_HOST = 1, PHY_MODE_USB_DEVICE = 2 };
enum usb_otg_state { OTG_STATE_B_IDLE = 0, OTG_STATE_A_WAIT_VRISE = 1 };

struct musb_hdrc_config { int maximum_speed; };
struct hcd_self { int is_b_host; };
struct usb_hcd { struct hcd_self self; };
struct device { int dummy; };
struct phy { int dummy; };

struct musb {
	uint8_t regs[0x300];
	void *mregs;
	struct musb_hdrc_config *config;
	struct usb_hcd *hcd;
	int lock;
	int lock_depth;
	bool is_host;
	bool is_active;
	bool is_initialized;
	enum usb_otg_state state;
	u16 epmask;
	u16 intrtxe;
	u16 intrrxe;
	int vbuserr_retry;
	u32 port1_status;
	void *gadget_driver;
	u8 softconnect;
};

struct work_struct { int dummy; };

struct mtk_glue {
	struct device *dev;
	struct musb *musb;
	struct phy *phy;
	enum phy_mode phy_mode;
	enum usb_role role;
	int role_lock;
	int role_lock_depth;
	struct work_struct babble_recover_work;
};

enum event_kind {
	EV_PHY_ON, EV_PHY_OFF, EV_PHY_MODE, EV_G_DISC, EV_ROOT_DISC,
	EV_SESSION_ON, EV_SESSION_OFF, EV_USLEEP, EV_UDELAY, EV_LOCK,
	EV_POLL_SLEEP, EV_POLL_ATOMIC, EV_SOFTCONN_ON, EV_SOFTCONN_OFF,
	EV_ROLE_LOCK, EV_ROLE_UNLOCK,
};
static enum event_kind events[128];
static int ev_cnt;
static int last_phy_mode = -1;
static bool devctl_bdevice_clear_on_poll = true;
static u8 hw_devctl_vbus_bits = 0;

static int role_lock_acquires;
static int role_lock_releases;

static void log_ev(enum event_kind k) {
	assert(ev_cnt < 128);
	events[ev_cnt++] = k;
}
static int find_ev(enum event_kind k) {
	for (int i = 0; i < ev_cnt; i++) if (events[i] == k) return i;
	return -1;
}
static void reset_events(void) { ev_cnt = 0; }

static u8 impl_musb_readb(void *base, unsigned off) { return ((uint8_t *)base)[off]; }
static u16 impl_musb_readw(void *base, unsigned off) {
	u16 v; memcpy(&v, (uint8_t *)base + off, 2); return v;
}
static u32 musb_readl(void *base, unsigned off) {
	u32 v; memcpy(&v, (uint8_t *)base + off, 4); return v;
}
static void impl_musb_writeb(void *base, unsigned off, u8 v) {
	u8 prev = ((uint8_t *)base)[off];
	if (off == MUSB_DEVCTL)
		v = (v & ~MUSB_DEVCTL_VBUS) | hw_devctl_vbus_bits;
	((uint8_t *)base)[off] = v;
	if (off == MUSB_DEVCTL) {
		if ((v & MUSB_DEVCTL_SESSION) && !(prev & MUSB_DEVCTL_SESSION))
			log_ev(EV_SESSION_ON);
		else if (!(v & MUSB_DEVCTL_SESSION) && (prev & MUSB_DEVCTL_SESSION))
			log_ev(EV_SESSION_OFF);
	} else if (off == MUSB_POWER) {
		if ((v & MUSB_POWER_SOFTCONN) && !(prev & MUSB_POWER_SOFTCONN))
			log_ev(EV_SOFTCONN_ON);
		else if (!(v & MUSB_POWER_SOFTCONN) && (prev & MUSB_POWER_SOFTCONN))
			log_ev(EV_SOFTCONN_OFF);
	}
}
static void impl_musb_writew(void *base, unsigned off, u16 v) { memcpy((uint8_t *)base + off, &v, 2); }
static void musb_writel(void *base, unsigned off, u32 v) { memcpy((uint8_t *)base + off, &v, 4); }
static u8 impl_musb_clearb(void *base, unsigned off) {
	u8 v = impl_musb_readb(base, off); impl_musb_writeb(base, off, v); return v;
}
static u16 impl_musb_clearw(void *base, unsigned off) {
	u16 v = impl_musb_readw(base, off); impl_musb_writew(base, off, v); return v;
}

static u8 (*musb_readb)(void *base, unsigned off);
static void (*musb_writeb)(void *base, unsigned off, u8 v);
static u8 (*musb_clearb)(void *base, unsigned off);
static u16 (*musb_readw)(void *base, unsigned off);
static void (*musb_writew)(void *base, unsigned off, u16 v);
static u16 (*musb_clearw)(void *base, unsigned off);

static void set_all_musb_io(void) {
	musb_readb = impl_musb_readb;
	musb_writeb = impl_musb_writeb;
	musb_clearb = impl_musb_clearb;
	musb_readw = impl_musb_readw;
	musb_writew = impl_musb_writew;
	musb_clearw = impl_musb_clearw;
}

#define MUSB_HST_MODE(m) ((m)->is_host = true)
#define MUSB_DEV_MODE(m) ((m)->is_host = false)
static void musb_set_state(struct musb *m, enum usb_otg_state s) { m->state = s; }
static void musb_root_disconnect(struct musb *m) {
	m->port1_status = USB_PORT_STAT_POWER | (USB_PORT_STAT_C_CONNECTION << 16);
	log_ev(EV_ROOT_DISC);
}
static void musb_g_disconnect(struct musb *m) { (void)m; log_ev(EV_G_DISC); }
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
static int phy_power_on(struct phy *p) { (void)p; log_ev(EV_PHY_ON); return 0; }
static void phy_power_off(struct phy *p) { (void)p; log_ev(EV_PHY_OFF); }
static void phy_set_mode(struct phy *p, enum phy_mode mode) {
	(void)p; last_phy_mode = mode; log_ev(EV_PHY_MODE);
}
static void usleep_range(unsigned a, unsigned b) { (void)a; (void)b; log_ev(EV_USLEEP); }
static void udelay(unsigned us) { (void)us; log_ev(EV_UDELAY); }
#define spin_lock_irqsave(l, f) do { (void)(f); (void)(l); log_ev(EV_LOCK); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); (void)(l); } while (0)
#define mutex_lock(l) do { \
	struct mtk_glue *_g = container_of((l), struct mtk_glue, role_lock); \
	assert(_g->role_lock_depth == 0); \
	_g->role_lock_depth++; \
	role_lock_acquires++; \
} while (0)
#define mutex_unlock(l) do { \
	struct mtk_glue *_g = container_of((l), struct mtk_glue, role_lock); \
	assert(_g->role_lock_depth == 1); \
	_g->role_lock_depth--; \
	role_lock_releases++; \
} while (0)
#define dev_err(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define dev_warn(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define dev_info(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define readb_poll_timeout(addr, val, cond, delay_us, timeout_us) ({ \
	log_ev(EV_POLL_SLEEP); \
	if (devctl_bdevice_clear_on_poll) *(uint8_t *)(addr) &= ~MUSB_DEVCTL_BDEVICE; \
	(val) = *(uint8_t *)(addr); \
	(cond) ? 0 : -110; \
})
#define readb_poll_timeout_atomic(addr, val, cond, delay_us, timeout_us) ({ \
	log_ev(EV_POLL_ATOMIC); \
	if (devctl_bdevice_clear_on_poll) *(uint8_t *)(addr) &= ~MUSB_DEVCTL_BDEVICE; \
	(val) = *(uint8_t *)(addr); \
	(cond) ? 0 : -110; \
})
""" + extracted + r"""
int main(void) {
	struct musb_hdrc_config cfg = { .maximum_speed = USB_SPEED_HIGH };
	struct usb_hcd hcd = { .self = { .is_b_host = 1 } };
	struct device dev = { 0 };
	struct phy phy = { 0 };
	struct musb musb;
	struct mtk_glue glue;
	int dummy_gadget = 1;

	/* 0. #112 regression: probe-time state (is_initialized=0, hcd=NULL, gadget=NULL, clearb/clearw=NULL) */
	memset(&musb, 0, sizeof(musb));
	musb.mregs = musb.regs;
	musb.config = &cfg;
	musb_readb = impl_musb_readb;
	musb_writeb = impl_musb_writeb;
	musb_readw = impl_musb_readw;
	musb_writew = impl_musb_writew;
	musb_clearb = NULL;
	musb_clearw = NULL;
	glue = (struct mtk_glue){ .dev = &dev, .musb = &musb, .phy = &phy, .phy_mode = PHY_MODE_USB_OTG, .role = USB_ROLE_NONE };

	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	assert(glue.role == USB_ROLE_NONE && glue.phy_mode == PHY_MODE_USB_OTG);
	assert(ev_cnt == 0);
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == -EAGAIN);
	assert(mtk_otg_switch_apply_role(&glue, USB_ROLE_DEVICE, true) == -EAGAIN);
	assert(ev_cnt == 0);

	/* 0b. NULL musb pointer */
	glue.musb = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	assert(ev_cnt == 0);
	glue.musb = &musb;

	/* 0c. is_initialized=1 with any individual IO function pointer NULL */
	musb.is_initialized = true;
	set_all_musb_io(); musb_clearb = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	set_all_musb_io(); musb_clearw = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	set_all_musb_io(); musb_readb = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	set_all_musb_io(); musb_writeb = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	set_all_musb_io(); musb_readw = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	set_all_musb_io(); musb_writew = NULL;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == -EAGAIN);
	assert(ev_cnt == 0);

	/* 0d. is_initialized=1 with unbound hcd/gadget transitions cleanly without NULL calls */
	set_all_musb_io();
	musb.epmask = 0x00ff;
	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == 0);
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == 0);
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == 0);
	assert(mtk_otg_switch_set(&glue, USB_ROLE_NONE) == 0);
	assert(find_ev(EV_ROOT_DISC) < 0 && find_ev(EV_G_DISC) < 0);

	/* 1. DEVICE (gadget bound + softconnect=1) -> HOST */
	memset(&musb, 0, sizeof(musb));
	musb.mregs = musb.regs;
	musb.config = &cfg;
	musb.hcd = &hcd;
	musb.epmask = 0x00ff;
	musb.is_initialized = true;
	musb.gadget_driver = &dummy_gadget;
	musb.softconnect = 1;
	musb_writeb(musb.mregs, MUSB_POWER, MUSB_POWER_ISOUPDATE | MUSB_POWER_SOFTCONN | MUSB_POWER_HSENAB);
	musb_writeb(musb.mregs, MUSB_DEVCTL, MUSB_DEVCTL_BDEVICE | MUSB_DEVCTL_VBUS | MUSB_DEVCTL_SESSION);
	musb_writeb(musb.mregs, MUSB_INTRUSBE, 0);
	musb_writew(musb.mregs, MUSB_INTRTXE, 0);
	musb_writew(musb.mregs, MUSB_INTRRXE, 0);
	glue = (struct mtk_glue){ .dev = &dev, .musb = &musb, .phy = &phy, .phy_mode = PHY_MODE_USB_DEVICE, .role = USB_ROLE_DEVICE };

	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == 0);
	assert(glue.role == USB_ROLE_HOST && musb.is_host);
	assert(musb.state == OTG_STATE_A_WAIT_VRISE);
	assert(hcd.self.is_b_host == 0);
	assert(musb.port1_status == USB_PORT_STAT_POWER);
	assert(musb.vbuserr_retry == VBUSERR_RETRY_COUNT);
	assert((musb_readb(musb.mregs, MUSB_POWER) & MUSB_POWER_SOFTCONN) == 0);
	assert(musb_readb(musb.mregs, MUSB_INTRUSBE) == 0xf7);
	assert(musb_readw(musb.mregs, MUSB_INTRTXE) == 0x00ff);
	assert(musb_readw(musb.mregs, MUSB_INTRRXE) == 0x00fe);
	assert(musb_readl(musb.mregs, USB_L1INTM) == 0x0f);
	assert(last_phy_mode == PHY_MODE_USB_HOST);
	assert(find_ev(EV_G_DISC) >= 0);
	assert(find_ev(EV_PHY_OFF) >= 0 && find_ev(EV_PHY_OFF) < find_ev(EV_PHY_ON));
	assert(find_ev(EV_PHY_ON) < find_ev(EV_PHY_MODE));
	assert(find_ev(EV_SOFTCONN_OFF) >= 0 && find_ev(EV_SOFTCONN_OFF) < find_ev(EV_PHY_OFF));
	assert(find_ev(EV_SESSION_OFF) >= 0 && find_ev(EV_SESSION_OFF) < find_ev(EV_PHY_OFF));
	assert(find_ev(EV_PHY_MODE) < find_ev(EV_SESSION_ON));
	assert(find_ev(EV_POLL_SLEEP) > find_ev(EV_SESSION_ON));

	/* 2. HOST -> DEVICE (gadget still bound + softconnect=1, VBUS valid) restores ECM/ACM */
	hw_devctl_vbus_bits = MUSB_DEVCTL_VBUS;
	musb_writeb(musb.mregs, MUSB_DEVCTL, MUSB_DEVCTL_SESSION);
	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == 0);
	assert(glue.role == USB_ROLE_DEVICE && !musb.is_host);
	assert(musb.state == OTG_STATE_B_IDLE);
	assert(musb.port1_status == (USB_PORT_STAT_POWER | (USB_PORT_STAT_C_CONNECTION << 16)));
	assert(musb.is_active == 1);
	assert((musb_readb(musb.mregs, MUSB_DEVCTL) & MUSB_DEVCTL_SESSION) == 0);
	assert((musb_readb(musb.mregs, MUSB_POWER) & MUSB_POWER_SOFTCONN) != 0);
	assert(musb_readb(musb.mregs, MUSB_INTRUSBE) == 0xf7);
	assert(find_ev(EV_ROOT_DISC) >= 0);
	assert(find_ev(EV_PHY_OFF) >= 0 && find_ev(EV_PHY_OFF) < find_ev(EV_PHY_ON));
	assert(find_ev(EV_PHY_ON) < find_ev(EV_PHY_MODE));
	assert(find_ev(EV_PHY_MODE) < find_ev(EV_SOFTCONN_ON));

	/* 2b. HOST -> DEVICE with VBUS absent asserts SESSION */
	hw_devctl_vbus_bits = 0;
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == 0);
	assert(mtk_otg_switch_set(&glue, USB_ROLE_DEVICE) == 0);
	assert(musb.is_active == 0);
	assert((musb_readb(musb.mregs, MUSB_DEVCTL) & MUSB_DEVCTL_SESSION) != 0);

	/* 3. HOST -> NONE preserves C_CONNECTION; NONE -> HOST calls phy_power_on BEFORE phy_set_mode */
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == 0);
	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_NONE) == 0);
	assert(glue.role == USB_ROLE_NONE);
	assert(musb.port1_status == (USB_PORT_STAT_POWER | (USB_PORT_STAT_C_CONNECTION << 16)));
	assert(find_ev(EV_ROOT_DISC) >= 0);
	assert(find_ev(EV_PHY_OFF) >= 0);
	assert((musb_readb(musb.mregs, MUSB_POWER) & MUSB_POWER_SOFTCONN) == 0);
	reset_events();
	assert(mtk_otg_switch_set(&glue, USB_ROLE_HOST) == 0);
	assert(find_ev(EV_PHY_ON) >= 0);
	assert(find_ev(EV_PHY_OFF) < 0);
	assert(find_ev(EV_PHY_ON) < find_ev(EV_PHY_MODE));
	assert(find_ev(EV_PHY_MODE) < find_ev(EV_SESSION_ON));

	/* 4. lock_held=true (mode_store path) avoids lock/usleep/sleeping poll and PHY cycle */
	reset_events();
	assert(mtk_otg_switch_apply_role(&glue, USB_ROLE_DEVICE, true) == 0);
	assert(find_ev(EV_LOCK) < 0 && find_ev(EV_USLEEP) < 0 && find_ev(EV_POLL_SLEEP) < 0);
	assert(find_ev(EV_PHY_OFF) < 0 && find_ev(EV_PHY_ON) < 0);
	assert(find_ev(EV_UDELAY) >= 0);
	reset_events();
	assert(mtk_otg_switch_apply_role(&glue, USB_ROLE_HOST, true) == 0);
	assert(find_ev(EV_LOCK) < 0 && find_ev(EV_USLEEP) < 0 && find_ev(EV_POLL_SLEEP) < 0);
	assert(find_ev(EV_PHY_OFF) < 0 && find_ev(EV_PHY_ON) < 0);
	assert(find_ev(EV_POLL_ATOMIC) >= 0);

	/* 5. Invalid role rejected */
	assert(mtk_otg_switch_set(&glue, (enum usb_role)99) == -EINVAL);
	assert(glue.role_lock_depth == 0);
	assert(role_lock_acquires > 0 && role_lock_acquires == role_lock_releases);
	puts("OK");
	return 0;
}
"""
        c_path = self.tmp_path / "test_mtk_otg_role_switch.c"
        bin_path = self.tmp_path / "test_mtk_otg_role_switch"
        c_path.write_text(harness, encoding="utf-8")

        comp = subprocess.run(
            [self.cc, "-O2", "-Wall", "-Wextra", "-Werror", str(c_path), "-o", str(bin_path)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=30,
        )
        self.assertEqual(comp.returncode, 0, f"compile failed:\n{comp.stderr}")

        run = subprocess.run(
            [str(bin_path)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
        )
        self.assertEqual(run.returncode, 0, f"runner failed:\n{run.stderr}")
        self.assertEqual(run.stdout.strip(), "OK")

    def test_probe_role_switch_ordering(self):
        src = MEDIATEK_C.read_text(encoding="utf-8")

        init_fn = _strip_c_comments(
            _extract_c_block(
                src,
                "static int mtk_musb_init(",
                "static u16 mtk_musb_get_toggle(",
            )
        )
        for forbidden in (
            "mtk_otg_switch_init(",
            "usb_role_switch_set_role(",
            "mtk_otg_switch_apply_role(",
            "musb_clearb(",
            "musb_clearw(",
        ):
            self.assertNotIn(forbidden, init_fn)

        exit_fn = _extract_c_block(
            src,
            "static int mtk_musb_exit(",
            "static const struct musb_platform_ops mtk_musb_ops",
        )
        self.assertIn("glue->musb = NULL;", exit_fn)

        sw_exit_fn = _extract_c_block(
            src,
            "static void mtk_otg_switch_exit(",
            "static irqreturn_t generic_interrupt(",
        )
        self.assertIn("glue->role_sw = NULL;", sw_exit_fn)

        probe_fn = _extract_c_block(
            src,
            "static int mtk_musb_probe(",
            "static void mtk_musb_remove(",
        )
        reg_pos = probe_fn.index("platform_device_register_full(&pinfo)")
        sw_init_pos = probe_fn.index("mtk_otg_switch_init(glue)")
        self.assertGreater(sw_init_pos, reg_pos)
        self.assertLess(probe_fn.index("mutex_init(&glue->role_lock)"), reg_pos)
        self.assertLess(
            probe_fn.index("INIT_WORK(&glue->babble_recover_work,"),
            reg_pos,
        )
        self.assertIn("glue->musb && glue->musb->is_initialized", probe_fn)

        self.assertIn("cancel_work_sync(&glue->babble_recover_work);", exit_fn)
        self.assertLess(
            exit_fn.index("cancel_work_sync(&glue->babble_recover_work);"),
            exit_fn.index("mutex_lock(&glue->role_lock);"),
        )
        self.assertLess(
            exit_fn.index("mutex_lock(&glue->role_lock);"),
            exit_fn.index("glue->musb = NULL;"),
        )
        self.assertLess(
            exit_fn.index("glue->musb = NULL;"),
            exit_fn.index("mutex_unlock(&glue->role_lock);"),
        )

        remove_fn = _extract_c_block(
            src,
            "static void mtk_musb_remove(",
            "#ifdef CONFIG_OF",
        )
        self.assertLess(
            remove_fn.index("mtk_otg_switch_exit(glue)"),
            remove_fn.index("platform_device_unregister(glue->musb_pdev)"),
        )

    def test_babble_recover_role_lock_and_rh_autosuspend_lock(self):
        src = MEDIATEK_C.read_text(encoding="utf-8")
        apply_block = _extract_c_block(
            src,
            "static u8 mtk_musb_base_power(",
            "static int mtk_otg_switch_set(",
        )
        work_block = _extract_c_block(
            src,
            "static void mtk_musb_babble_recover_work(",
            "static int mtk_musb_recover(",
        )
        harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define EAGAIN 11
#define EINVAL 22
#define CONFIG_USB_INVENTRA_DMA 1

#define USB_L1INTM 0x00a4
#define MUSB_POWER 0x01
#define MUSB_INTRTX 0x02
#define MUSB_INTRRX 0x04
#define MUSB_INTRTXE 0x06
#define MUSB_INTRRXE 0x08
#define MUSB_INTRUSB 0x0a
#define MUSB_INTRUSBE 0x0b
#define MUSB_DEVCTL 0x60
#define MUSB_HSDMA_INTR 0x200

#define MUSB_POWER_ISOUPDATE 0x80
#define MUSB_POWER_SOFTCONN 0x40
#define MUSB_POWER_HSENAB 0x20
#define MUSB_DEVCTL_BDEVICE 0x80
#define MUSB_DEVCTL_VBUS 0x18
#define MUSB_DEVCTL_SESSION 0x01
#define USB_SPEED_HIGH 3
#define USB_SPEED_UNKNOWN 0
#define USB_PORT_STAT_POWER 0x0100
#define USB_PORT_STAT_C_CONNECTION 0x0001
#define VBUSERR_RETRY_COUNT 3

#define TX_INT_STATUS (1u << 0)
#define RX_INT_STATUS (1u << 1)
#define USBCOM_INT_STATUS (1u << 2)
#define DMA_INT_STATUS (1u << 3)
#define DMA_INTR_STATUS_MSK 0xffu
#define DMA_INTR_UNMASK_SET_MSK (0xffu << 24)

enum usb_role { USB_ROLE_NONE = 0, USB_ROLE_HOST = 1, USB_ROLE_DEVICE = 2 };
enum phy_mode { PHY_MODE_USB_OTG = 0, PHY_MODE_USB_HOST = 1, PHY_MODE_USB_DEVICE = 2 };
enum usb_otg_state { OTG_STATE_B_IDLE = 0, OTG_STATE_A_WAIT_VRISE = 1 };

struct musb_hdrc_config { int maximum_speed; };
struct hcd_self { int is_b_host; };
struct usb_hcd { struct hcd_self self; };
struct device { int dummy; };
struct phy { int dummy; };
struct work_struct { int dummy; };

struct musb {
	uint8_t regs[0x300];
	void *mregs;
	struct musb_hdrc_config *config;
	struct usb_hcd *hcd;
	int lock;
	bool is_host;
	bool is_active;
	bool is_initialized;
	enum usb_otg_state state;
	u16 epmask;
	u16 intrtxe;
	u16 intrrxe;
	int vbuserr_retry;
	u32 port1_status;
	void *gadget_driver;
	u8 softconnect;
};

struct mtk_glue {
	struct device *dev;
	struct musb *musb;
	struct phy *phy;
	enum phy_mode phy_mode;
	enum usb_role role;
	int role_lock;
	int role_lock_depth;
	struct work_struct babble_recover_work;
};

static int phy_pwr_cnt;
static int role_lock_acquires;
static int role_lock_releases;
static int phy_off_cnt;
static int phy_on_cnt;
static int root_disc_cnt;

static u8 impl_readb(void *base, unsigned off) { return ((uint8_t *)base)[off]; }
static u16 impl_readw(void *base, unsigned off) {
	u16 v; memcpy(&v, (uint8_t *)base + off, 2); return v;
}
static u32 musb_readl(void *base, unsigned off) {
	u32 v; memcpy(&v, (uint8_t *)base + off, 4); return v;
}
static void impl_writeb(void *base, unsigned off, u8 v) { ((uint8_t *)base)[off] = v; }
static void impl_writew(void *base, unsigned off, u16 v) { memcpy((uint8_t *)base + off, &v, 2); }
static void musb_writel(void *base, unsigned off, u32 v) { memcpy((uint8_t *)base + off, &v, 4); }
static u8 impl_clearb(void *base, unsigned off) {
	u8 v = impl_readb(base, off); impl_writeb(base, off, v); return v;
}
static u16 impl_clearw(void *base, unsigned off) {
	u16 v = impl_readw(base, off); impl_writew(base, off, v); return v;
}

static u8 (*musb_readb)(void *, unsigned) = impl_readb;
static void (*musb_writeb)(void *, unsigned, u8) = impl_writeb;
static u8 (*musb_clearb)(void *, unsigned) = impl_clearb;
static u16 (*musb_readw)(void *, unsigned) = impl_readw;
static void (*musb_writew)(void *, unsigned, u16) = impl_writew;
static u16 (*musb_clearw)(void *, unsigned) = impl_clearw;

#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define MUSB_HST_MODE(m) ((m)->is_host = true)
#define MUSB_DEV_MODE(m) ((m)->is_host = false)
static void musb_set_state(struct musb *m, enum usb_otg_state s) { m->state = s; }
static void musb_root_disconnect(struct musb *m) { (void)m; root_disc_cnt++; }
static void musb_g_disconnect(struct musb *m) { (void)m; }
static int phy_power_on(struct phy *p) { (void)p; phy_pwr_cnt++; phy_on_cnt++; return 0; }
static void phy_power_off(struct phy *p) { (void)p; phy_pwr_cnt--; phy_off_cnt++; }
static void phy_set_mode(struct phy *p, enum phy_mode mode) { (void)p; (void)mode; }
static void usleep_range(unsigned a, unsigned b) { (void)a; (void)b; }
static void udelay(unsigned us) { (void)us; }
#define spin_lock_irqsave(l, f) do { (void)(l); (void)(f); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(l); (void)(f); } while (0)
#define mutex_lock(l) do { \
	struct mtk_glue *_g = container_of((l), struct mtk_glue, role_lock); \
	assert(_g->role_lock_depth == 0); \
	_g->role_lock_depth++; \
	role_lock_acquires++; \
} while (0)
#define mutex_unlock(l) do { \
	struct mtk_glue *_g = container_of((l), struct mtk_glue, role_lock); \
	assert(_g->role_lock_depth == 1); \
	_g->role_lock_depth--; \
	role_lock_releases++; \
} while (0)
#define dev_err(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define dev_warn(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define dev_info(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define readb_poll_timeout(addr, val, cond, delay_us, timeout_us) ({ \
	*(uint8_t *)(addr) &= ~MUSB_DEVCTL_BDEVICE; (val) = *(uint8_t *)(addr); (cond) ? 0 : -110; \
})
#define readb_poll_timeout_atomic(addr, val, cond, delay_us, timeout_us) ({ \
	*(uint8_t *)(addr) &= ~MUSB_DEVCTL_BDEVICE; (val) = *(uint8_t *)(addr); (cond) ? 0 : -110; \
})
""" + apply_block + "\n" + work_block + r"""
int main(void) {
	struct musb_hdrc_config cfg = { .maximum_speed = USB_SPEED_HIGH };
	struct usb_hcd hcd = { 0 };
	struct device dev = { 0 };
	struct phy phy = { 0 };
	struct musb musb;
	struct mtk_glue glue;

	memset(&musb, 0, sizeof(musb));
	musb.mregs = musb.regs;
	musb.config = &cfg;
	musb.hcd = &hcd;
	musb.epmask = 0x00ff;
	musb.is_initialized = true;
	glue = (struct mtk_glue){ .dev = &dev, .musb = &musb, .phy = &phy, .phy_mode = PHY_MODE_USB_HOST, .role = USB_ROLE_HOST };

	/* 1. HOST babble recovery holds single role_lock across NONE->HOST and balances PHY refcount */
	phy_pwr_cnt = 1;
	mtk_musb_babble_recover_work(&glue.babble_recover_work);
	assert(role_lock_acquires == 1 && role_lock_releases == 1);
	assert(glue.role_lock_depth == 0);
	assert(glue.role == USB_ROLE_HOST);
	assert(root_disc_cnt == 1);
	assert(phy_off_cnt == 1 && phy_on_cnt == 1 && phy_pwr_cnt == 1);

	/* 2. Concurrent role switch to DEVICE before work acquires role_lock is preserved */
	phy_off_cnt = phy_on_cnt = root_disc_cnt = 0;
	glue.role = USB_ROLE_DEVICE;
	mtk_musb_babble_recover_work(&glue.babble_recover_work);
	assert(role_lock_acquires == 2 && role_lock_releases == 2);
	assert(glue.role_lock_depth == 0);
	assert(glue.role == USB_ROLE_DEVICE);
	assert(phy_off_cnt == 0 && phy_on_cnt == 0 && root_disc_cnt == 0);

	/* 3. Teardown clearing glue->musb under role_lock makes recovery a safe no-op */
	glue.role = USB_ROLE_HOST;
	glue.musb = NULL;
	mtk_musb_babble_recover_work(&glue.babble_recover_work);
	assert(role_lock_acquires == 3 && role_lock_releases == 3);
	assert(glue.role_lock_depth == 0);
	assert(phy_off_cnt == 0 && phy_on_cnt == 0 && root_disc_cnt == 0);

	puts("OK");
	return 0;
}
"""
        c_path = self.tmp_path / "test_babble_recover_lock.c"
        bin_path = self.tmp_path / "test_babble_recover_lock"
        c_path.write_text(harness, encoding="utf-8")

        comp = subprocess.run(
            [self.cc, "-O2", "-Wall", "-Wextra", "-Werror", str(c_path), "-o", str(bin_path)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=30,
        )
        self.assertEqual(comp.returncode, 0, f"compile failed:\n{comp.stderr}")

        run = subprocess.run(
            [str(bin_path)],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
        )
        self.assertEqual(run.returncode, 0, f"runner failed:\n{run.stderr}")
        self.assertEqual(run.stdout.strip(), "OK")

        musb_host = (REPO_ROOT / "drivers/usb/musb/musb_host.c").read_text(encoding="utf-8")
        cleanup_fn = _extract_c_block(
            musb_host, "void musb_host_cleanup(", "void musb_host_free("
        )
        self.assertIn("usb_lock_device(rhdev);", cleanup_fn)
        self.assertLess(
            cleanup_fn.index("usb_lock_device(rhdev);"),
            cleanup_fn.index("usb_enable_autosuspend(rhdev);"),
        )
        self.assertLess(
            cleanup_fn.index("usb_enable_autosuspend(rhdev);"),
            cleanup_fn.index("usb_unlock_device(rhdev);"),
        )
        self.assertLess(
            cleanup_fn.index("usb_unlock_device(rhdev);"),
            cleanup_fn.index("usb_remove_hcd(musb->hcd);"),
        )

        setup_fn = _extract_c_block(
            musb_host, "int musb_host_setup(", "void musb_host_resume_root_hub("
        )
        self.assertIn("if (musb->disable_rh_autosuspend && hcd->self.root_hub)", setup_fn)
        self.assertLess(
            setup_fn.index("usb_lock_device(rhdev);"),
            setup_fn.index("usb_disable_autosuspend(rhdev);"),
        )
        self.assertLess(
            setup_fn.index("usb_disable_autosuspend(rhdev);"),
            setup_fn.index("usb_unlock_device(rhdev);"),
        )

    def test_companion_driver_guards(self):
        gadget = MUSB_GADGET_C.read_text(encoding="utf-8")
        self.assertIn("if (is_on && is_host_active(musb))", gadget)

        musb_host = (REPO_ROOT / "drivers/usb/musb/musb_host.c").read_text(encoding="utf-8")
        hc_driver = _extract_c_block(
            musb_host,
            "static const struct hc_driver musb_hc_driver = {",
            "\n};",
        )
        self.assertIn("#ifndef CONFIG_MUSB_PIO_ONLY", hc_driver)
        self.assertIn("| HCD_DMA", hc_driver)
        self.assertNotIn("HCD_USB2 | HCD_DMA | HCD_MEMORY", hc_driver)
        self.assertEqual(
            gadget.count("if (musb->port_mode == MUSB_OTG && is_host_active(musb))"),
            2,
        )

        tcpci = TCPCI_C.read_text(encoding="utf-8")
        disable_fn = _extract_c_block(
            tcpci, "static int mt6375_otg_disable(", "static int mt6375_set_vbus("
        )
        self.assertLess(
            disable_fn.index("MT6375_MSK_OTG_EN, 0"),
            disable_fn.index("mt6375_otg_set_boost(priv, false)"),
        )
        self.assertIn("mt6375_notify_usb_psy(priv);", tcpci)

        bat = BATTERY_C.read_text(encoding="utf-8")
        self.assertIn("if (!b->cv_ready || b->otg_active || b->chg_en <= 0)", bat)
        self.assertIn("mt6375_read_otg_state_locked(b);", bat)
        self.assertIn("mt6375_is_charger_online(vbus_mv, otg_active,", bat)


if __name__ == "__main__":
    unittest.main()
