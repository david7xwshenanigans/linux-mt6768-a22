/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _WLAN_COMPAT_74_H
#define _WLAN_COMPAT_74_H

#include <linux/version.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <net/gro.h>

/*
 * Linux 7.x removed strncpy()/strlcpy() declarations from <linux/string.h>.
 * Provide exact POSIX-semantic inline wrappers for untouched donor code.
 */
static inline char *wlan_compat_strncpy(char *dest, const char *src, size_t count)
{
	char *tmp = dest;

	while (count) {
		*tmp = *src;
		if (*src != '\0')
			src++;
		tmp++;
		count--;
	}
	return dest;
}

static inline size_t wlan_compat_strlcpy(char *dest, const char *src, size_t size)
{
	size_t ret = strlen(src);

	if (size) {
		size_t len = (ret >= size) ? size - 1 : ret;

		memcpy(dest, src, len);
		dest[len] = '\0';
	}
	return ret;
}

#ifndef strncpy
#define strncpy(d, s, n) wlan_compat_strncpy((d), (s), (n))
#endif

#ifndef strlcpy
#define strlcpy(d, s, n) wlan_compat_strlcpy((d), (s), (n))
#endif

/*
 * Linux 6.15+/7.x removed from_timer() and del_timer()/del_timer_sync().
 */
#ifndef from_timer
#define from_timer(var, callback_timer, timer_fieldname) \
	timer_container_of(var, callback_timer, timer_fieldname)
#endif

#ifndef del_timer_sync
#define del_timer_sync(t) timer_delete_sync(t)
#endif

#ifndef del_timer
#define del_timer(t) timer_delete(t)
#endif

#endif /* _WLAN_COMPAT_74_H */
