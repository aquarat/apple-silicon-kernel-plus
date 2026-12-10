// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pointer-chase load latency: one dependent load at a time through a random
 * cyclic permutation of the buffer's 64-byte lines (THP is asked for with
 * MADV_HUGEPAGE so TLB misses stay rare). The chase misses the L1D only
 * about once per load latency, 1-3 times per 1000 cycles: far below
 * apple-cpu-memvote's mpkc (10), so mode=auto's bandwidth rule never sees
 * it, though it spends nearly all its time waiting for DRAM.
 *
 *   chase [-s MiB] [-d seconds] [-c cpu] [-p work]   work: independent integer
 *                                                     ops between loads (default 0)
 * Prints: size_mib, ns_per_load (median of >= 0.25 s windows), p10, p90, loads.
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define LINE 64

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
	size_t mib = 256, n, i;
	double secs = 10, w[4096];
	int o, cpu = -1, work = 0, nw = 0;
	uint64_t seed = 0x9e3779b97f4a7c15ull, loads = 0;
	size_t *perm;
	char *buf;

	while ((o = getopt(argc, argv, "s:d:c:p:")) != -1) {
		switch (o) {
		case 's': mib = strtoul(optarg, NULL, 0); break;
		case 'd': secs = atof(optarg); break;
		case 'c': cpu = atoi(optarg); break;
		case 'p': work = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-s MiB] [-d s] [-c cpu] [-p work]\n", argv[0]);
			return 2;
		}
	}
	if (cpu >= 0) {
		cpu_set_t set;

		CPU_ZERO(&set);
		CPU_SET(cpu, &set);
		sched_setaffinity(0, sizeof(set), &set);
	}
	n = mib * 1024 * 1024 / LINE;
	buf = mmap(NULL, n * LINE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (buf == MAP_FAILED)
		return 1;
	madvise(buf, n * LINE, MADV_HUGEPAGE);
	perm = malloc(n * sizeof(*perm));
	if (!perm)
		return 1;
	for (i = 0; i < n; i++)
		perm[i] = i;
	for (i = n - 1; i > 0; i--) {		/* Fisher-Yates, xorshift */
		size_t j, t;

		seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
		j = seed % (i + 1);
		t = perm[i]; perm[i] = perm[j]; perm[j] = t;
	}
	for (i = 0; i < n; i++)			/* one cycle through every line */
		*(char **)(buf + perm[i] * LINE) = buf + perm[(i + 1) % n] * LINE;
	free(perm);

	{
		char **p = (char **)buf;
		double end = now() + secs, t0 = now();
		uint64_t k = 0, acc = 0;

		while (t0 < end && nw < 4096) {
			double t1;
			uint64_t c;

			for (c = 0; c < 200000; c++) {
				p = (char **)*p;
				if (work) {
					int q;

					for (q = 0; q < work; q++)
						acc = acc * 6364136223846793005ull + (uintptr_t)p;
					p = (char **)((uintptr_t)p ^ (acc & 0));
				}
			}
			k += c;
			t1 = now();
			if (t1 - t0 >= 0.25) {	/* windows of >= 0.25 s */
				w[nw++] = (t1 - t0) * 1e9 / k;
				loads += k;
				k = 0;
				t0 = t1;
			}
		}
		qsort(w, nw, sizeof(*w), cmp);
		printf("size_mib %zu work %d ns_per_load %.1f p10 %.1f p90 %.1f loads %llu windows %d sink %p %llu\n",
		       mib, work, nw ? w[nw / 2] : 0, nw ? w[nw / 10] : 0, nw ? w[nw * 9 / 10] : 0,
		       (unsigned long long)loads, nw, (void *)p, (unsigned long long)acc);
	}
	return 0;
}
