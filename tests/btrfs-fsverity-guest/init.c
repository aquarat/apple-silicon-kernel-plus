// SPDX-License-Identifier: GPL-2.0-only
// Guest /init for the btrfs fs-verity A/B (block size 4K < PAGE_SIZE 16K),
// docs/btrfs-fsverity-partial-folio.md. Mounts /dev/vda (btrfs, 4K
// sectors) with the options in vt.mountopts= on the kernel command line.
// vt.mode=ab (default): writes test files, enables fs-verity (4K Merkle
// blocks), drops the page cache, reads every file back three times,
// compares, and counts "FILE CORRUPTED" lines in the kernel log.
// vt.mode=corrupt-prep / corrupt-read: the negative control (run-vm.sh).
// Prints "RESULT ..." lines on the console and powers off.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fsverity.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned char *buf, *rbuf;

static void fill(unsigned char *p, size_t n, unsigned seed)
{
	unsigned x = seed * 2654435761u + 1;
	for (size_t i = 0; i < n; i++) {
		x = x * 1103515245u + 12345u;
		p[i] = x >> 16;
	}
}

static void wr(const char *path, size_t n, unsigned seed)
{
	fill(buf, n, seed);
	int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	if (fd < 0 || write(fd, buf, n) != (ssize_t)n || fsync(fd) || close(fd))
		printf("RESULT write %s failed: %s\n", path, strerror(errno));
	fd = open(path, O_RDONLY);
	struct fsverity_enable_arg a = { .version = 1,
		.hash_algorithm = FS_VERITY_HASH_ALG_SHA256, .block_size = 4096 };
	if (ioctl(fd, FS_IOC_ENABLE_VERITY, &a))
		printf("RESULT enable verity %s failed: %s\n", path, strerror(errno));
	close(fd);
}

static int rd(const char *path, size_t n, unsigned seed)
{
	fill(buf, n, seed);
	int fd = open(path, O_RDONLY);
	size_t got = 0;
	ssize_t r;
	int err = 0;
	while ((r = read(fd, rbuf + got, n + 65536 - got)) > 0)
		got += r;
	if (r < 0)
		err = errno;
	close(fd);
	int ok = !err && got == n && !memcmp(buf, rbuf, n);
	printf("RESULT file %-28s size %8zu read %s content %s\n", path, n,
	       err ? strerror(err) : "ok", ok ? "ok" : "WRONG");
	return ok;
}

static int count_klog(const char *needle)
{
	static char log[1 << 20];
	int n = klogctl(3, log, sizeof(log) - 1);
	if (n < 0)
		return -1;
	log[n] = 0;
	int c = 0;
	for (char *p = log; (p = strstr(p, needle)); p++)
		c++;
	return c;
}

int main(void)
{
	static const size_t sizes[] = { 5675, 8192, 12288, 16384, 20000, 65536,
					100000, 1000000, 3000001, 8388608 + 4096 };
	const int nsizes = sizeof(sizes) / sizeof(sizes[0]);
	char opts[256] = "";
	char cmdline[1024] = "";
	char path[64];
	int fails = 0;

	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("proc", "/proc", "proc", 0, NULL);
	int cfd = open("/proc/cmdline", O_RDONLY);
	if (cfd >= 0) {
		ssize_t n = read(cfd, cmdline, sizeof(cmdline) - 1);
		if (n > 0)
			cmdline[n] = 0;
		close(cfd);
	}
	char *o = strstr(cmdline, "vt.mountopts=");
	if (o)
		sscanf(o + 13, "%255s", opts);

	FILE *f = fopen("/proc/version", "r");
	if (f) {
		char v[256];
		if (fgets(v, sizeof(v), f))
			printf("RESULT kernel %s", v);
		fclose(f);
	}
	printf("RESULT pagesize %ld mountopts '%s'\n", sysconf(_SC_PAGESIZE), opts);

	char mode[32] = "ab";
	char *m = strstr(cmdline, "vt.mode=");
	if (m)
		sscanf(m + 8, "%31s", mode);
	printf("RESULT mode %s\n", mode);

	mkdir("/mnt", 0755);
	if (mount("/dev/vda", "/mnt", "btrfs", 0, opts[0] ? opts : NULL)) {
		printf("RESULT mount failed: %s\n", strerror(errno));
		goto out;
	}
	buf = malloc(16 << 20);
	rbuf = malloc((16 << 20) + 65536);

	if (!strcmp(mode, "corrupt-prep")) {
		// 12000 bytes: block 0 and 2 pseudo-random, block 1 a marker the
		// host finds in the image and damages. Mounted nodatasum, so only
		// fs-verity can notice.
		fill(buf, 12000, 99);
		for (int i = 0; i < 4096; i += 16)
			memcpy(buf + 4096 + i, "VERITYMARKER#42!", 16);
		int fd = open("/mnt/c", O_CREAT | O_TRUNC | O_WRONLY, 0644);
		if (write(fd, buf, 12000) != 12000 || fsync(fd))
			printf("RESULT write c failed\n");
		close(fd);
		fd = open("/mnt/c", O_RDONLY);
		struct fsverity_enable_arg a = { .version = 1,
			.hash_algorithm = FS_VERITY_HASH_ALG_SHA256, .block_size = 4096 };
		printf("RESULT enable c: %s\n", ioctl(fd, FS_IOC_ENABLE_VERITY, &a) ? strerror(errno) : "ok");
		close(fd);
		umount("/mnt");
		goto out;
	}
	if (!strcmp(mode, "corrupt-read")) {
		int fd = open("/mnt/c", O_RDONLY);
		ssize_t r = pread(fd, rbuf, 12000, 0);
		printf("RESULT corrupt-read whole file: %s\n", r < 0 ? strerror(errno) : "read ok (corruption NOT detected)");
		r = pread(fd, rbuf, 4096, 0);
		printf("RESULT corrupt-read block 0 only: %zd %s\n", r, r < 0 ? strerror(errno) : "");
		close(fd);
		printf("RESULT FILE CORRUPTED lines: %d\n", count_klog("FILE CORRUPTED"));
		umount("/mnt");
		goto out;
	}

	for (int i = 0; i < nsizes; i++) {
		snprintf(path, sizeof(path), "/mnt/f%d", i);
		wr(path, sizes[i], i + 1);
	}
	int before = count_klog("FILE CORRUPTED");
	for (int round = 0; round < 3; round++) {
		sync();
		int dfd = open("/proc/sys/vm/drop_caches", O_WRONLY);
		if (dfd < 0 || write(dfd, "3", 1) != 1)
			printf("RESULT drop_caches failed: %s\n", strerror(errno));
		close(dfd);
		for (int i = 0; i < nsizes; i++) {
			snprintf(path, sizeof(path), "/mnt/f%d", i);
			fails += !rd(path, sizes[i], i + 1);
		}
	}
	int after = count_klog("FILE CORRUPTED");
	printf("RESULT summary: %d read failures, FILE CORRUPTED lines during reads: %d (before reads: %d)\n",
	       fails, after - before, before);

	umount("/mnt");
out:
	fflush(stdout);
	sync();
	reboot(RB_POWER_OFF);
	return 0;
}
