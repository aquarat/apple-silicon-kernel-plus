// SPDX-License-Identifier: GPL-2.0-only
/*
 * STREAM-like copy and triad bandwidth, for the PMP vote policy A/B
 * (docs/pmp-memdemand.md). Same kernels and byte counts as STREAM; threads
 * with optional CPU pinning. Build with -O3 and no -mcpu=native (the
 * Makefile does): that matches the OpenMP reference STREAM on M1; -O2
 * -mcpu=native is ~10 % slower.
 *
 *   stream [-t threads] [-s MiB per array] [-n reps] [-d seconds] [-c cpus]
 *
 * -c 2,3,4: pin thread i to the i-th CPU of the list (round robin).
 * -d: repeat for that long (for power measurements) instead of -n reps.
 *
 * Timing: every thread reads the clock itself right after a common start
 * barrier and right after its own part of the kernel; a repetition takes
 * from the earliest start to the latest end. Prints the best and the mean
 * copy and triad GB/s.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int nthreads = 1, reps = 10, ncpus;
static size_t n;			/* elements per array */
static double *a, *b, *c, duration;
static int cpus[256];
static pthread_barrier_t bar;
static volatile int stop;
static double *t_start, *t_end;		/* per thread, this kernel */

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void pin(int i)
{
	cpu_set_t set;

	if (!ncpus)
		return;
	CPU_ZERO(&set);
	CPU_SET(cpus[i % ncpus], &set);
	sched_setaffinity(0, sizeof(set), &set);
}

/* thread 0, after the end barrier: the kernel's wall time */
static double span(void)
{
	double s = t_start[0], e = t_end[0];
	int i;

	for (i = 1; i < nthreads; i++) {
		if (t_start[i] < s)
			s = t_start[i];
		if (t_end[i] > e)
			e = t_end[i];
	}
	return e - s;
}

struct result {
	double copy_best, triad_best, copy_sum, triad_sum;
	int runs;
};

static struct result res;

static void *worker(void *arg)
{
	int id = (int)(long)arg;
	size_t lo = n * id / nthreads, hi = n * (id + 1) / nthreads, i;
	double end = 0, gbs;
	int r;

	pin(id);
	for (i = lo; i < hi; i++) {
		a[i] = 1.0;
		b[i] = 2.0;
		c[i] = 0.0;
	}
	pthread_barrier_wait(&bar);
	if (duration > 0)
		end = now() + duration;
	for (r = 0; duration > 0 ? !stop : r < reps; r++) {
		pthread_barrier_wait(&bar);
		t_start[id] = now();
		for (i = lo; i < hi; i++)
			c[i] = a[i];
		t_end[id] = now();
		pthread_barrier_wait(&bar);
		if (id == 0) {
			gbs = 2.0 * sizeof(double) * n / span() / 1e9;
			res.copy_sum += gbs;
			if (gbs > res.copy_best)
				res.copy_best = gbs;
		}
		pthread_barrier_wait(&bar);
		t_start[id] = now();
		for (i = lo; i < hi; i++)
			a[i] = b[i] + 3.0 * c[i];
		t_end[id] = now();
		pthread_barrier_wait(&bar);
		if (id == 0) {
			gbs = 3.0 * sizeof(double) * n / span() / 1e9;
			res.triad_sum += gbs;
			if (gbs > res.triad_best)
				res.triad_best = gbs;
			res.runs++;
			if (duration > 0 && now() >= end)
				stop = 1;
		}
		pthread_barrier_wait(&bar);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	size_t mib = 256;
	pthread_t *th;
	char *tok;
	long i;
	int o;

	while ((o = getopt(argc, argv, "t:s:n:d:c:")) != -1) {
		switch (o) {
		case 't': nthreads = atoi(optarg); break;
		case 's': mib = strtoul(optarg, NULL, 0); break;
		case 'n': reps = atoi(optarg); break;
		case 'd': duration = atof(optarg); break;
		case 'c':
			for (tok = strtok(optarg, ","); tok && ncpus < 256; tok = strtok(NULL, ","))
				cpus[ncpus++] = atoi(tok);
			break;
		default:
			fprintf(stderr, "usage: %s [-t threads] [-s MiB] [-n reps] [-d s] [-c cpus]\n",
				argv[0]);
			return 2;
		}
	}
	if (nthreads < 1 || reps < 1 || !mib)
		return 2;
	n = mib * 1024 * 1024 / sizeof(double);
	if (posix_memalign((void **)&a, 16384, n * sizeof(double)) ||
	    posix_memalign((void **)&b, 16384, n * sizeof(double)) ||
	    posix_memalign((void **)&c, 16384, n * sizeof(double)))
		return 1;
	t_start = calloc(nthreads, sizeof(*t_start));
	t_end = calloc(nthreads, sizeof(*t_end));
	th = calloc(nthreads, sizeof(*th));
	if (!t_start || !t_end || !th)
		return 1;
	pthread_barrier_init(&bar, NULL, nthreads);
	for (i = 0; i < nthreads; i++)
		pthread_create(&th[i], NULL, worker, (void *)i);
	for (i = 0; i < nthreads; i++)
		pthread_join(th[i], NULL);
	printf("stream threads %d MiB %zu runs %d copy_best %.1f triad_best %.1f copy_mean %.1f triad_mean %.1f GB/s\n",
	       nthreads, mib, res.runs, res.copy_best, res.triad_best,
	       res.copy_sum / res.runs, res.triad_sum / res.runs);
	return 0;
}
