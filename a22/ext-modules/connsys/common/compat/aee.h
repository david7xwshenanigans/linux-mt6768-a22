/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_AEE_H_
#define _COMPAT_AEE_H_

#include <linux/printk.h>

#define DB_OPT_DEFAULT			0x0
#define DB_OPT_FTRACE			0x1
#define DB_OPT_DUMPSYS_ACTIVITY		0x2

#define AE_PASS_RSVD			0

static inline void aee_kernel_warning_api(const char *file, const int line,
					  const int db_opt, const char *module,
					  const char *msg, ...)
{
	(void)file;
	(void)line;
	(void)db_opt;
	(void)module;
	(void)msg;
}

static inline void aee_kernel_exception_api(const char *file, const int line,
					    const int db_opt, const char *module,
					    const char *msg, ...)
{
	(void)file;
	(void)line;
	(void)db_opt;
	(void)module;
	(void)msg;
}

static inline void aed_combo_exception_api(const int *log, int log_size,
					   const int *phy, int phy_size,
					   const char *detail, const int db_opt)
{
	(void)log;
	(void)log_size;
	(void)phy;
	(void)phy_size;
	(void)detail;
	(void)db_opt;
}

static inline int aee_is_printk_too_much(const char *module)
{
	(void)module;
	return 0;
}

#endif
