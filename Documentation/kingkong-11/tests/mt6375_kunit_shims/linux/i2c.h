/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_I2C_H
#define _LINUX_I2C_H
#include <linux/kunit_host_base.h>
#include <linux/of.h>
#include <linux/property.h>

struct device;
struct device_attribute;

struct attribute {
	const char *name;
	unsigned short mode;
};

struct attribute_group {
	struct attribute **attrs;
};

struct device_attribute {
	struct attribute attr;
	ssize_t (*show)(struct device *dev, struct device_attribute *attr, char *buf);
	ssize_t (*store)(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count);
};

struct device {
	struct device_node *of_node;
	void *driver_data;
};

#define DEVICE_ATTR_RW(_name) \
	struct device_attribute dev_attr_##_name = { \
		.attr = { .name = #_name, .mode = 0644 }, \
		.show = _name##_show, \
		.store = _name##_store, \
	}

#define ATTRIBUTE_GROUPS(_name) \
	static const struct attribute_group _name##_group = { \
		.attrs = _name##_attrs, \
	}; \
	static const struct attribute_group *_name##_groups[] = { \
		&_name##_group, \
		NULL, \
	}

static inline void kunit_host_noop_log(const char *fmt, ...)
{
	(void)fmt;
}

#define dev_info(dev, fmt, ...) \
	do { \
		(void)(dev); \
		if (0) \
			kunit_host_noop_log((fmt), ##__VA_ARGS__); \
	} while (0)

#define dev_warn(dev, fmt, ...) \
	do { \
		(void)(dev); \
		if (0) \
			kunit_host_noop_log((fmt), ##__VA_ARGS__); \
	} while (0)

static inline int dev_err_probe(const struct device *dev, int err,
				const char *fmt, ...)
{
	(void)dev;
	(void)fmt;
	return err;
}

static inline void *devm_kzalloc(struct device *dev, size_t size, unsigned int gfp)
{
	(void)dev;
	(void)gfp;
	return calloc(1, size);
}

static inline int devm_add_action_or_reset(struct device *dev,
					   void (*action)(void *), void *data)
{
	(void)dev;
	(void)action;
	(void)data;
	return 0;
}

static inline void *dev_get_drvdata(const struct device *dev)
{
	return dev ? dev->driver_data : NULL;
}

static inline struct fwnode_handle *dev_fwnode(struct device *dev)
{
	(void)dev;
	return NULL;
}

static inline int sysfs_emit(char *buf, const char *fmt, ...)
{
	(void)buf;
	(void)fmt;
	return 0;
}

static inline int kstrtoint(const char *s, unsigned int base, int *res)
{
	(void)s;
	(void)base;
	(void)res;
	return -EINVAL;
}

struct i2c_adapter {
	int nr;
};

struct i2c_client {
	struct device dev;
	struct i2c_adapter *adapter;
	u16 addr;
	int irq;
};

#define I2C_M_RD 0x0001

struct i2c_msg {
	u16 addr;
	u16 flags;
	u16 len;
	u8 *buf;
};

struct i2c_board_info {
	char type[20];
	u16 addr;
	int irq;
	const struct software_node *swnode;
};

#define I2C_BOARD_INFO(dev_type, dev_addr) .type = dev_type, .addr = (dev_addr)

struct i2c_device_id {
	char name[32];
};

struct i2c_driver {
	struct {
		const char *name;
		const struct of_device_id *of_match_table;
		const struct attribute_group **dev_groups;
	} driver;
	int (*probe)(struct i2c_client *client);
	const struct i2c_device_id *id_table;
};

#define module_i2c_driver(__i2c_driver) \
	static const struct i2c_driver *__unused_drv_##__i2c_driver \
	__attribute__((unused)) = &(__i2c_driver)

static inline int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs,
			       int num)
{
	(void)adap;
	(void)msgs;
	(void)num;
	return -ENOSYS;
}

static inline void i2c_set_clientdata(struct i2c_client *client, void *data)
{
	if (client)
		client->dev.driver_data = data;
}

static inline struct i2c_client *i2c_new_client_device(struct i2c_adapter *adap,
						       struct i2c_board_info const *info)
{
	(void)adap;
	(void)info;
	return ERR_PTR(-ENOSYS);
}

static inline void i2c_unregister_device(struct i2c_client *client)
{
	(void)client;
}

#endif
