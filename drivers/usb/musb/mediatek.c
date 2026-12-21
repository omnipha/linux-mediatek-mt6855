// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2019 MediaTek Inc.
 *
 * Author:
 *  Min Guo <min.guo@mediatek.com>
 *  Yonglong Wu <yonglong.wu@mediatek.com>
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/string.h>
#include <linux/usb/role.h>
#include <linux/usb/usb_phy_generic.h>
#include "musb_core.h"
#include "musb_dma.h"

#define USB_L1INTS		0x00a0
#define USB_L1INTM		0x00a4
#define MTK_MUSB_TXFUNCADDR	0x0480

/* MediaTek controller toggle enable and status reg */
#define MUSB_RXTOG		0x80
#define MUSB_RXTOGEN		0x82
#define MUSB_TXTOG		0x84
#define MUSB_TXTOGEN		0x86
#define MTK_TOGGLE_EN		GENMASK(15, 0)

#define TX_INT_STATUS		BIT(0)
#define RX_INT_STATUS		BIT(1)
#define USBCOM_INT_STATUS	BIT(2)
#define DMA_INT_STATUS		BIT(3)

#define DMA_INTR_STATUS_MSK	GENMASK(7, 0)
#define DMA_INTR_UNMASK_SET_MSK	GENMASK(31, 24)

#define MTK_MUSB_CLKS_NUM	3

struct mtk_glue {
	struct device *dev;
	struct musb *musb;
	struct platform_device *musb_pdev;
	struct platform_device *usb_phy;
	struct phy *phy;
	struct usb_phy *xceiv;
	enum phy_mode phy_mode;
	struct clk_bulk_data *clks;
	int num_clks;
	struct clk_bulk_data legacy_clks[MTK_MUSB_CLKS_NUM];
	enum usb_role role;
	enum usb_role default_role;
	struct usb_role_switch *role_sw;
	struct mutex role_lock; /* serializes non-atomic role/PHY transitions */
	struct work_struct babble_recover_work;
};

static int mtk_musb_clks_get(struct mtk_glue *glue)
{
	struct device *dev = glue->dev;

	if (of_device_is_compatible(dev->of_node, "mediatek,mt6855-usb20")) {
		int n = devm_clk_bulk_get_all(dev, &glue->clks);

		if (n < 0)
			return n;
		glue->num_clks = n;
		return 0;
	}

	glue->legacy_clks[0].id = "main";
	glue->legacy_clks[1].id = "mcu";
	glue->legacy_clks[2].id = "univpll";
	glue->clks = glue->legacy_clks;
	glue->num_clks = MTK_MUSB_CLKS_NUM;

	return devm_clk_bulk_get(dev, glue->num_clks, glue->clks);
}

static u8 mtk_musb_base_power(struct musb *musb)
{
	u8 power = MUSB_POWER_ISOUPDATE;

	if (musb->config->maximum_speed == USB_SPEED_HIGH ||
	    musb->config->maximum_speed == USB_SPEED_UNKNOWN)
		power |= MUSB_POWER_HSENAB;

	return power;
}

static void mtk_musb_drain_irqs(struct musb *musb)
{
	musb_clearb(musb->mregs, MUSB_INTRUSB);
	musb_clearw(musb->mregs, MUSB_INTRRX);
	musb_clearw(musb->mregs, MUSB_INTRTX);
}

static void mtk_musb_disarm_irqs(struct musb *musb)
{
	musb_writew(musb->mregs, MUSB_INTRTXE, 0);
	musb_writew(musb->mregs, MUSB_INTRRXE, 0);
	musb_writeb(musb->mregs, MUSB_INTRUSBE, 0);
	mtk_musb_drain_irqs(musb);
}

static void mtk_musb_arm_irqs(struct musb *musb)
{
	mtk_musb_drain_irqs(musb);
	musb->intrtxe = musb->epmask;
	musb_writew(musb->mregs, MUSB_INTRTXE, musb->intrtxe);
	musb->intrrxe = musb->epmask & 0xfffe;
	musb_writew(musb->mregs, MUSB_INTRRXE, musb->intrrxe);
	musb_writeb(musb->mregs, MUSB_INTRUSBE, 0xf7);
#if defined(CONFIG_USB_INVENTRA_DMA)
	musb_writel(musb->mregs, MUSB_HSDMA_INTR,
		    DMA_INTR_STATUS_MSK | DMA_INTR_UNMASK_SET_MSK);
#endif
	musb_writel(musb->mregs, USB_L1INTM, TX_INT_STATUS | RX_INT_STATUS |
		    USBCOM_INT_STATUS | DMA_INT_STATUS);
}

/*
 * Callers passing lock_held=false must hold glue->role_lock so role state and
 * T-PHY power refcounts cannot race across concurrent role switches or babble
 * recovery.  lock_held=true is reserved for the atomic mode_store() path.
 */
static int mtk_otg_switch_apply_role(struct mtk_glue *glue, enum usb_role role,
				     bool lock_held)
{
	struct musb *musb = glue->musb;
	enum usb_role prev_role = glue->role;
	unsigned long flags = 0;
	u8 devctl, power_wr, power_rd;
	bool gadget_bound = false;
	bool cycle_phy;
	u8 softconn = 0;

	if (role == prev_role)
		return 0;

	if (role != USB_ROLE_HOST && role != USB_ROLE_DEVICE &&
	    role != USB_ROLE_NONE) {
		dev_err(glue->dev, "Invalid State\n");
		return -EINVAL;
	}

	/*
	 * musb_core only assigns musb_clearb/musb_clearw after
	 * musb_platform_init() returns and marks is_initialized once
	 * epmask, host, and gadget setup have completed.
	 */
	if (!musb || !musb->is_initialized ||
	    !musb_readb || !musb_writeb || !musb_clearb ||
	    !musb_readw || !musb_writew || !musb_clearw) {
		dev_warn(glue->dev,
			 "deferring role %d: musb controller not initialized\n",
			 role);
		return -EAGAIN;
	}

	cycle_phy = !lock_held && prev_role != USB_ROLE_NONE &&
		    (role == USB_ROLE_HOST || prev_role == USB_ROLE_HOST);

	if (!lock_held)
		spin_lock_irqsave(&musb->lock, flags);

	if (prev_role == USB_ROLE_HOST) {
		if (musb->hcd)
			musb_root_disconnect(musb);
	} else if (prev_role == USB_ROLE_DEVICE && musb->gadget_driver) {
		musb_g_disconnect(musb);
	}

	/*
	 * Quiesce the controller, drop gadget D+ pullup (SOFTCONN), and clear
	 * SESSION before toggling the PHY IDDIG override so MUSB never latches
	 * a stale B-device session when entering host mode.
	 */
	mtk_musb_disarm_irqs(musb);
	musb_writeb(musb->mregs, MUSB_POWER, mtk_musb_base_power(musb));
	musb_writeb(musb->mregs, MUSB_DEVCTL, 0);

	if (role == USB_ROLE_NONE) {
		MUSB_DEV_MODE(musb);
		musb_set_state(musb, OTG_STATE_B_IDLE);
		musb->is_active = 0;
		if (musb->hcd)
			musb->hcd->self.is_b_host = 0;
		glue->phy_mode = PHY_MODE_USB_OTG;
		glue->role = USB_ROLE_NONE;
	}

	if (!lock_held)
		spin_unlock_irqrestore(&musb->lock, flags);

	if (role == USB_ROLE_NONE) {
		if (prev_role != USB_ROLE_NONE)
			phy_power_off(glue->phy);
		phy_set_mode(glue->phy, PHY_MODE_USB_OTG);
		return 0;
	}

	/*
	 * Cycle the T-PHY across DEVICE <-> HOST transitions so U2PHYDTM1
	 * drops VBUSVALID/AVALID and asserts SESSEND before re-running the
	 * MT6855 wake toggle; keep phy_power_on() before phy_set_mode()
	 * because u2_phy_instance_power_on() sets P2C_RG_IDDIG=1.
	 */
	if (cycle_phy) {
		phy_power_off(glue->phy);
		usleep_range(1000, 2000);
	}

	if (prev_role == USB_ROLE_NONE || cycle_phy) {
		int ret = phy_power_on(glue->phy);

		if (ret)
			dev_warn(glue->dev,
				 "phy_power_on failed during role %d->%d: %d\n",
				 prev_role, role, ret);
	}

	phy_set_mode(glue->phy, role == USB_ROLE_HOST ? PHY_MODE_USB_HOST
						      : PHY_MODE_USB_DEVICE);
	if (role == USB_ROLE_HOST || prev_role == USB_ROLE_HOST) {
		if (lock_held)
			udelay(1000);
		else
			usleep_range(1000, 2000);
	}

	if (!lock_held)
		spin_lock_irqsave(&musb->lock, flags);

	power_wr = mtk_musb_base_power(musb);
	if (role == USB_ROLE_HOST) {
		MUSB_HST_MODE(musb);
		musb_set_state(musb, OTG_STATE_A_WAIT_VRISE);
		musb->is_active = 0;
		musb->vbuserr_retry = VBUSERR_RETRY_COUNT;
		musb->port1_status = USB_PORT_STAT_POWER;
		if (musb->hcd)
			musb->hcd->self.is_b_host = 0;

		musb_writeb(musb->mregs, MUSB_POWER, power_wr);
		mtk_musb_arm_irqs(musb);
		musb_writeb(musb->mregs, MUSB_DEVCTL, MUSB_DEVCTL_SESSION);
		glue->phy_mode = PHY_MODE_USB_HOST;
		glue->role = USB_ROLE_HOST;
	} else {
		MUSB_DEV_MODE(musb);
		musb_set_state(musb, OTG_STATE_B_IDLE);
		musb->is_active = 0;
		if (musb->hcd)
			musb->hcd->self.is_b_host = 0;
		glue->phy_mode = PHY_MODE_USB_DEVICE;
		glue->role = USB_ROLE_DEVICE;

		if (musb->gadget_driver) {
			gadget_bound = true;
			softconn = musb->softconnect;
			if (musb->softconnect)
				power_wr |= MUSB_POWER_SOFTCONN;
			musb_writeb(musb->mregs, MUSB_POWER, power_wr);
			mtk_musb_arm_irqs(musb);
			devctl = musb_readb(musb->mregs, MUSB_DEVCTL) &
				 ~MUSB_DEVCTL_SESSION;
			if ((devctl & MUSB_DEVCTL_VBUS) == MUSB_DEVCTL_VBUS)
				musb->is_active = 1;
			else
				devctl |= MUSB_DEVCTL_SESSION;
			musb_writeb(musb->mregs, MUSB_DEVCTL, devctl);
		}
	}

	if (!lock_held)
		spin_unlock_irqrestore(&musb->lock, flags);

	if (role == USB_ROLE_HOST) {
		int err;

		if (lock_held)
			err = readb_poll_timeout_atomic(musb->mregs + MUSB_DEVCTL,
							devctl,
							!(devctl & MUSB_DEVCTL_BDEVICE),
							100, 10000);
		else
			err = readb_poll_timeout(musb->mregs + MUSB_DEVCTL,
						 devctl,
						 !(devctl & MUSB_DEVCTL_BDEVICE),
						 1000, 100000);
		power_rd = musb_readb(musb->mregs, MUSB_POWER);
		dev_info(glue->dev,
			 "role %d->host: devctl=0x%02x power=0x%02x->0x%02x intrusbe=0x%02x intrtxe=0x%04x intrrxe=0x%04x l1intm=0x%08x%s\n",
			 prev_role, devctl, power_wr, power_rd,
			 musb_readb(musb->mregs, MUSB_INTRUSBE),
			 musb_readw(musb->mregs, MUSB_INTRTXE),
			 musb_readw(musb->mregs, MUSB_INTRRXE),
			 musb_readl(musb->mregs, USB_L1INTM),
			 err ? " (BDEVICE timeout)" : "");
	} else if (prev_role == USB_ROLE_HOST) {
		dev_info(glue->dev,
			 "role host->device: gadget=%d softconn=%d devctl=0x%02x power=0x%02x intrusbe=0x%02x\n",
			 gadget_bound, softconn,
			 musb_readb(musb->mregs, MUSB_DEVCTL),
			 musb_readb(musb->mregs, MUSB_POWER),
			 musb_readb(musb->mregs, MUSB_INTRUSBE));
	}

	return 0;
}

static int mtk_otg_switch_set(struct mtk_glue *glue, enum usb_role role)
{
	int ret;

	mutex_lock(&glue->role_lock);
	ret = mtk_otg_switch_apply_role(glue, role, false);
	mutex_unlock(&glue->role_lock);

	return ret;
}

static int musb_usb_role_sx_set(struct usb_role_switch *sw, enum usb_role role)
{
	return mtk_otg_switch_set(usb_role_switch_get_drvdata(sw), role);
}

static enum usb_role musb_usb_role_sx_get(struct usb_role_switch *sw)
{
	struct mtk_glue *glue = usb_role_switch_get_drvdata(sw);

	return glue->role;
}

static int mtk_otg_switch_init(struct mtk_glue *glue)
{
	struct usb_role_switch_desc role_sx_desc = { 0 };

	role_sx_desc.set = musb_usb_role_sx_set;
	role_sx_desc.get = musb_usb_role_sx_get;
	role_sx_desc.allow_userspace_control = true;
	role_sx_desc.fwnode = dev_fwnode(glue->dev);
	role_sx_desc.driver_data = glue;
	glue->role_sw = usb_role_switch_register(glue->dev, &role_sx_desc);

	return PTR_ERR_OR_ZERO(glue->role_sw);
}

static void mtk_otg_switch_exit(struct mtk_glue *glue)
{
	usb_role_switch_unregister(glue->role_sw);
	glue->role_sw = NULL;
}

/*
 * Babble recovery runs with musb->lock held and interrupts disabled.  The
 * MT6855 T-PHY has to be power cycled to restore IDDIG/VBUS detection, which
 * can sleep, so rebuild the host role in process context instead.
 */
static void mtk_musb_babble_recover_work(struct work_struct *work)
{
	struct mtk_glue *glue = container_of(work, struct mtk_glue,
					     babble_recover_work);
	struct musb *musb;
	int ret;

	mutex_lock(&glue->role_lock);
	musb = glue->musb;
	if (!musb || !musb->is_initialized || glue->role != USB_ROLE_HOST)
		goto out_unlock;

	dev_warn(glue->dev, "babble: rebuilding USB host role and PHY\n");

	/*
	 * Going through NONE performs the root disconnect and balances the PHY
	 * power cycle.  It also avoids the host->host no-op in apply_role().
	 */
	ret = mtk_otg_switch_apply_role(glue, USB_ROLE_NONE, false);
	if (ret) {
		dev_err(glue->dev, "babble: failed to quiesce host role: %d\n",
			ret);
		goto out_unlock;
	}

	ret = mtk_otg_switch_apply_role(glue, USB_ROLE_HOST, false);
	if (ret)
		dev_err(glue->dev, "babble: failed to restore host role: %d\n",
			ret);

out_unlock:
	mutex_unlock(&glue->role_lock);
}

static int mtk_musb_recover(struct musb *musb)
{
	struct mtk_glue *glue = dev_get_drvdata(musb->controller->parent);

	if (!of_device_is_compatible(glue->dev->of_node,
				     "mediatek,mt6855-usb20"))
		return 0;

	dev_warn(musb->controller,
		 "babble: devctl=0x%02x power=0x%02x state=%s role=%d\n",
		 musb_readb(musb->mregs, MUSB_DEVCTL),
		 musb_readb(musb->mregs, MUSB_POWER),
		 musb_otg_state_string(musb), glue->role);

	/* Do not process endpoint IRQs captured before the controller reset. */
	musb->int_tx = 0;
	musb->int_rx = 0;
	musb->is_active = 0;
	schedule_work(&glue->babble_recover_work);

	/* Generic recovery (root disconnect + ep reconfig) runs after this. */
	return 0;
}

static irqreturn_t generic_interrupt(int irq, void *__hci)
{
	unsigned long flags;
	irqreturn_t retval = IRQ_NONE;
	struct musb *musb = __hci;

	spin_lock_irqsave(&musb->lock, flags);
	musb->int_usb = musb_clearb(musb->mregs, MUSB_INTRUSB);
	musb->int_rx = musb_clearw(musb->mregs, MUSB_INTRRX);
	musb->int_tx = musb_clearw(musb->mregs, MUSB_INTRTX);

	if ((musb->int_usb & MUSB_INTR_RESET) && !is_host_active(musb)) {
		/* ep0 FADDR must be 0 when (re)entering peripheral mode */
		musb_ep_select(musb->mregs, 0);
		musb_writeb(musb->mregs, MUSB_FADDR, 0);
	}

	if (musb->int_usb || musb->int_tx || musb->int_rx)
		retval = musb_interrupt(musb);

	spin_unlock_irqrestore(&musb->lock, flags);

	return retval;
}

static irqreturn_t mtk_musb_interrupt(int irq, void *dev_id)
{
	irqreturn_t retval = IRQ_NONE;
	struct musb *musb = (struct musb *)dev_id;
	u32 l1_ints;

	l1_ints = musb_readl(musb->mregs, USB_L1INTS) &
			musb_readl(musb->mregs, USB_L1INTM);

	if (l1_ints & (TX_INT_STATUS | RX_INT_STATUS | USBCOM_INT_STATUS))
		retval = generic_interrupt(irq, musb);

#if defined(CONFIG_USB_INVENTRA_DMA)
	if (l1_ints & DMA_INT_STATUS)
		retval = dma_controller_irq(irq, musb->dma_controller);
#endif
	return retval;
}

static u32 mtk_musb_busctl_offset(u8 epnum, u16 offset)
{
	return MTK_MUSB_TXFUNCADDR + offset + 8 * epnum;
}

static u8 mtk_musb_clearb(void __iomem *addr, unsigned int offset)
{
	u8 data;

	/* W1C */
	data = musb_readb(addr, offset);
	musb_writeb(addr, offset, data);
	return data;
}

static u16 mtk_musb_clearw(void __iomem *addr, unsigned int offset)
{
	u16 data;

	/* W1C */
	data = musb_readw(addr, offset);
	musb_writew(addr, offset, data);
	return data;
}

static int mtk_musb_set_mode(struct musb *musb, u8 mode)
{
	struct device *dev = musb->controller;
	struct mtk_glue *glue = dev_get_drvdata(dev->parent);
	enum phy_mode new_mode;
	enum usb_role new_role;

	switch (mode) {
	case MUSB_HOST:
		new_mode = PHY_MODE_USB_HOST;
		new_role = USB_ROLE_HOST;
		break;
	case MUSB_PERIPHERAL:
		new_mode = PHY_MODE_USB_DEVICE;
		new_role = USB_ROLE_DEVICE;
		break;
	case MUSB_OTG:
		new_mode = PHY_MODE_USB_OTG;
		new_role = USB_ROLE_NONE;
		break;
	default:
		dev_err(glue->dev, "Invalid mode request\n");
		return -EINVAL;
	}

	if (glue->phy_mode == new_mode)
		return 0;

	if (musb->port_mode != MUSB_OTG) {
		dev_err(glue->dev, "Does not support changing modes\n");
		return -EINVAL;
	}

	/*
	 * musb_core requests MUSB_OTG once right after platform init. Do not
	 * let that request undo role-switch-default-mode; a later explicit
	 * OTG request still goes through.
	 */
	if (mode == MUSB_OTG && glue->default_role != USB_ROLE_NONE) {
		glue->default_role = USB_ROLE_NONE;
		return 0;
	}

	mtk_otg_switch_apply_role(glue, new_role, true);
	return 0;
}

static int mtk_musb_init(struct musb *musb)
{
	struct device *dev = musb->controller;
	struct mtk_glue *glue = dev_get_drvdata(dev->parent);
	int ret;

	glue->musb = musb;
	musb->phy = glue->phy;
	musb->xceiv = glue->xceiv;
	musb->is_host = false;
	musb->isr = mtk_musb_interrupt;

	/* Keep connect events alive on MT6855 while the virtual HCD exists. */
	musb->disable_rh_autosuspend =
		of_device_is_compatible(glue->dev->of_node,
					"mediatek,mt6855-usb20");

	/* Set TX/RX toggle enable */
	musb_writew(musb->mregs, MUSB_TXTOGEN, MTK_TOGGLE_EN);
	musb_writew(musb->mregs, MUSB_RXTOGEN, MTK_TOGGLE_EN);

	ret = phy_init(glue->phy);
	if (ret)
		return ret;

	ret = phy_power_on(glue->phy);
	if (ret)
		goto err_phy_power_on;

	/*
	 * Honour role-switch-default-mode so dr_mode = "otg" boots into
	 * device mode cleanly (preserving CDC-ECM/CDC-ACM gadget SSH) until
	 * the Type-C port controller or userspace switches to host mode.
	 * Registering the role switch and running mtk_otg_switch_apply_role()
	 * wait until musb_init_controller() finishes setting musb_clearb/w,
	 * epmask, host, and gadget state.
	 */
	if (musb->port_mode == MUSB_OTG &&
	    glue->default_role == USB_ROLE_DEVICE) {
		glue->role = USB_ROLE_DEVICE;
		glue->phy_mode = PHY_MODE_USB_DEVICE;
	}
	phy_set_mode(glue->phy, glue->phy_mode);

#if defined(CONFIG_USB_INVENTRA_DMA)
	musb_writel(musb->mregs, MUSB_HSDMA_INTR,
		    DMA_INTR_STATUS_MSK | DMA_INTR_UNMASK_SET_MSK);
#endif
	musb_writel(musb->mregs, USB_L1INTM, TX_INT_STATUS | RX_INT_STATUS |
		    USBCOM_INT_STATUS | DMA_INT_STATUS);
	return 0;

err_phy_power_on:
	phy_exit(glue->phy);
	return ret;
}

static u16 mtk_musb_get_toggle(struct musb_qh *qh, int is_out)
{
	struct musb *musb = qh->hw_ep->musb;
	u8 epnum = qh->hw_ep->epnum;
	u16 toggle;

	toggle = musb_readw(musb->mregs, is_out ? MUSB_TXTOG : MUSB_RXTOG);
	return toggle & (1 << epnum);
}

static u16 mtk_musb_set_toggle(struct musb_qh *qh, int is_out, struct urb *urb)
{
	struct musb *musb = qh->hw_ep->musb;
	u8 epnum = qh->hw_ep->epnum;
	u16 value, toggle;

	toggle = usb_gettoggle(urb->dev, qh->epnum, is_out);

	if (is_out) {
		value = musb_readw(musb->mregs, MUSB_TXTOG);
		value |= toggle << epnum;
		musb_writew(musb->mregs, MUSB_TXTOG, value);
	} else {
		value = musb_readw(musb->mregs, MUSB_RXTOG);
		value |= toggle << epnum;
		musb_writew(musb->mregs, MUSB_RXTOG, value);
	}

	return 0;
}

static int mtk_musb_exit(struct musb *musb)
{
	struct device *dev = musb->controller;
	struct mtk_glue *glue = dev_get_drvdata(dev->parent);

	/* musb->lock and glue->role_lock are not held here, so waiting is safe. */
	cancel_work_sync(&glue->babble_recover_work);
	mtk_otg_switch_exit(glue);
	mutex_lock(&glue->role_lock);
	glue->musb = NULL;
	mutex_unlock(&glue->role_lock);
	phy_power_off(glue->phy);
	phy_exit(glue->phy);
	clk_bulk_disable_unprepare(glue->num_clks, glue->clks);

	pm_runtime_put_sync(dev);
	pm_runtime_disable(dev);
	return 0;
}

static const struct musb_platform_ops mtk_musb_ops = {
	.quirks = MUSB_DMA_INVENTRA,
	.init = mtk_musb_init,
	.get_toggle = mtk_musb_get_toggle,
	.set_toggle = mtk_musb_set_toggle,
	.exit = mtk_musb_exit,
#ifdef CONFIG_USB_INVENTRA_DMA
	.dma_init = musbhs_dma_controller_create_noirq,
	.dma_exit = musbhs_dma_controller_destroy,
#endif
	.clearb = mtk_musb_clearb,
	.clearw = mtk_musb_clearw,
	.busctl_offset = mtk_musb_busctl_offset,
	.set_mode = mtk_musb_set_mode,
	.recover = mtk_musb_recover,
};

#define MTK_MUSB_MAX_EP_NUM	8
#define MTK_MUSB_RAM_BITS	11

static const struct musb_fifo_cfg mtk_musb_mode_cfg[] = {
	{ .hw_ep_num = 1, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 1, .style = FIFO_RX, .maxpacket = 512, },
	{ .hw_ep_num = 2, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 2, .style = FIFO_RX, .maxpacket = 512, },
	{ .hw_ep_num = 3, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 3, .style = FIFO_RX, .maxpacket = 512, },
	{ .hw_ep_num = 4, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 4, .style = FIFO_RX, .maxpacket = 512, },
	{ .hw_ep_num = 5, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 5, .style = FIFO_RX, .maxpacket = 512, },
	{ .hw_ep_num = 6, .style = FIFO_TX, .maxpacket = 1024, },
	{ .hw_ep_num = 6, .style = FIFO_RX, .maxpacket = 1024, },
	{ .hw_ep_num = 7, .style = FIFO_TX, .maxpacket = 512, },
	{ .hw_ep_num = 7, .style = FIFO_RX, .maxpacket = 64, },
};

static const struct musb_hdrc_config mtk_musb_hdrc_config = {
	.fifo_cfg = mtk_musb_mode_cfg,
	.fifo_cfg_size = ARRAY_SIZE(mtk_musb_mode_cfg),
	.multipoint = true,
	.dyn_fifo = true,
	.num_eps = MTK_MUSB_MAX_EP_NUM,
	.ram_bits = MTK_MUSB_RAM_BITS,
};

static const struct platform_device_info mtk_dev_info = {
	.name = "musb-hdrc",
	.id = PLATFORM_DEVID_AUTO,
	.dma_mask = DMA_BIT_MASK(32),
};

static void mtk_musb_parse_default_mode(struct mtk_glue *glue,
					struct device_node *np)
{
	const char *mode;
	int ret;

	glue->default_role = USB_ROLE_NONE;

	ret = of_property_read_string(np, "role-switch-default-mode", &mode);
	if (ret) {
		if (of_device_is_compatible(np, "mediatek,mt6855-usb20"))
			glue->default_role = USB_ROLE_DEVICE;
		return;
	}

	if (!strcmp(mode, "peripheral"))
		glue->default_role = USB_ROLE_DEVICE;
	else
		dev_warn(glue->dev,
			 "role-switch-default-mode '%s' not supported, keeping OTG\n",
			 mode);
}

static int mtk_musb_probe(struct platform_device *pdev)
{
	struct musb_hdrc_platform_data *pdata;
	struct mtk_glue *glue;
	struct platform_device_info pinfo;
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	int ret;

	glue = devm_kzalloc(dev, sizeof(*glue), GFP_KERNEL);
	if (!glue)
		return -ENOMEM;

	glue->dev = dev;
	mutex_init(&glue->role_lock);
	INIT_WORK(&glue->babble_recover_work, mtk_musb_babble_recover_work);
	pdata = devm_kzalloc(dev, sizeof(*pdata), GFP_KERNEL);
	if (!pdata)
		return -ENOMEM;

	ret = of_platform_populate(np, NULL, NULL, dev);
	if (ret)
		return dev_err_probe(dev, ret,
				"failed to create child devices at %p\n", np);

	ret = mtk_musb_clks_get(glue);
	if (ret)
		return ret;

	pdata->config = &mtk_musb_hdrc_config;
	pdata->platform_ops = &mtk_musb_ops;
	pdata->mode = usb_get_dr_mode(dev);

	if (IS_ENABLED(CONFIG_USB_MUSB_HOST))
		pdata->mode = USB_DR_MODE_HOST;
	else if (IS_ENABLED(CONFIG_USB_MUSB_GADGET))
		pdata->mode = USB_DR_MODE_PERIPHERAL;

	switch (pdata->mode) {
	case USB_DR_MODE_HOST:
		glue->phy_mode = PHY_MODE_USB_HOST;
		glue->role = USB_ROLE_HOST;
		break;
	case USB_DR_MODE_PERIPHERAL:
		glue->phy_mode = PHY_MODE_USB_DEVICE;
		glue->role = USB_ROLE_DEVICE;
		break;
	case USB_DR_MODE_OTG:
		glue->phy_mode = PHY_MODE_USB_OTG;
		glue->role = USB_ROLE_NONE;
		mtk_musb_parse_default_mode(glue, np);
		break;
	default:
		return dev_err_probe(&pdev->dev, -EINVAL,
				"Error 'dr_mode' property\n");
	}

	glue->phy = devm_of_phy_get_by_index(dev, np, 0);
	if (IS_ERR(glue->phy))
		return dev_err_probe(dev, PTR_ERR(glue->phy),
				"fail to getting phy\n");

	glue->usb_phy = usb_phy_generic_register();
	if (IS_ERR(glue->usb_phy))
		return dev_err_probe(dev, PTR_ERR(glue->usb_phy),
				"fail to registering usb-phy\n");

	glue->xceiv = devm_usb_get_phy(dev, USB_PHY_TYPE_USB2);
	if (IS_ERR(glue->xceiv)) {
		ret = PTR_ERR(glue->xceiv);
		dev_err(dev, "fail to getting usb-phy %d\n", ret);
		goto err_unregister_usb_phy;
	}

	platform_set_drvdata(pdev, glue);
	pm_runtime_enable(dev);
	pm_runtime_get_sync(dev);

	ret = clk_bulk_prepare_enable(glue->num_clks, glue->clks);
	if (ret)
		goto err_enable_clk;

	pinfo = mtk_dev_info;
	pinfo.parent = dev;
	if (of_device_is_compatible(np, "mediatek,mt6855-usb20")) {
		struct resource musb_res[2];
		struct resource *mem_res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
		struct resource *irq_res = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
		unsigned int nres = 0;

		if (mem_res)
			musb_res[nres++] = *mem_res;
		if (irq_res)
			musb_res[nres++] = *irq_res;
		pinfo.res = musb_res;
		pinfo.num_res = nres;
		pinfo.data = pdata;
		pinfo.size_data = sizeof(*pdata);
		pinfo.fwnode = of_fwnode_handle(np);
		pinfo.of_node_reused = true;
		glue->musb_pdev = platform_device_register_full(&pinfo);
	} else {
		pinfo.res = pdev->resource;
		pinfo.num_res = pdev->num_resources;
		pinfo.data = pdata;
		pinfo.size_data = sizeof(*pdata);
		pinfo.fwnode = of_fwnode_handle(np);
		pinfo.of_node_reused = true;
		glue->musb_pdev = platform_device_register_full(&pinfo);
	}
	if (IS_ERR(glue->musb_pdev)) {
		ret = PTR_ERR(glue->musb_pdev);
		dev_err(dev, "failed to register musb device: %d\n", ret);
		goto err_device_register;
	}

	if (pdata->mode == USB_DR_MODE_OTG) {
		if (glue->musb && glue->musb->is_initialized) {
			ret = mtk_otg_switch_init(glue);
			if (ret)
				goto err_otg_switch_init;
		} else {
			dev_warn(dev,
				 "musb not initialized yet; skipping role switch registration\n");
		}
	}

	return 0;

err_otg_switch_init:
	platform_device_unregister(glue->musb_pdev);
	goto err_unregister_usb_phy;
err_device_register:
	clk_bulk_disable_unprepare(glue->num_clks, glue->clks);
err_enable_clk:
	pm_runtime_put_sync(dev);
	pm_runtime_disable(dev);
err_unregister_usb_phy:
	usb_phy_generic_unregister(glue->usb_phy);
	return ret;
}

static void mtk_musb_remove(struct platform_device *pdev)
{
	struct mtk_glue *glue = platform_get_drvdata(pdev);
	struct platform_device *usb_phy = glue->usb_phy;

	mtk_otg_switch_exit(glue);
	platform_device_unregister(glue->musb_pdev);
	usb_phy_generic_unregister(usb_phy);
}

#ifdef CONFIG_OF
static const struct of_device_id mtk_musb_match[] = {
	{.compatible = "mediatek,mtk-musb",},
	{.compatible = "mediatek,mt6855-usb20",},
	{},
};
MODULE_DEVICE_TABLE(of, mtk_musb_match);
#endif

static struct platform_driver mtk_musb_driver = {
	.probe = mtk_musb_probe,
	.remove = mtk_musb_remove,
	.driver = {
		   .name = "musb-mtk",
		   .of_match_table = of_match_ptr(mtk_musb_match),
	},
};

module_platform_driver(mtk_musb_driver);

MODULE_DESCRIPTION("MediaTek MUSB Glue Layer");
MODULE_AUTHOR("Min Guo <min.guo@mediatek.com>");
MODULE_LICENSE("GPL v2");
