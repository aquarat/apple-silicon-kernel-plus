// SPDX-License-Identifier: GPL-2.0-only
/*
 * One memory-bound thread that moves between clusters: copy continuously,
 * and every -p ms pin to the next CPU of -c (one CPU per cluster, e.g.
 * "2,6,0"). Per CPU it reports the bandwidth in the first -w ms after
 * arriving and over the whole stay: a request that follows the task is in
 * place at once on the new cluster.
 *
 *   migrate -c cpu,cpu,... [-p ms] [-w ms] [-d s] [-s MiB]
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHUNK	(256 * 1024)
#define MAXC	16

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv)
{
	double period = 50e-3, window = 2e-3, duration = 20, end;
	double first[MAXC] = { 0 }, all[MAXC] = { 0 };
	long stays[MAXC] = { 0 };
	size_t mib = 256, size, off = 0;
	int cpus[MAXC], ncpus = 0, o, k = 0, i;
	char *src, *dst, *tok;

	while ((o = getopt(argc, argv, "c:p:w:d:s:")) != -1) {
		switch (o) {
		case 'c':
			for (tok = strtok(optarg, ","); tok && ncpus < MAXC; tok = strtok(NULL, ","))
				cpus[ncpus++] = atoi(tok);
			break;
		case 'p': period = atof(optarg) / 1e3; break;
		case 'w': window = atof(optarg) / 1e3; break;
		case 'd': duration = atof(optarg); break;
		case 's': mib = strtoul(optarg, NULL, 0); break;
		default:
			fprintf(stderr, "usage: %s -c cpus [-p ms] [-w ms] [-d s] [-s MiB]\n", argv[0]);
			return 2;
		}
	}
	if (ncpus < 1)
		return 2;
	size = mib * 1024 * 1024;
	src = aligned_alloc(16384, size);
	dst = aligned_alloc(16384, size);
	if (!src || !dst)
		return 1;
	memset(src, 1, size);
	memset(dst, 0, size);

	end = now() + duration;
	while (now() < end) {
		double t0, t, bytes = 0, first_bytes = 0, first_t = 0;
		cpu_set_t set;

		CPU_ZERO(&set);
		CPU_SET(cpus[k], &set);
		if (sched_setaffinity(0, sizeof(set), &set))
			return 1;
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
		} while (t < period);
		first[k] += first_bytes / first_t / 1e9;
		all[k] += bytes / t / 1e9;
		stays[k]++;
		k = (k + 1) % ncpus;
	}
	printf("migrate period_ms %.1f window_ms %.1f", period * 1e3, window * 1e3);
	for (i = 0; i < ncpus; i++)
		if (stays[i])
			printf(" cpu%d first %.1f stay %.1f", cpus[i], first[i] / stays[i],
			       all[i] / stays[i]);
	printf(" GB/s\n");
	return 0;
}
