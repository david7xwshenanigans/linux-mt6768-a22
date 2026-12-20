/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_WMT_74_H_
#define _COMPAT_WMT_74_H_

#include <linux/version.h>
#include <linux/timer.h>
#include <linux/string.h>
#include <linux/alarmtimer.h>

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
#ifndef del_timer
#define del_timer(t) timer_delete(t)
#endif
#ifndef del_timer_sync
#define del_timer_sync(t) timer_delete_sync(t)
#endif
#ifndef from_timer
#define from_timer(var, callback_timer, timer_fieldname) \
	timer_container_of(var, callback_timer, timer_fieldname)
#endif
#endif

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 16, 0)
#ifndef alarm_start_relative
static inline bool alarm_start_relative(struct alarm *alarm, ktime_t start)
{
	return alarm_start_timer(alarm, start, true);
}
#endif
#endif

static inline char *wmt_compat_strncpy(char *dst, const char *src, size_t len)
{
	strscpy_pad(dst, src, len);
	return dst;
}
#undef strncpy
#define strncpy(dst, src, len) wmt_compat_strncpy(dst, src, len)

/* Legacy integer GPIO helpers removed in Linux 7.x; mainline uses gpiod. */
#ifndef gpio_to_irq
static inline int gpio_to_irq(unsigned int gpio)
{
	(void)gpio;
	return -ENODEV;
}
#endif
#ifndef gpio_direction_output
static inline int gpio_direction_output(unsigned int gpio, int value)
{
	(void)gpio;
	(void)value;
	return -ENODEV;
}
#endif
#ifndef gpio_direction_input
static inline int gpio_direction_input(unsigned int gpio)
{
	(void)gpio;
	return -ENODEV;
}
#endif
#ifndef gpio_get_value
static inline int gpio_get_value(unsigned int gpio)
{
	(void)gpio;
	return 0;
}
#endif
#ifndef gpio_set_value
static inline void gpio_set_value(unsigned int gpio, int value)
{
	(void)gpio;
	(void)value;
}
#endif

#endif
