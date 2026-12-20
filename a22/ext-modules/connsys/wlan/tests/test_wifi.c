/* SPDX-License-Identifier: GPL-2.0 */
#include <errno.h>
#include <fcntl.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>

#define WMT_WIFI_DEV "/dev/wmtWifi"
#define SYS_WIFI_DIR "/sys/wifi"
#define INVALID_IOCTL_CMD _IO('W', 0xee)

struct nl_ctrl_req {
	struct nlmsghdr nlh;
	struct genlmsghdr gnlh;
	struct nlattr attr;
	char name[16];
};

static int check_ebadf_paths(void)
{
	char buf[8];
	int ret;

	errno = 0;
	ret = (int)read(-1, buf, sizeof(buf));
	if (ret != -1 || errno != EBADF) {
		fprintf(stderr, "FAIL: read(-1) ret=%d errno=%d\n", ret, errno);
		return 1;
	}

	errno = 0;
	ret = (int)write(-1, "0", 1);
	if (ret != -1 || errno != EBADF) {
		fprintf(stderr, "FAIL: write(-1) ret=%d errno=%d\n", ret, errno);
		return 1;
	}

	errno = 0;
	ret = ioctl(-1, INVALID_IOCTL_CMD, 0);
	if (ret != -1 || errno != EBADF) {
		fprintf(stderr, "FAIL: ioctl(-1) ret=%d errno=%d\n", ret, errno);
		return 1;
	}

	printf("PASS: EBADF error paths\n");
	return 0;
}

static int check_socket_error_paths(void)
{
	struct ifreq ifr;
	int fd;
	int ret;

	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		fprintf(stderr, "SKIP: socket(AF_INET) errno=%d\n", errno);
		return 0;
	}

	errno = 0;
	ret = ioctl(fd, INVALID_IOCTL_CMD, 0);
	if (ret != -1 || (errno != ENOTTY && errno != EINVAL && errno != EOPNOTSUPP)) {
		fprintf(stderr, "FAIL: socket invalid ioctl ret=%d errno=%d\n",
			ret, errno);
		close(fd);
		return 1;
	}

	memset(&ifr, 0, sizeof(ifr));
	strncpy(ifr.ifr_name, "wlan0", IFNAMSIZ - 1);
	errno = 0;
	ret = ioctl(fd, SIOCGIFINDEX, &ifr);
	if (ret == 0) {
		printf("INFO: wlan0 present (ifindex=%d)\n", ifr.ifr_ifindex);
	} else if (errno == ENODEV) {
		printf("INFO: wlan0 not registered yet (ENODEV)\n");
	} else {
		fprintf(stderr, "FAIL: SIOCGIFINDEX(wlan0) errno=%d\n", errno);
		close(fd);
		return 1;
	}

	errno = 0;
	ret = ioctl(fd, SIOCGIFINDEX, (void *)0x1);
	if (ret != -1 || errno != EFAULT) {
		fprintf(stderr, "FAIL: socket SIOCGIFINDEX(EFAULT) ret=%d errno=%d\n",
			ret, errno);
		close(fd);
		return 1;
	}

	close(fd);
	printf("PASS: socket ENOTTY/EFAULT/wlan0 checks\n");
	return 0;
}

static int check_nl80211_family(void)
{
	struct sockaddr_nl sa;
	struct nl_ctrl_req req;
	unsigned char resp[4096];
	struct nlmsghdr *nlh;
	ssize_t n;
	int fd;

	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (fd < 0) {
		printf("SKIP: NETLINK_GENERIC socket errno=%d\n", errno);
		return 0;
	}

	memset(&sa, 0, sizeof(sa));
	sa.nl_family = AF_NETLINK;
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		fprintf(stderr, "FAIL: bind(NETLINK_GENERIC) errno=%d\n", errno);
		close(fd);
		return 1;
	}

	memset(&req, 0, sizeof(req));
	req.nlh.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN + NLA_ALIGN(NLA_HDRLEN + 8));
	req.nlh.nlmsg_type = GENL_ID_CTRL;
	req.nlh.nlmsg_flags = NLM_F_REQUEST;
	req.nlh.nlmsg_seq = 1;
	req.gnlh.cmd = CTRL_CMD_GETFAMILY;
	req.gnlh.version = 1;
	req.attr.nla_len = NLA_HDRLEN + 8;
	req.attr.nla_type = CTRL_ATTR_FAMILY_NAME;
	memcpy(req.name, "nl80211", 8);

	if (send(fd, &req, req.nlh.nlmsg_len, 0) < 0) {
		fprintf(stderr, "FAIL: send(CTRL_CMD_GETFAMILY) errno=%d\n", errno);
		close(fd);
		return 1;
	}

	n = recv(fd, resp, sizeof(resp), 0);
	if (n < (ssize_t)sizeof(struct nlmsghdr)) {
		fprintf(stderr, "FAIL: recv(nl80211) n=%zd errno=%d\n", n, errno);
		close(fd);
		return 1;
	}

	nlh = (struct nlmsghdr *)resp;
	if (nlh->nlmsg_type == NLMSG_ERROR) {
		struct nlmsgerr *err = (struct nlmsgerr *)NLMSG_DATA(nlh);

		if (err->error == -ENOENT) {
			printf("INFO: nl80211 family not registered (ENOENT)\n");
		} else {
			fprintf(stderr, "FAIL: nl80211 query error=%d\n", err->error);
			close(fd);
			return 1;
		}
	} else {
		printf("PASS: nl80211 genetlink family present\n");
	}

	close(fd);
	return 0;
}

static int check_wmt_wifi_dev(void)
{
	struct stat st;
	int fd;
	int ret;

	if (stat(WMT_WIFI_DEV, &st) != 0) {
		printf("INFO: %s not present (errno=%d)\n", WMT_WIFI_DEV, errno);
		return 0;
	}

	if (!S_ISCHR(st.st_mode)) {
		fprintf(stderr, "FAIL: %s is not a char device\n", WMT_WIFI_DEV);
		return 1;
	}

	fd = open(WMT_WIFI_DEV, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		printf("INFO: open(%s) errno=%d\n", WMT_WIFI_DEV, errno);
		return 0;
	}

	errno = 0;
	ret = ioctl(fd, INVALID_IOCTL_CMD, 0);
	if (ret != -1 || errno != ENOTTY) {
		fprintf(stderr, "FAIL: %s invalid ioctl ret=%d errno=%d\n",
			WMT_WIFI_DEV, ret, errno);
		close(fd);
		return 1;
	}

	volatile uintptr_t bad_addr = 0x1;

	errno = 0;
	ret = (int)write(fd, (const void *)bad_addr, 1);
	if (ret != -1 || (errno != EFAULT && errno != EIO && errno != EINVAL)) {
		fprintf(stderr, "FAIL: %s write(bad ptr) ret=%d errno=%d\n",
			WMT_WIFI_DEV, ret, errno);
		close(fd);
		return 1;
	}

	close(fd);
	printf("PASS: %s char device + ENOTTY/EFAULT checks\n", WMT_WIFI_DEV);
	return 0;
}

static int check_sys_wifi(void)
{
	DIR *dir;
	struct dirent *ent;
	int count = 0;

	dir = opendir(SYS_WIFI_DIR);
	if (!dir) {
		printf("INFO: %s not present (errno=%d)\n", SYS_WIFI_DIR, errno);
		return 0;
	}

	while ((ent = readdir(dir)) != NULL) {
		if (ent->d_name[0] == '.')
			continue;
		printf("INFO: %s/%s\n", SYS_WIFI_DIR, ent->d_name);
		count++;
	}

	closedir(dir);
	printf("PASS: %s enumerated (%d entries)\n", SYS_WIFI_DIR, count);
	return 0;
}

int main(void)
{
	int failures = 0;

	failures += check_ebadf_paths();
	failures += check_socket_error_paths();
	failures += check_nl80211_family();
	failures += check_wmt_wifi_dev();
	failures += check_sys_wifi();

	if (failures) {
		fprintf(stderr, "RESULT: FAIL (%d failures)\n", failures);
		return 1;
	}

	printf("RESULT: PASS\n");
	return 0;
}
