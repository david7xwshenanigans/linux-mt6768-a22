/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_MTK_RTC_H_
#define _COMPAT_MTK_RTC_H_

enum rtc_gpio_user_t {
	RTC_GPIO_USER_WIFI = 8,
	RTC_GPIO_USER_GPS = 9,
	RTC_GPIO_USER_BT = 10,
	RTC_GPIO_USER_FM = 11,
	RTC_GPIO_USER_PMIC = 12,
};

static inline void rtc_gpio_enable_32k(enum rtc_gpio_user_t user)
{
	(void)user;
}

static inline void rtc_gpio_disable_32k(enum rtc_gpio_user_t user)
{
	(void)user;
}

#endif
