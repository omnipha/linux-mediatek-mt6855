// SPDX-License-Identifier: GPL-2.0
/*
 * hci_mtk_stp.c -- MediaTek MT6631 CONNAC 1.x Bluetooth HCI-over-STP driver
 *
 * Bridges Linux BlueZ (struct hci_dev) to the MT6855/MT6631 CONNAC 1.x
 * on-SoC BTIF + WMT/STP multiplexer exported by wmt_drv (BT_TASK_INDX = 0,
 * WMTDRV_TYPE_BT = 0). Power rails, ROM patch loading
 * (soc2_2_ram_bt_1b_1_hdr.bin into CONNSYS EMI), and RF calibration remain
 * owned by wmt_drv.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/skbuff.h>
#include <linux/workqueue.h>

#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>
#include <net/bluetooth/hci_h4.h>

/* Exported WMT/STP ABI constants (wmt_exp.h / stp_exp.h) */
#define WMTDRV_TYPE_BT		0
#define WMTMSG_TYPE_RESET	2
#define WMTRSTMSG_RESET_START	0x0
#define WMTRSTMSG_RESET_END	0x1
#define BT_TASK_INDX		0

#define MTK_BT_MANUFACTURER	70	/* MediaTek Inc. (0x0046) */
#define MTK_HCI_OP_SET_BDADDR	0xfc1a
#define MTK_STP_TX_RETRIES	10
#define MTK_STP_RX_BUF_SIZE	2048

typedef void (*mtk_wmt_msg_cb_t)(int src, int dst, int msg_type,
				 void *buf, unsigned int sz);
typedef void (*mtk_stp_event_cb_t)(void);

extern int mtk_wcn_wmt_func_on(int type);
extern int mtk_wcn_wmt_func_off(int type);
extern int mtk_wcn_wmt_msgcb_reg(int type, mtk_wmt_msg_cb_t cb);
extern int mtk_wcn_wmt_msgcb_unreg(int type);
extern int mtk_wcn_stp_is_ready(void);
extern int mtk_wcn_stp_send_data(const unsigned char *buf,
				 unsigned int len, unsigned char type);
extern int mtk_wcn_stp_receive_data(unsigned char *buf,
				    unsigned int len, unsigned char type);
extern int mtk_wcn_stp_is_rxqueue_empty(unsigned char type);
extern int mtk_wcn_stp_register_event_cb(int type, mtk_stp_event_cb_t cb);

struct hci_mtk_stp_dev {
	struct device *dev;
	struct hci_dev *hdev;
	struct mutex state_lock;
	struct work_struct rx_work;
	struct sk_buff *rx_skb;
	u8 rx_alignment;
	u8 rx_padding;
	u8 rx_buf[MTK_STP_RX_BUF_SIZE];
	bool bt_powered;
	atomic_t resetting;
};

/*
 * wmt_drv exposes a single global BT_TASK_INDX STP channel and stateless
 * event/WMT callbacks without a private-data pointer.
 */
static struct hci_mtk_stp_dev *g_stp_bt;

static const struct h4_recv_pkt hci_mtk_stp_recv_pkts[] = {
	{ H4_RECV_ACL,   .recv = hci_recv_frame },
	{ H4_RECV_SCO,   .recv = hci_recv_frame },
	{ H4_RECV_EVENT, .recv = hci_recv_frame },
	{ H4_RECV_ISO,   .recv = hci_recv_frame },
};

static void hci_mtk_stp_rx_event_cb(void)
{
	struct hci_mtk_stp_dev *bdev = READ_ONCE(g_stp_bt);

	if (bdev && !atomic_read(&bdev->resetting))
		schedule_work(&bdev->rx_work);
}

static void hci_mtk_stp_rx_work(struct work_struct *work)
{
	struct hci_mtk_stp_dev *bdev =
		container_of(work, struct hci_mtk_stp_dev, rx_work);
	struct hci_dev *hdev = bdev->hdev;
	int len;

	while (!atomic_read(&bdev->resetting) &&
	       !mtk_wcn_stp_is_rxqueue_empty(BT_TASK_INDX)) {
		len = mtk_wcn_stp_receive_data(bdev->rx_buf,
					       sizeof(bdev->rx_buf),
					       BT_TASK_INDX);
		if (len <= 0)
			break;

		hdev->stat.byte_rx += len;
		bdev->rx_skb = h4_recv_skb(hdev, &bdev->rx_alignment,
					   &bdev->rx_padding, bdev->rx_skb,
					   bdev->rx_buf, len,
					   hci_mtk_stp_recv_pkts,
					   ARRAY_SIZE(hci_mtk_stp_recv_pkts));
		if (IS_ERR(bdev->rx_skb)) {
			int err = PTR_ERR(bdev->rx_skb);

			bt_dev_err(hdev, "H4 frame reassembly failed (%d)",
				   err);
			hdev->stat.err_rx++;
			bdev->rx_skb = NULL;
		}
	}
}

static void hci_mtk_stp_wmt_msg_cb(int src, int dst, int msg_type,
				   void *buf, unsigned int sz)
{
	struct hci_mtk_stp_dev *bdev = READ_ONCE(g_stp_bt);
	unsigned int rst_msg;

	if (!bdev || msg_type != WMTMSG_TYPE_RESET || !buf ||
	    sz < sizeof(unsigned int))
		return;

	rst_msg = *(const unsigned int *)buf;
	if (rst_msg == WMTRSTMSG_RESET_START) {
		atomic_set(&bdev->resetting, 1);
		dev_warn(bdev->dev, "CONNSYS whole-chip reset start\n");
	} else if (rst_msg == WMTRSTMSG_RESET_END) {
		atomic_set(&bdev->resetting, 0);
		dev_info(bdev->dev, "CONNSYS whole-chip reset end\n");
	}
}

static int hci_mtk_stp_open(struct hci_dev *hdev)
{
	struct hci_mtk_stp_dev *bdev = hci_get_drvdata(hdev);
	int ret;

	mutex_lock(&bdev->state_lock);
	if (bdev->bt_powered) {
		mutex_unlock(&bdev->state_lock);
		return 0;
	}

	mtk_wcn_stp_register_event_cb(BT_TASK_INDX, hci_mtk_stp_rx_event_cb);

	ret = mtk_wcn_wmt_func_on(WMTDRV_TYPE_BT);
	if (!ret) {
		mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
		mutex_unlock(&bdev->state_lock);
		bt_dev_err(hdev, "mtk_wcn_wmt_func_on(BT) failed");
		return -EIO;
	}

	if (!mtk_wcn_stp_is_ready()) {
		mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
		mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT);
		mutex_unlock(&bdev->state_lock);
		bt_dev_err(hdev, "STP transport not ready after BT func_on");
		return -EIO;
	}

	bdev->bt_powered = true;
	mutex_unlock(&bdev->state_lock);

	schedule_work(&bdev->rx_work);
	bt_dev_info(hdev, "MT6631 CONNSYS BT powered on via WMT/STP");
	return 0;
}

static int hci_mtk_stp_close(struct hci_dev *hdev)
{
	struct hci_mtk_stp_dev *bdev = hci_get_drvdata(hdev);

	mutex_lock(&bdev->state_lock);
	mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
	cancel_work_sync(&bdev->rx_work);

	kfree_skb(bdev->rx_skb);
	bdev->rx_skb = NULL;
	bdev->rx_alignment = 0;
	bdev->rx_padding = 0;

	if (bdev->bt_powered) {
		if (!mtk_wcn_wmt_func_off(WMTDRV_TYPE_BT))
			bt_dev_warn(hdev, "mtk_wcn_wmt_func_off(BT) failed");
		bdev->bt_powered = false;
	}
	mutex_unlock(&bdev->state_lock);

	return 0;
}

static int hci_mtk_stp_flush(struct hci_dev *hdev)
{
	return 0;
}

static int hci_mtk_stp_send(struct hci_dev *hdev, struct sk_buff *skb)
{
	struct hci_mtk_stp_dev *bdev = hci_get_drvdata(hdev);
	u8 pkt_type = hci_skb_pkt_type(skb);
	int err, sent = 0, retry;

	if (!bdev->bt_powered || atomic_read(&bdev->resetting) ||
	    !mtk_wcn_stp_is_ready()) {
		hdev->stat.err_tx++;
		return -EIO;
	}

	switch (pkt_type) {
	case HCI_COMMAND_PKT:
		hdev->stat.cmd_tx++;
		break;
	case HCI_ACLDATA_PKT:
		hdev->stat.acl_tx++;
		break;
	case HCI_SCODATA_PKT:
		hdev->stat.sco_tx++;
		break;
	case HCI_ISODATA_PKT:
		break;
	default:
		return -EILSEQ;
	}

	err = skb_cow_head(skb, 1);
	if (err)
		return err;

	*(u8 *)skb_push(skb, 1) = pkt_type;

	for (retry = 0; retry < MTK_STP_TX_RETRIES; retry++) {
		sent = mtk_wcn_stp_send_data(skb->data, skb->len,
					     BT_TASK_INDX);
		if (sent == (int)skb->len)
			break;
		if (sent < 0)
			break;
		usleep_range(1000, 2000);
	}

	if (sent != (int)skb->len) {
		hdev->stat.err_tx++;
		bt_dev_err(hdev, "STP TX failed (sent %d / %u)",
			   sent, skb->len);
		return -EIO;
	}

	hdev->stat.byte_tx += skb->len;
	kfree_skb(skb);
	return 0;
}

static int hci_mtk_stp_set_bdaddr(struct hci_dev *hdev,
				  const bdaddr_t *bdaddr)
{
	struct sk_buff *skb;
	int err;

	skb = __hci_cmd_sync(hdev, MTK_HCI_OP_SET_BDADDR, 6, bdaddr,
			     HCI_INIT_TIMEOUT);
	if (IS_ERR(skb)) {
		err = PTR_ERR(skb);
		bt_dev_err(hdev, "setting MediaTek BD_ADDR failed (%d)", err);
		return err;
	}
	kfree_skb(skb);
	return 0;
}

static int hci_mtk_stp_probe(struct platform_device *pdev)
{
	struct hci_mtk_stp_dev *bdev;
	struct hci_dev *hdev;
	int err;

	if (READ_ONCE(g_stp_bt))
		return -EBUSY;

	bdev = devm_kzalloc(&pdev->dev, sizeof(*bdev), GFP_KERNEL);
	if (!bdev)
		return -ENOMEM;

	bdev->dev = &pdev->dev;
	mutex_init(&bdev->state_lock);
	INIT_WORK(&bdev->rx_work, hci_mtk_stp_rx_work);
	atomic_set(&bdev->resetting, 0);

	hdev = hci_alloc_dev();
	if (!hdev)
		return -ENOMEM;

	bdev->hdev = hdev;
	hci_set_drvdata(hdev, bdev);
	SET_HCIDEV_DEV(hdev, &pdev->dev);

	hdev->bus = HCI_SMD;
	hdev->manufacturer = MTK_BT_MANUFACTURER;
	hdev->open = hci_mtk_stp_open;
	hdev->close = hci_mtk_stp_close;
	hdev->flush = hci_mtk_stp_flush;
	hdev->send = hci_mtk_stp_send;
	hdev->set_bdaddr = hci_mtk_stp_set_bdaddr;
	hci_set_quirk(hdev, HCI_QUIRK_NON_PERSISTENT_SETUP);
	/*
	 * MT6631 reports Extended LMP Features Page 2 (LMP_SYNC_TRAIN) but
	 * rejects HCI_OP_READ_SYNC_TRAIN_PARAMS (0x0c77) with Unknown Command.
	 */
	hci_set_quirk(hdev, HCI_QUIRK_BROKEN_LOCAL_EXT_FEATURES_PAGE_2);

	WRITE_ONCE(g_stp_bt, bdev);
	mtk_wcn_wmt_msgcb_reg(WMTDRV_TYPE_BT, hci_mtk_stp_wmt_msg_cb);

	err = hci_register_dev(hdev);
	if (err < 0) {
		mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_BT);
		WRITE_ONCE(g_stp_bt, NULL);
		hci_free_dev(hdev);
		return err;
	}

	platform_set_drvdata(pdev, bdev);
	dev_info(&pdev->dev, "registered %s over MT6631 WMT/STP\n",
		 hdev->name);
	return 0;
}

static void hci_mtk_stp_remove(struct platform_device *pdev)
{
	struct hci_mtk_stp_dev *bdev = platform_get_drvdata(pdev);

	hci_unregister_dev(bdev->hdev);
	mtk_wcn_wmt_msgcb_unreg(WMTDRV_TYPE_BT);
	mtk_wcn_stp_register_event_cb(BT_TASK_INDX, NULL);
	WRITE_ONCE(g_stp_bt, NULL);
	cancel_work_sync(&bdev->rx_work);
	kfree_skb(bdev->rx_skb);
	hci_free_dev(bdev->hdev);
}

static const struct of_device_id hci_mtk_stp_of_match[] = {
	{ .compatible = "mediatek,mt6631-bt" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, hci_mtk_stp_of_match);

static struct platform_driver hci_mtk_stp_driver = {
	.probe = hci_mtk_stp_probe,
	.remove = hci_mtk_stp_remove,
	.driver = {
		.name = "hci-mtk-stp",
		.of_match_table = hci_mtk_stp_of_match,
	},
};
module_platform_driver(hci_mtk_stp_driver);

MODULE_SOFTDEP("pre: wlan_drv_gen4m_6855");
MODULE_DESCRIPTION("MediaTek MT6631 CONNAC 1.x Bluetooth HCI-over-STP driver");
MODULE_LICENSE("GPL");
