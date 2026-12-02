// SPDX-License-Identifier: GPL-2.0-only
/*
 * STREAM-like copy and triad bandwidth, for the PMP vote policy A/B
 * (docs/pmp-memdemand.md). Not the reference STREAM: same kernels, own
 * timing, threads with optional CPU pinning.
 *
 *   stream [-t threads] [-s MiB per array] [-n reps] [-d seconds] [-c cpus]
 *
 * -c 2,3,4: pin thread i to the i-th CPU of the list (round robin).
 * -d: repeat for that long (for power measurements) instead of -n reps.
 * Prints the best copy and triad GB/s (bytes moved as STREAM counts them)
 * and the mean over all repetitions.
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

struct job {
	int id;
	double copy_best, triad_best, copy_sum, triad_sum;
	int runs;
};

static void *worker(void *arg)
{
	struct job *j = arg;
	size_t lo = n * j->id / nthreads, hi = n * (j->id + 1) / nthreads, i;
	double t0, t, end = 0;
	int r;

	pin(j->id);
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
		t0 = now();
		for (i = lo; i < hi; i++)
			c[i] = a[i];
		pthread_barrier_wait(&bar);
		t = now() - t0;
		if (j->id == 0) {
			double gbs = 2.0 * sizeof(double) * n / t / 1e9;

			j->copy_sum += gbs;
			if (gbs > j->copy_best)
				j->copy_best = gbs;
		}
		pthread_barrier_wait(&bar);
		t0 = now();
		for (i = lo; i < hi; i++)
			a[i] = b[i] + 3.0 * c[i];
		pthread_barrier_wait(&bar);
		t = now() - t0;
		if (j->id == 0) {
			double gbs = 3.0 * sizeof(double) * n / t / 1e9;

			j->triad_sum += gbs;
			if (gbs > j->triad_best)
				j->triad_best = gbs;
			j->runs++;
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
	struct job *jobs;
	pthread_t *th;
	char *tok;
	int o, i;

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
	jobs = calloc(nthreads, sizeof(*jobs));
	th = calloc(nthreads, sizeof(*th));
	pthread_barrier_init(&bar, NULL, nthreads);
	for (i = 0; i < nthreads; i++) {
		jobs[i].id = i;
		pthread_create(&th[i], NULL, worker, &jobs[i]);
	}
	for (i = 0; i < nthreads; i++)
		pthread_join(th[i], NULL);
	printf("stream threads %d MiB %zu runs %d copy_best %.1f triad_best %.1f copy_mean %.1f triad_mean %.1f GB/s\n",
	       nthreads, mib, jobs[0].runs, jobs[0].copy_best, jobs[0].triad_best,
	       jobs[0].copy_sum / jobs[0].runs, jobs[0].triad_sum / jobs[0].runs);
	return 0;
}
