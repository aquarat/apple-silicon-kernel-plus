// SPDX-License-Identifier: GPL-2.0-only
/*
 * A token-generation-like mat-vec on the CPU: y = W x with W rows x cols
 * (default 14336 x 4096, one FFN projection of an 8B model), f16 or f32
 * weights, f32 accumulation, rows split over threads, repeated like decoding
 * steps. Every step reads all of W once (117 MB in f16, more than the
 * system cache), so it is memory-bound like llama.cpp's token generation.
 * Reports weight bytes per second.
 *
 * The inner loops use NEON: f16 with FMLAL (f16 products accumulated in
 * f32, FEAT_FHM, which M1 has), f32 with FMLA, 8 accumulators. A scalar
 * loop with f16 -> f32 conversions is compute-bound on M1 (~10 GB/s).
 *
 *   matvec [-t threads] [-r rows] [-k cols] [-f f16|f32] [-n steps | -d s] [-c cpus]
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static int nthreads = 4, steps = 50, ncpus, f16;
static size_t rows = 14336, cols = 4096;
static double duration;
static int cpus[256];
static float *wf, *xf, *y;
static _Float16 *wh, *xh;
static pthread_barrier_t bar;
static volatile int stop;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static float row_f16(const _Float16 *w, const _Float16 *x, size_t k)
{
	size_t i = 0;
	float acc = 0;
#if defined(__aarch64__) && defined(__ARM_FEATURE_FP16_FML)
	float32x4_t s[8];
	int j;

	for (j = 0; j < 8; j++)
		s[j] = vdupq_n_f32(0);
	for (; i + 32 <= k; i += 32) {
		float16x8_t w0 = vld1q_f16((const float16_t *)w + i);
		float16x8_t w1 = vld1q_f16((const float16_t *)w + i + 8);
		float16x8_t w2 = vld1q_f16((const float16_t *)w + i + 16);
		float16x8_t w3 = vld1q_f16((const float16_t *)w + i + 24);
		float16x8_t x0 = vld1q_f16((const float16_t *)x + i);
		float16x8_t x1 = vld1q_f16((const float16_t *)x + i + 8);
		float16x8_t x2 = vld1q_f16((const float16_t *)x + i + 16);
		float16x8_t x3 = vld1q_f16((const float16_t *)x + i + 24);

		s[0] = vfmlalq_low_f16(s[0], w0, x0);
		s[1] = vfmlalq_high_f16(s[1], w0, x0);
		s[2] = vfmlalq_low_f16(s[2], w1, x1);
		s[3] = vfmlalq_high_f16(s[3], w1, x1);
		s[4] = vfmlalq_low_f16(s[4], w2, x2);
		s[5] = vfmlalq_high_f16(s[5], w2, x2);
		s[6] = vfmlalq_low_f16(s[6], w3, x3);
		s[7] = vfmlalq_high_f16(s[7], w3, x3);
	}
	for (j = 1; j < 8; j++)
		s[0] = vaddq_f32(s[0], s[j]);
	acc = vaddvq_f32(s[0]);
#endif
	for (; i < k; i++)
		acc += (float)w[i] * (float)x[i];
	return acc;
}

static float row_f32(const float *w, const float *x, size_t k)
{
	size_t i = 0;
	float acc = 0;
#if defined(__aarch64__)
	float32x4_t s[8];
	int j;

	for (j = 0; j < 8; j++)
		s[j] = vdupq_n_f32(0);
	for (; i + 32 <= k; i += 32)
		for (j = 0; j < 8; j++)
			s[j] = vfmaq_f32(s[j], vld1q_f32(w + i + 4 * j), vld1q_f32(x + i + 4 * j));
	for (j = 1; j < 8; j++)
		s[0] = vaddq_f32(s[0], s[j]);
	acc = vaddvq_f32(s[0]);
#endif
	for (; i < k; i++)
		acc += w[i] * x[i];
	return acc;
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
	/* first touch by the thread that reads the rows */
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
		for (r = lo; r < hi; r++)
			y[r] = f16 ? row_f16(wh + r * cols, xh, cols) : row_f32(wf + r * cols, xf, cols);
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
			fprintf(stderr, "usage: %s [-t n] [-r rows] [-k cols] [-f f16|f32] [-n steps|-d s] [-c cpus]\n",
				argv[0]);
			return 2;
		}
	}
	if (nthreads < 1 || steps < 1)
		return 2;
	wbytes = rows * cols * (f16 ? sizeof(_Float16) : sizeof(float));
	if (posix_memalign(f16 ? (void **)&wh : (void **)&wf, 16384, wbytes))
		return 1;
	xf = calloc(cols, sizeof(*xf));
	xh = calloc(cols, sizeof(*xh));
	y = calloc(rows, sizeof(*y));
	th = calloc(nthreads, sizeof(*th));
	if (!xf || !xh || !y || !th)
		return 1;
	for (i = 0; i < (long)cols; i++) {
		xf[i] = 1.0f / (1 + i % 13);
		xh[i] = (_Float16)xf[i];
	}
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
