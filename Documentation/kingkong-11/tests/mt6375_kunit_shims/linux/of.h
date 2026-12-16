/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_OF_H
#define _LINUX_OF_H
#include <linux/kunit_host_base.h>
#include <linux/property.h>

struct device_node {
	int unused;
};

struct of_device_id {
	char compatible[128];
};

static inline struct device_node *of_get_child_by_name(const struct device_node *np,
							const char *name)
{
	(void)np;
	(void)name;
	return NULL;
}

static inline struct device_node *of_find_compatible_node(struct device_node *from,
							  const char *type,
							  const char *compat)
{
	(void)from;
	(void)type;
	(void)compat;
	return NULL;
}

static inline struct device_node *of_find_node_by_path(const char *path)
{
	(void)path;
	return NULL;
}

static inline bool of_property_read_bool(const struct device_node *np,
					 const char *propname)
{
	(void)np;
	(void)propname;
	return false;
}

static inline int of_property_read_u32(const struct device_node *np,
				       const char *propname, u32 *out_value)
{
	(void)np;
	(void)propname;
	(void)out_value;
	return -EINVAL;
}

static inline struct fwnode_handle *of_fwnode_handle(struct device_node *np)
{
	(void)np;
	return NULL;
}

static inline void of_node_put(struct device_node *np)
{
	(void)np;
}

static inline int of_device_is_compatible(const struct device_node *np,
					  const char *compat)
{
	(void)np;
	(void)compat;
	return 0;
}

#endif
