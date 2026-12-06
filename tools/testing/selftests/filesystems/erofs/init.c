// SPDX-License-Identifier: GPL-2.0
/* PID 1 for the isolated EROFS backport QEMU test. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

static uint64_t hash(const void *data, size_t size, uint64_t value)
{
	const unsigned char *p = data;

	while (size--)
		value = (value ^ *p++) * UINT64_C(1099511628211);
	return value;
}

static int check_files(void)
{
	FILE *manifest = fopen("/manifest", "r");
	char name[256], path[280];
	unsigned char buf[65536];
	uint64_t expected, size;
	int failed = 0;

	if (!manifest)
		return 1;
	while (fscanf(manifest, "%255s %" SCNu64 " %" SCNx64, name, &size, &expected) == 3) {
		uint64_t actual = UINT64_C(14695981039346656037), total = 0;
		struct stat st;
		ssize_t n;
		int fd;

		snprintf(path, sizeof(path), "/mnt/%s", name);
		fd = open(path, O_RDONLY);
		if (fd < 0) {
			printf("FAIL open %s: %s\n", path, strerror(errno));
			failed = 1;
			break;
		}
		if (fstat(fd, &st) || st.st_size < 0 || (uint64_t)st.st_size != size) {
			printf("FAIL stat %s: size=%lld expected=%" PRIu64 " errno=%d\n", name, (long long)st.st_size, size, errno);
			failed = 1;
		}
		while ((n = read(fd, buf, sizeof(buf))) > 0) {
			actual = hash(buf, n, actual);
			total += n;
		}
		if (n < 0 || total != size || actual != expected) {
			printf("FAIL read %s: got=%" PRIu64 " hash=%" PRIx64 " expected=%" PRIx64 " errno=%d\n",
			       name, total, actual, expected, errno);
			failed = 1;
		}
		if (size && !failed) {
			unsigned char *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
			unsigned int i;

			if (p == MAP_FAILED) {
				printf("FAIL mmap %s: %s\n", name, strerror(errno));
				failed = 1;
			} else {
				uint64_t off;

				if (hash(p, size, UINT64_C(14695981039346656037)) != expected) {
					printf("FAIL mmap hash %s\n", name);
					failed = 1;
				}
				for (off = size; off < ((size + 4095) & ~UINT64_C(4095)); ++off)
					if (p[off]) {
						printf("FAIL mmap EOF padding %s at %" PRIu64 "\n", name, off);
						failed = 1;
						break;
					}
				for (i = 0; i < 17; ++i) {
					uint64_t off = ((uint64_t)i * 65521) % size;
					size_t len = size - off < sizeof(buf) ? size - off : sizeof(buf);

					if (pread(fd, buf, len, off) != (ssize_t)len || memcmp(buf, p + off, len)) {
						printf("FAIL random read %s at %" PRIu64 "\n", name, off);
						failed = 1;
					}
				}
				munmap(p, size);
			}
		}
		close(fd);
		if (failed)
			break;
	}
	fclose(manifest);
	return failed;
}

static void write_knob(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY);

	if (fd >= 0) {
		if (write(fd, value, strlen(value)) < 0)
			printf("FAIL write %s: %s\n", path, strerror(errno));
		close(fd);
	}
}

static int check_metadata(void)
{
	char buf[1024];
	int n, fd, status, failed = 0;
	pid_t child;
	struct statvfs vfs;
	struct {
		struct fiemap map;
		struct fiemap_extent extent[8];
	} fm = { .map = { .fm_length = UINT64_MAX, .fm_extent_count = 8 } };

	n = readlink("/mnt/link", buf, sizeof(buf));
	if (n != 11 || memcmp(buf, "payload.bin", 11)) {
		printf("FAIL symlink: len=%d errno=%d\n", n, errno);
		failed = 1;
	}
	n = getxattr("/mnt/payload.bin", "user.android.erofs.test.key", buf, sizeof(buf));
	if (n != 12 || memcmp(buf, "backport-ok!", 12)) {
		printf("FAIL user xattr: len=%d errno=%d\n", n, errno);
		failed = 1;
	}
	n = listxattr("/mnt/payload.bin", buf, sizeof(buf));
	if (n <= 0) {
		printf("FAIL listxattr: len=%d errno=%d\n", n, errno);
		failed = 1;
	}
	if (getxattr("/mnt/acl.bin", "system.posix_acl_access", buf, sizeof(buf)) <= 0) {
		printf("FAIL ACL xattr: errno=%d\n", errno);
		failed = 1;
	}
	child = fork();
	if (!child) {
		if (setgid(12345) || setuid(12345)) {
			printf("FAIL switch uid: errno=%d\n", errno);
			_exit(1);
		}
		fd = open("/mnt/acl.bin", O_RDONLY);
		if (fd < 0)
			printf("FAIL named user ACL open: errno=%d\n", errno);
		_exit(fd < 0);
	}
	if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
		failed = 1;
	fd = open("/mnt/payload.bin", O_RDONLY);
	if (fd < 0 || ioctl(fd, FS_IOC_FIEMAP, &fm) || !fm.map.fm_mapped_extents) {
		printf("FAIL FIEMAP: errno=%d extents=%u\n", errno, fm.map.fm_mapped_extents);
		failed = 1;
	}
	if (fd >= 0)
		close(fd);
	fd = open("/mnt/new-file", O_WRONLY | O_CREAT, 0600);
	if (fd >= 0 || errno != EROFS) {
		printf("FAIL read-only create: fd=%d errno=%d\n", fd, errno);
		failed = 1;
	}
	if (fd >= 0)
		close(fd);
	if (mount(NULL, "/mnt", NULL, MS_REMOUNT | MS_RDONLY, "cache_strategy=disabled") ||
	    statvfs("/mnt", &vfs) || !(vfs.f_flag & ST_RDONLY)) {
		printf("FAIL remount/statvfs: errno=%d\n", errno);
		failed = 1;
	}
	return failed;
}

int main(void)
{
	FILE *tests;
	char label[64], device[64], options[128], knob[160];
	int failed = 0, count = 0;

	if (getpid() != 1)
		return 1;
	setvbuf(stdout, NULL, _IONBF, 0);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("proc", "/proc", "proc", 0, NULL);
	mount("sysfs", "/sys", "sysfs", 0, NULL);
	tests = fopen("/tests", "r");
	if (!tests) {
		printf("EROFS_BACKPORT_TEST: FAIL (missing tests)\n");
		reboot(RB_POWER_OFF);
		return 1;
	}
	while (fscanf(tests, "%63s %63s %127s", label, device, options) == 3) {
		int ret, i, status;
		pid_t child[2];

		printf("TEST %s %s\n", label, device);
		ret = mount(device, "/mnt", "erofs", MS_RDONLY, options);
		if (!strncmp(label, "reject_", 7)) {
			if (!ret) {
				failed = 1;
				umount("/mnt");
			}
			printf("%s %s\n", ret ? "PASS" : "FAIL", label);
			++count;
			continue;
		}
		if (ret) {
			printf("FAIL mount %s: %s\n", label, strerror(errno));
			failed = 1;
			break;
		}
		ret = check_files() | check_metadata();
		ret |= check_files();
		if (mount(NULL, "/mnt", NULL, MS_REMOUNT | MS_RDONLY, "cache_strategy=readaround"))
			ret = 1;
		snprintf(knob, sizeof(knob), "/sys/fs/erofs/%s/sync_decompress", strrchr(device, '/') + 1);
		write_knob(knob, "2");
		write_knob("/proc/sys/vm/drop_caches", "3");
		for (i = 0; i < 2; ++i) {
			child[i] = fork();
			if (!child[i])
				_exit(check_files());
		}
		write_knob("/proc/sys/vm/drop_caches", "3");
		for (i = 0; i < 2; ++i)
			if (child[i] < 0 || waitpid(child[i], &status, 0) != child[i] ||
			    !WIFEXITED(status) || WEXITSTATUS(status))
				ret = 1;
		write_knob(knob, "1");
		write_knob("/proc/sys/vm/drop_caches", "3");
		ret |= check_files();
		if (umount("/mnt"))
			ret = 1;
		printf("%s %s\n", ret ? "FAIL" : "PASS", label);
		failed |= ret;
		++count;
	}
	fclose(tests);
	printf("EROFS_BACKPORT_TEST: %s (%d images)\n", failed ? "FAIL" : "PASS", count);
	sync();
	reboot(RB_POWER_OFF);
	return failed;
}
