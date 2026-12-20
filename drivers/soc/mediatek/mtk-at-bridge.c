// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual TTY-to-misc bridge for MediaTek MT6855 userspace GSM 07.10 MUX.
 *
 * Exposes two real udev-backed TTY devices (/dev/ttyMTMD0, /dev/ttyMTMD1)
 * under a shared platform parent device so ModemManager binds them as one
 * multi-port AT modem, paired with root-only raw byte pipes
 * (/dev/mtk-at-bridge0, /dev/mtk-at-bridge1) owned by the MUX daemon.
 */

#include <linux/atomic.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/kfifo.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/termios.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/tty_flip.h>
#include <linux/tty_port.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define MTK_AT_BRIDGE_NAME		"mtk-at-bridge"
#define MTK_AT_BRIDGE_TTY_NAME		"ttyMTMD"
#define MTK_AT_BRIDGE_PORTS		2
#define MTK_AT_BRIDGE_FIFO_SIZE		16384
#define MTK_AT_BRIDGE_CHUNK_SIZE	1024

struct mtk_at_bridge_port {
	unsigned int idx;
	struct tty_port port;
	struct device *tty_dev;
	struct miscdevice misc;
	char misc_name[32];

	/* Protects tx_fifo (TTY -> daemon) and bridge_open state. */
	spinlock_t tx_lock;
	DECLARE_KFIFO(tx_fifo, u8, MTK_AT_BRIDGE_FIFO_SIZE);

	/* Serializes bridge open/release and prevents concurrent writers. */
	struct mutex bridge_lock;
	wait_queue_head_t bridge_wait;
	bool bridge_open;
	atomic_t tty_open_cnt;
};

struct mtk_at_bridge {
	struct platform_device *pdev;
	struct tty_driver *tty_drv;
	struct mtk_at_bridge_port ports[MTK_AT_BRIDGE_PORTS];
};

static struct mtk_at_bridge *g_bridge;

static int mtk_at_bridge_tty_open(struct tty_struct *tty, struct file *filp)
{
	struct mtk_at_bridge_port *p;
	bool daemon_ready;

	if (!g_bridge || tty->index < 0 || tty->index >= MTK_AT_BRIDGE_PORTS)
		return -ENODEV;

	p = &g_bridge->ports[tty->index];
	spin_lock_irq(&p->tx_lock);
	daemon_ready = p->bridge_open;
	spin_unlock_irq(&p->tx_lock);
	if (!daemon_ready)
		return -EIO;

	tty->driver_data = p;
	atomic_inc(&p->tty_open_cnt);
	return tty_port_open(&p->port, tty, filp);
}

static void mtk_at_bridge_tty_close(struct tty_struct *tty, struct file *filp)
{
	struct mtk_at_bridge_port *p = tty->driver_data;

	if (!p)
		return;
	tty_port_close(&p->port, tty, filp);
	atomic_dec_if_positive(&p->tty_open_cnt);
}

static ssize_t mtk_at_bridge_tty_write(struct tty_struct *tty, const u8 *buf,
				       size_t count)
{
	struct mtk_at_bridge_port *p = tty->driver_data;
	unsigned long flags;
	unsigned int copied;

	if (!p)
		return -ENODEV;

	spin_lock_irqsave(&p->tx_lock, flags);
	if (!p->bridge_open) {
		spin_unlock_irqrestore(&p->tx_lock, flags);
		return -EIO;
	}
	copied = kfifo_in(&p->tx_fifo, buf, count);
	spin_unlock_irqrestore(&p->tx_lock, flags);

	if (copied)
		wake_up_interruptible(&p->bridge_wait);
	return copied;
}

static unsigned int mtk_at_bridge_tty_write_room(struct tty_struct *tty)
{
	struct mtk_at_bridge_port *p = tty->driver_data;
	unsigned long flags;
	unsigned int room = 0;

	if (!p)
		return 0;

	spin_lock_irqsave(&p->tx_lock, flags);
	if (p->bridge_open)
		room = kfifo_avail(&p->tx_fifo);
	spin_unlock_irqrestore(&p->tx_lock, flags);
	return room;
}

static void mtk_at_bridge_tty_set_termios(struct tty_struct *tty,
					  const struct ktermios *old)
{
	/* Virtual byte pipe; no hardware UART registers to configure. */
}

static int mtk_at_bridge_tty_tiocmget(struct tty_struct *tty)
{
	struct mtk_at_bridge_port *p = tty->driver_data;
	unsigned long flags;
	bool ready;

	if (!p)
		return -ENODEV;

	spin_lock_irqsave(&p->tx_lock, flags);
	ready = p->bridge_open;
	spin_unlock_irqrestore(&p->tx_lock, flags);

	return ready ? (TIOCM_DSR | TIOCM_CTS | TIOCM_CD) : 0;
}

static int mtk_at_bridge_tty_tiocmset(struct tty_struct *tty,
				      unsigned int set, unsigned int clear)
{
	return 0;
}

static const struct tty_operations mtk_at_bridge_tty_ops = {
	.open		= mtk_at_bridge_tty_open,
	.close		= mtk_at_bridge_tty_close,
	.write		= mtk_at_bridge_tty_write,
	.write_room	= mtk_at_bridge_tty_write_room,
	.set_termios	= mtk_at_bridge_tty_set_termios,
	.tiocmget	= mtk_at_bridge_tty_tiocmget,
	.tiocmset	= mtk_at_bridge_tty_tiocmset,
};

static const struct tty_port_operations mtk_at_bridge_port_ops = {
};

static struct mtk_at_bridge_port *misc_file_to_port(struct file *filp)
{
	struct miscdevice *mdev = filp->private_data;

	return container_of(mdev, struct mtk_at_bridge_port, misc);
}

static int mtk_at_bridge_misc_open(struct inode *inode, struct file *filp)
{
	struct mtk_at_bridge_port *p = misc_file_to_port(filp);
	unsigned long flags;

	mutex_lock(&p->bridge_lock);
	if (p->bridge_open) {
		mutex_unlock(&p->bridge_lock);
		return -EBUSY;
	}
	spin_lock_irqsave(&p->tx_lock, flags);
	kfifo_reset(&p->tx_fifo);
	p->bridge_open = true;
	spin_unlock_irqrestore(&p->tx_lock, flags);
	mutex_unlock(&p->bridge_lock);
	return 0;
}

static int mtk_at_bridge_misc_release(struct inode *inode, struct file *filp)
{
	struct mtk_at_bridge_port *p = misc_file_to_port(filp);
	unsigned long flags;

	mutex_lock(&p->bridge_lock);
	spin_lock_irqsave(&p->tx_lock, flags);
	p->bridge_open = false;
	kfifo_reset(&p->tx_fifo);
	spin_unlock_irqrestore(&p->tx_lock, flags);
	mutex_unlock(&p->bridge_lock);

	wake_up_interruptible(&p->bridge_wait);
	tty_port_tty_hangup(&p->port, false);
	return 0;
}

static ssize_t mtk_at_bridge_misc_read(struct file *filp, char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct mtk_at_bridge_port *p = misc_file_to_port(filp);
	u8 tmp[MTK_AT_BRIDGE_CHUNK_SIZE];
	unsigned long flags;
	unsigned int copied;
	int ret;

	if (!count)
		return 0;

	if (count > sizeof(tmp))
		count = sizeof(tmp);

	for (;;) {
		spin_lock_irqsave(&p->tx_lock, flags);
		copied = kfifo_out(&p->tx_fifo, tmp, count);
		spin_unlock_irqrestore(&p->tx_lock, flags);
		if (copied)
			break;
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(p->bridge_wait,
					       !kfifo_is_empty(&p->tx_fifo));
		if (ret)
			return ret;
	}

	if (copy_to_user(ubuf, tmp, copied))
		return -EFAULT;

	tty_port_tty_wakeup(&p->port);
	return copied;
}

static ssize_t mtk_at_bridge_misc_write(struct file *filp,
					const char __user *ubuf,
					size_t count, loff_t *ppos)
{
	struct mtk_at_bridge_port *p = misc_file_to_port(filp);
	u8 tmp[MTK_AT_BRIDGE_CHUNK_SIZE];
	size_t done = 0;

	if (!count)
		return 0;

	while (done < count) {
		size_t chunk = min(count - done, sizeof(tmp));

		if (copy_from_user(tmp, ubuf + done, chunk))
			return done ? (ssize_t)done : -EFAULT;

		/* Drop quietly when no TTY client is open so stale URCs never
		 * pollute a fresh ModemManager probe handshake.
		 */
		if (atomic_read(&p->tty_open_cnt) > 0) {
			tty_insert_flip_string(&p->port, tmp, chunk);
			tty_flip_buffer_push(&p->port);
		}
		done += chunk;
	}

	return done;
}

static __poll_t mtk_at_bridge_misc_poll(struct file *filp, poll_table *wait)
{
	struct mtk_at_bridge_port *p = misc_file_to_port(filp);
	__poll_t mask = EPOLLOUT | EPOLLWRNORM;
	unsigned long flags;

	poll_wait(filp, &p->bridge_wait, wait);

	spin_lock_irqsave(&p->tx_lock, flags);
	if (!kfifo_is_empty(&p->tx_fifo))
		mask |= EPOLLIN | EPOLLRDNORM;
	spin_unlock_irqrestore(&p->tx_lock, flags);

	return mask;
}

static const struct file_operations mtk_at_bridge_misc_fops = {
	.owner		= THIS_MODULE,
	.open		= mtk_at_bridge_misc_open,
	.release	= mtk_at_bridge_misc_release,
	.read		= mtk_at_bridge_misc_read,
	.write		= mtk_at_bridge_misc_write,
	.poll		= mtk_at_bridge_misc_poll,
};

static int mtk_at_bridge_probe(struct platform_device *pdev)
{
	return 0;
}

static struct platform_driver mtk_at_bridge_pdrv = {
	.probe = mtk_at_bridge_probe,
	.driver = {
		.name = MTK_AT_BRIDGE_NAME,
	},
};

static int __init mtk_at_bridge_init(void)
{
	struct mtk_at_bridge *br;
	int i, ret;

	br = kzalloc_obj(*br);
	if (!br)
		return -ENOMEM;

	ret = platform_driver_register(&mtk_at_bridge_pdrv);
	if (ret)
		goto err_free;

	br->pdev = platform_device_register_simple(MTK_AT_BRIDGE_NAME, -1,
						   NULL, 0);
	if (IS_ERR(br->pdev)) {
		ret = PTR_ERR(br->pdev);
		goto err_pdrv;
	}

	br->tty_drv = tty_alloc_driver(MTK_AT_BRIDGE_PORTS,
				       TTY_DRIVER_REAL_RAW |
				       TTY_DRIVER_DYNAMIC_DEV);
	if (IS_ERR(br->tty_drv)) {
		ret = PTR_ERR(br->tty_drv);
		goto err_pdev;
	}

	br->tty_drv->owner = THIS_MODULE;
	br->tty_drv->driver_name = MTK_AT_BRIDGE_NAME;
	br->tty_drv->name = MTK_AT_BRIDGE_TTY_NAME;
	br->tty_drv->major = 0;
	br->tty_drv->minor_start = 0;
	br->tty_drv->type = TTY_DRIVER_TYPE_SERIAL;
	br->tty_drv->subtype = SERIAL_TYPE_NORMAL;
	br->tty_drv->init_termios = tty_std_termios;
	br->tty_drv->init_termios.c_cflag = B115200 | CS8 | CREAD | HUPCL |
					    CLOCAL;
	br->tty_drv->init_termios.c_iflag = 0;
	br->tty_drv->init_termios.c_oflag = 0;
	br->tty_drv->init_termios.c_lflag = 0;
	tty_set_operations(br->tty_drv, &mtk_at_bridge_tty_ops);

	g_bridge = br;

	ret = tty_register_driver(br->tty_drv);
	if (ret)
		goto err_tty_put;

	for (i = 0; i < MTK_AT_BRIDGE_PORTS; i++) {
		struct mtk_at_bridge_port *p = &br->ports[i];

		p->idx = i;
		spin_lock_init(&p->tx_lock);
		INIT_KFIFO(p->tx_fifo);
		mutex_init(&p->bridge_lock);
		init_waitqueue_head(&p->bridge_wait);
		atomic_set(&p->tty_open_cnt, 0);
		tty_port_init(&p->port);
		p->port.ops = &mtk_at_bridge_port_ops;

		snprintf(p->misc_name, sizeof(p->misc_name),
			 "%s%d", MTK_AT_BRIDGE_NAME, i);
		p->misc.minor = MISC_DYNAMIC_MINOR;
		p->misc.name = p->misc_name;
		p->misc.fops = &mtk_at_bridge_misc_fops;
		p->misc.mode = 0600;
		p->misc.parent = &br->pdev->dev;

		ret = misc_register(&p->misc);
		if (ret) {
			tty_port_destroy(&p->port);
			goto err_ports;
		}

		p->tty_dev = tty_port_register_device(&p->port, br->tty_drv, i,
						      &br->pdev->dev);
		if (IS_ERR(p->tty_dev)) {
			ret = PTR_ERR(p->tty_dev);
			p->tty_dev = NULL;
			misc_deregister(&p->misc);
			tty_port_destroy(&p->port);
			goto err_ports;
		}
	}

	dev_info(&br->pdev->dev,
		 "registered %d virtual AT bridge ports (%s0..%d)\n",
		 MTK_AT_BRIDGE_PORTS, MTK_AT_BRIDGE_TTY_NAME,
		 MTK_AT_BRIDGE_PORTS - 1);
	return 0;

err_ports:
	while (--i >= 0) {
		struct mtk_at_bridge_port *p = &br->ports[i];

		tty_unregister_device(br->tty_drv, i);
		misc_deregister(&p->misc);
		tty_port_destroy(&p->port);
	}
	tty_unregister_driver(br->tty_drv);
err_tty_put:
	g_bridge = NULL;
	tty_driver_kref_put(br->tty_drv);
err_pdev:
	platform_device_unregister(br->pdev);
err_pdrv:
	platform_driver_unregister(&mtk_at_bridge_pdrv);
err_free:
	kfree(br);
	return ret;
}

static void __exit mtk_at_bridge_exit(void)
{
	struct mtk_at_bridge *br = g_bridge;
	int i;

	if (!br)
		return;

	for (i = MTK_AT_BRIDGE_PORTS - 1; i >= 0; i--) {
		struct mtk_at_bridge_port *p = &br->ports[i];

		tty_port_tty_hangup(&p->port, false);
		tty_unregister_device(br->tty_drv, i);
		misc_deregister(&p->misc);
		tty_port_destroy(&p->port);
	}
	tty_unregister_driver(br->tty_drv);
	tty_driver_kref_put(br->tty_drv);
	platform_device_unregister(br->pdev);
	platform_driver_unregister(&mtk_at_bridge_pdrv);
	g_bridge = NULL;
	kfree(br);
}

module_init(mtk_at_bridge_init);
module_exit(mtk_at_bridge_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("omnipha");
MODULE_DESCRIPTION("Virtual TTY-to-misc bridge for MT6855 GSM 07.10 MUX AT ports");
