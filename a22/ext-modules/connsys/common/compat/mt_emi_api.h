/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_MT_EMI_API_H_
#define _COMPAT_MT_EMI_API_H_

#include <linux/types.h>

#define FOR_ALL_DOMAIN			0
#define NO_PROTECTION			0
#define FORBIDDEN			3
#define SEC_RW				1
#define SEC_RW_NSEC_R			2
#define SEC_R_NSEC_R			4
#define SEC_R_NSEC_RW			5

#define SET_ACCESS_PERMISSON(lock, d15, d14, d13, d12, d11, d10, d9, d8, \
			     d7, d6, d5, d4, d3, d2, d1, d0) (0)

struct emi_region_info_t {
	unsigned long long start;
	unsigned long long end;
	unsigned int region;
	unsigned int apc[8];
};

static inline int emi_mpu_set_protection(struct emi_region_info_t *region_info)
{
	(void)region_info;
	return 0;
}

#endif
