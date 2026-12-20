/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_LINUX_MFD_MT6397_RTC_MISC_H_
#define _COMPAT_LINUX_MFD_MT6397_RTC_MISC_H_

static inline void rtc_gpio_enable_32k_mt6397(int user)
{
	(void)user;
}

#endif
