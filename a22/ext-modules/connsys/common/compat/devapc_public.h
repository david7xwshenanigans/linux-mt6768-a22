/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_DEVAPC_PUBLIC_H_
#define _COMPAT_DEVAPC_PUBLIC_H_

#include <linux/list.h>

enum infra_subsys_id {
	INFRA_SUBSYS_MD = 0,
	INFRA_SUBSYS_CONN = 1,
	INFRA_SUBSYS_ADSP = 2,
	INFRA_SUBSYS_GCE = 3,
	INFRA_SUBSYS_APMCU = 4,
	DEVAPC_SUBSYS_CLKMGR = 5,
	DEVAPC_SUBSYS_TEST = 6,
	INFRA_SUBSYS_NUM,
};

struct devapc_vio_callbacks {
	struct list_head list;
	enum infra_subsys_id id;
	void (*debug_dump)(void);
};

static inline void register_devapc_vio_callback(struct devapc_vio_callbacks *cb)
{
	(void)cb;
}

#endif
