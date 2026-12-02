// SPDX-License-Identifier: GPL-2.0-only
/*
 * Short memory bursts: copy for -b ms, sleep for -g ms, for -d seconds.
 * Shows how fast a policy reacts (bandwidth in the first -w ms of a burst
 * against the whole burst) and what bursts cost (vote changes, power).
 *
 *   membursts [-b burst ms] [-g gap ms] [-w window ms] [-d s] [-s MiB] [-c cpu]
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHUNK	(256 * 1024)

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv)
{
	double burst = 5e-3, gap = 50e-3, window = 1e-3, duration = 20, end, t0, t;
	double sum_all = 0, sum_first = 0;
	size_t mib = 256, size, off = 0;
	long bursts = 0;
	char *src, *dst;
	int o, cpu = -1;

	while ((o = getopt(argc, argv, "b:g:w:d:s:c:")) != -1) {
		switch (o) {
		case 'b': burst = atof(optarg) / 1e3; break;
		case 'g': gap = atof(optarg) / 1e3; break;
		case 'w': window = atof(optarg) / 1e3; break;
		case 'd': duration = atof(optarg); break;
		case 's': mib = strtoul(optarg, NULL, 0); break;
		case 'c': cpu = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-b ms] [-g ms] [-w ms] [-d s] [-s MiB] [-c cpu]\n",
				argv[0]);
			return 2;
		}
	}
	if (cpu >= 0) {
		cpu_set_t set;

		CPU_ZERO(&set);
		CPU_SET(cpu, &set);
		sched_setaffinity(0, sizeof(set), &set);
	}
	size = mib * 1024 * 1024;
	src = aligned_alloc(16384, size);
	dst = aligned_alloc(16384, size);
	if (!src || !dst)
		return 1;
	memset(src, 1, size);
	memset(dst, 0, size);

	end = now() + duration;
	while (now() < end) {
		double first_bytes = 0, first_t = 0, bytes = 0;
		struct timespec ts = { 0, (long)(gap * 1e9) };

		t0 = now();
		do {
			memcpy(dst + off, src + off, CHUNK);
			off = (off + CHUNK) % size;
			bytes += 2.0 * CHUNK;
			t = now() - t0;
			if (t <= window || !first_t) {
				first_bytes = bytes;
				first_t = t;
			}
		} while (t < burst);
		sum_all += bytes / t / 1e9;
		sum_first += first_bytes / first_t / 1e9;
		bursts++;
		nanosleep(&ts, NULL);
	}
	printf("membursts burst_ms %.1f gap_ms %.1f bursts %ld burst_mean %.1f first_%.1fms_mean %.1f GB/s\n",
	       burst * 1e3, gap * 1e3, bursts, sum_all / bursts, window * 1e3, sum_first / bursts);
	return 0;
}
