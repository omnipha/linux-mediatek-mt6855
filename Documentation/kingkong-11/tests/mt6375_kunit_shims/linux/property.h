/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_PROPERTY_H
#define _LINUX_PROPERTY_H
#include <linux/kunit_host_base.h>

struct fwnode_handle {
	int unused;
};

struct software_node;

struct software_node_ref_args {
	const struct software_node *node;
};

struct property_entry {
	const char *name;
};

struct software_node {
	const char *name;
	const struct software_node *parent;
	const struct property_entry *properties;
};

#define SOFTWARE_NODE_REFERENCE(_ref, ...) \
	(const struct software_node_ref_args) { .node = (const void *)(_ref) }
#define PROPERTY_ENTRY_STRING(_name, _val) { .name = (_name) }
#define PROPERTY_ENTRY_BOOL(_name) { .name = (_name) }
#define PROPERTY_ENTRY_REF_ARRAY(_name, _val) { .name = (_name) }

static inline int software_node_register_node_group(const struct software_node * const *group)
{
	(void)group;
	return -ENOSYS;
}

static inline void software_node_unregister_node_group(const struct software_node * const *group)
{
	(void)group;
}

#endif
