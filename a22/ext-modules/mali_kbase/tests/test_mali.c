/* SPDX-License-Identifier: GPL-2.0 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define KBASE_DEV_PATH "/dev/mali0"
#define KBASE_IOCTL_TYPE 0x80

struct kbase_ioctl_version_check {
	uint16_t major;
	uint16_t minor;
};

struct kbase_ioctl_set_flags {
	uint32_t create_flags;
};

struct kbase_ioctl_get_gpuprops {
	uint64_t buffer;
	uint32_t size;
	uint32_t flags;
};

struct kbase_ioctl_get_context_id {
	uint32_t id;
};

#define KBASE_IOCTL_VERSION_CHECK \
	_IOWR(KBASE_IOCTL_TYPE, 0, struct kbase_ioctl_version_check)
#define KBASE_IOCTL_SET_FLAGS \
	_IOW(KBASE_IOCTL_TYPE, 1, struct kbase_ioctl_set_flags)
#define KBASE_IOCTL_GET_GPUPROPS \
	_IOW(KBASE_IOCTL_TYPE, 3, struct kbase_ioctl_get_gpuprops)
#define KBASE_IOCTL_GET_CONTEXT_ID \
	_IOR(KBASE_IOCTL_TYPE, 17, struct kbase_ioctl_get_context_id)
#define KBASE_IOCTL_INVALID \
	_IO(KBASE_IOCTL_TYPE, 0x7f)

_Static_assert(sizeof(struct kbase_ioctl_version_check) == 4,
	       "version_check size mismatch");
_Static_assert(KBASE_IOCTL_VERSION_CHECK == 0xc0048000U,
	       "VERSION_CHECK cmd mismatch");
_Static_assert(sizeof(struct kbase_ioctl_set_flags) == 4,
	       "set_flags size mismatch");
_Static_assert(KBASE_IOCTL_SET_FLAGS == 0x40048001U,
	       "SET_FLAGS cmd mismatch");
_Static_assert(sizeof(struct kbase_ioctl_get_gpuprops) == 16,
	       "get_gpuprops size mismatch");
_Static_assert(KBASE_IOCTL_GET_GPUPROPS == 0x40108003U,
	       "GET_GPUPROPS cmd mismatch");
_Static_assert(sizeof(struct kbase_ioctl_get_context_id) == 4,
	       "get_context_id size mismatch");
_Static_assert(KBASE_IOCTL_GET_CONTEXT_ID == 0x80048011U,
	       "GET_CONTEXT_ID cmd mismatch");

static int failures;

static void check(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s (errno=%d: %s)\n",
			msg, errno, strerror(errno));
		failures++;
	} else {
		printf("PASS: %s\n", msg);
	}
}

static void test_ebadf(void)
{
	struct kbase_ioctl_version_check vc = { 11, 27 };
	int ret;

	errno = 0;
	ret = ioctl(-1, KBASE_IOCTL_VERSION_CHECK, &vc);
	check(ret == -1 && errno == EBADF, "ioctl on fd -1 returns EBADF");
}

static void test_open_and_handshake(void)
{
	struct kbase_ioctl_version_check vc;
	struct kbase_ioctl_set_flags sf;
	struct kbase_ioctl_get_gpuprops gp;
	struct kbase_ioctl_get_context_id cid;
	int fd;
	int ret;

	fd = open(KBASE_DEV_PATH, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "FAIL: open %s failed (errno=%d: %s)\n",
			KBASE_DEV_PATH, errno, strerror(errno));
		failures++;
		return;
	}
	printf("PASS: opened %s (fd=%d)\n", KBASE_DEV_PATH, fd);

	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_VERSION_CHECK, NULL);
	check(ret == -1 && errno == EFAULT,
	      "VERSION_CHECK(NULL) returns EFAULT");

	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_SET_FLAGS, NULL);
	check(ret == -1 && errno == EFAULT,
	      "SET_FLAGS(NULL) returns EFAULT");

	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_INVALID, 0);
	check(ret == -1 && (errno == EPERM || errno == ENOTTY),
	      "invalid ioctl 0x80/0x7f before handshake returns EPERM/ENOTTY");

	vc.major = 0;
	vc.minor = 0;
	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_VERSION_CHECK, &vc);
	check(ret == 0 && vc.major == 11 && vc.minor >= 27,
	      "VERSION_CHECK(0.0) reports kernel UK major=11 minor>=27");
	printf("INFO: kernel reported UK version %u.%u\n", vc.major, vc.minor);

	close(fd);

	fd = open(KBASE_DEV_PATH, O_RDWR | O_CLOEXEC);
	check(fd >= 0, "reopen /dev/mali0 for stock r25p0 handshake");
	if (fd < 0)
		return;

	vc.major = 11;
	vc.minor = 27;
	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_VERSION_CHECK, &vc);
	check(ret == 0 && vc.major == 11 && vc.minor == 27,
	      "VERSION_CHECK(11.27) negotiates 11.27");

	sf.create_flags = 0;
	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_SET_FLAGS, &sf);
	check(ret == 0, "SET_FLAGS(0) succeeds");

	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_SET_FLAGS, &sf);
	check(ret == -1 && (errno == EINVAL || errno == EPERM),
	      "second SET_FLAGS fails cleanly");

	memset(&gp, 0, sizeof(gp));
	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_GET_GPUPROPS, &gp);
	check(ret > 0, "GET_GPUPROPS(size=0) returns positive byte count");
	printf("INFO: gpuprops buffer size = %d\n", ret);

	cid.id = 0;
	errno = 0;
	ret = ioctl(fd, KBASE_IOCTL_GET_CONTEXT_ID, &cid);
	check(ret == 0, "GET_CONTEXT_ID succeeds");

	ret = close(fd);
	check(ret == 0, "close /dev/mali0 succeeds");
}

int main(void)
{
	test_ebadf();
	test_open_and_handshake();

	if (failures != 0) {
		fprintf(stderr, "test_mali: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_mali: ALL PASSED\n");
	return 0;
}
