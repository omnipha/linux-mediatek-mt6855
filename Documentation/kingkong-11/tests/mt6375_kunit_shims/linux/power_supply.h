/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_POWER_SUPPLY_H
#define _LINUX_POWER_SUPPLY_H
#include <linux/kunit_host_base.h>
#include <linux/notifier.h>

enum {
	POWER_SUPPLY_STATUS_UNKNOWN = 0,
	POWER_SUPPLY_STATUS_CHARGING,
	POWER_SUPPLY_STATUS_DISCHARGING,
	POWER_SUPPLY_STATUS_NOT_CHARGING,
	POWER_SUPPLY_STATUS_FULL,
};

enum {
	POWER_SUPPLY_CHARGE_TYPE_UNKNOWN = 0,
	POWER_SUPPLY_CHARGE_TYPE_NONE,
	POWER_SUPPLY_CHARGE_TYPE_TRICKLE,
	POWER_SUPPLY_CHARGE_TYPE_FAST,
};

enum {
	POWER_SUPPLY_HEALTH_UNKNOWN = 0,
	POWER_SUPPLY_HEALTH_GOOD,
	POWER_SUPPLY_HEALTH_OVERHEAT,
	POWER_SUPPLY_HEALTH_COLD,
};

enum {
	POWER_SUPPLY_TECHNOLOGY_UNKNOWN = 0,
	POWER_SUPPLY_TECHNOLOGY_LION,
};

enum power_supply_type {
	POWER_SUPPLY_TYPE_UNKNOWN = 0,
	POWER_SUPPLY_TYPE_BATTERY,
	POWER_SUPPLY_TYPE_USB,
};

enum power_supply_property {
	POWER_SUPPLY_PROP_STATUS = 0,
	POWER_SUPPLY_PROP_CHARGE_TYPE,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN,
	POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

enum power_supply_notifier_events {
	PSY_EVENT_PROP_CHANGED = 0,
};

union power_supply_propval {
	int intval;
	const char *strval;
};

struct power_supply_battery_info {
	int constant_charge_current_max_ua;
	int constant_charge_voltage_max_uv;
	int voltage_max_design_uv;
	int voltage_min_design_uv;
	int charge_full_design_uah;
	int technology;
};

struct power_supply;

struct power_supply_desc {
	const char *name;
	enum power_supply_type type;
	const enum power_supply_property *properties;
	size_t num_properties;
	int (*get_property)(struct power_supply *psy,
			    enum power_supply_property psp,
			    union power_supply_propval *val);
	int (*set_property)(struct power_supply *psy,
			    enum power_supply_property psp,
			    const union power_supply_propval *val);
	int (*property_is_writeable)(struct power_supply *psy,
				     enum power_supply_property psp);
	void (*external_power_changed)(struct power_supply *psy);
};

struct power_supply_config {
	struct fwnode_handle *fwnode;
	void *drv_data;
};

struct power_supply {
	const struct power_supply_desc *desc;
	void *drv_data;
};

static inline int power_supply_batinfo_ocv2cap(struct power_supply_battery_info *info,
					       int voltage_uv, int temp)
{
	(void)info;
	(void)voltage_uv;
	(void)temp;
	return -EINVAL;
}

static inline struct power_supply *power_supply_get_by_name(const char *name)
{
	(void)name;
	return NULL;
}

static inline int power_supply_get_property(struct power_supply *psy,
					    enum power_supply_property psp,
					    union power_supply_propval *val)
{
	(void)psy;
	(void)psp;
	(void)val;
	return -EINVAL;
}

static inline void power_supply_put(struct power_supply *psy)
{
	(void)psy;
}

static inline void power_supply_changed(struct power_supply *psy)
{
	(void)psy;
}

static inline void *power_supply_get_drvdata(struct power_supply *psy)
{
	return psy ? psy->drv_data : NULL;
}

static inline struct power_supply *
devm_power_supply_register(struct device *parent,
			   const struct power_supply_desc *desc,
			   const struct power_supply_config *cfg)
{
	(void)parent;
	(void)desc;
	(void)cfg;
	return ERR_PTR(-ENOSYS);
}

static inline int power_supply_get_battery_info(struct power_supply *psy,
						struct power_supply_battery_info **info)
{
	(void)psy;
	(void)info;
	return -ENODATA;
}

static inline void power_supply_put_battery_info(struct power_supply *psy,
						 struct power_supply_battery_info *info)
{
	(void)psy;
	(void)info;
}

static inline int power_supply_reg_notifier(struct notifier_block *nb)
{
	(void)nb;
	return -ENOSYS;
}

static inline void power_supply_unreg_notifier(struct notifier_block *nb)
{
	(void)nb;
}

#endif
