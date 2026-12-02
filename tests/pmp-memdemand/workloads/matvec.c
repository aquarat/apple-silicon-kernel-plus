// SPDX-License-Identifier: GPL-2.0-only
/*
 * A token-generation-like mat-vec on the CPU: y = W x with W rows x cols
 * (default 14336 x 4096, one FFN projection of an 8B model), f32 or f16
 * weights, rows split over threads, repeated like decoding steps. It is
 * memory-bound: every step reads all of W. Reports weight GB/s.
 *
 *   matvec [-t threads] [-r rows] [-k cols] [-f f32|f16] [-n steps | -d s] [-c cpus]
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int nthreads = 4, steps = 50, ncpus, f16;
static size_t rows = 14336, cols = 4096;
static double duration;
static int cpus[256];
static float *wf, *x, *y;
static _Float16 *wh;
static pthread_barrier_t bar;
static volatile int stop;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void *worker(void *arg)
{
	long id = (long)arg;
	size_t lo = rows * id / nthreads, hi = rows * (id + 1) / nthreads, r, k;

	if (ncpus) {
		cpu_set_t set;

		CPU_ZERO(&set);
		CPU_SET(cpus[id % ncpus], &set);
		sched_setaffinity(0, sizeof(set), &set);
	}
	for (r = lo; r < hi; r++)
		for (k = 0; k < cols; k++) {
			if (f16)
				wh[r * cols + k] = (_Float16)((r + k) % 7 * 0.01f);
			else
				wf[r * cols + k] = (r + k) % 7 * 0.01f;
		}
	for (;;) {
		pthread_barrier_wait(&bar);
		if (stop)
			break;
		for (r = lo; r < hi; r++) {
			float acc = 0;

			if (f16)
				for (k = 0; k < cols; k++)
					acc += (float)wh[r * cols + k] * x[k];
			else
				for (k = 0; k < cols; k++)
					acc += wf[r * cols + k] * x[k];
			y[r] = acc;
		}
		pthread_barrier_wait(&bar);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	double t0, t, best = 0, sum = 0, end = 0;
	size_t wbytes;
	pthread_t *th;
	int o, s = 0;
	long i;
	char *tok;

	while ((o = getopt(argc, argv, "t:r:k:f:n:d:c:")) != -1) {
		switch (o) {
		case 't': nthreads = atoi(optarg); break;
		case 'r': rows = strtoul(optarg, NULL, 0); break;
		case 'k': cols = strtoul(optarg, NULL, 0); break;
		case 'f': f16 = !strcmp(optarg, "f16"); break;
		case 'n': steps = atoi(optarg); break;
		case 'd': duration = atof(optarg); break;
		case 'c':
			for (tok = strtok(optarg, ","); tok && ncpus < 256; tok = strtok(NULL, ","))
				cpus[ncpus++] = atoi(tok);
			break;
		default:
			fprintf(stderr, "usage: %s [-t n] [-r rows] [-k cols] [-f f32|f16] [-n steps|-d s] [-c cpus]\n",
				argv[0]);
			return 2;
		}
	}
	if (nthreads < 1 || steps < 1)
		return 2;
	wbytes = rows * cols * (f16 ? sizeof(_Float16) : sizeof(float));
	if (posix_memalign(f16 ? (void **)&wh : (void **)&wf, 16384, wbytes))
		return 1;
	x = calloc(cols, sizeof(*x));
	y = calloc(rows, sizeof(*y));
	th = calloc(nthreads, sizeof(*th));
	for (i = 0; i < (long)cols; i++)
		x[i] = 1.0f / (1 + i % 13);
	pthread_barrier_init(&bar, NULL, nthreads + 1);
	for (i = 0; i < nthreads; i++)
		pthread_create(&th[i], NULL, worker, (void *)i);
	if (duration > 0)
		end = now() + duration;
	for (s = 0; duration > 0 ? now() < end : s < steps; s++) {
		t0 = now();
		pthread_barrier_wait(&bar);	/* go */
		pthread_barrier_wait(&bar);	/* done */
		t = now() - t0;
		sum += wbytes / t / 1e9;
		if (wbytes / t / 1e9 > best)
			best = wbytes / t / 1e9;
	}
	stop = 1;
	pthread_barrier_wait(&bar);
	for (i = 0; i < nthreads; i++)
		pthread_join(th[i], NULL);
	printf("matvec %s rows %zu cols %zu threads %d steps %d best %.1f mean %.1f GB/s (y0 %.3f)\n",
	       f16 ? "f16" : "f32", rows, cols, nthreads, s, best, sum / s, y[0]);
	return 0;
}
