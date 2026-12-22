// SPDX-License-Identifier: GPL-2.0-only
/*
 * Tests for the kernel-managed Apple AMX context (patch 0100,
 * docs/apple-amx-context.md). Run on an M1 Max booted with apple_amx=on and
 * kvm-arm.mode=none, except "denied", which also runs without them.
 *
 *   amx-ctx-test denied              SET once: prints DENIED (SIGILL, ESR) or ALLOWED
 *   amx-ctx-test image T S           T threads for S seconds: full images survive
 *                                    yields, sleeps, spins and live migration
 *   amx-ctx-test fma T S             T threads for S seconds: FMA32 runs, disturbed,
 *                                    give the same image as an undisturbed run
 *   amx-ctx-test idle N MS CPU       N times: live context, sleep MS ms on CPU, check
 *   amx-ctx-test kill N              N children die with a live context (SIGKILL,
 *                                    SIGILL, SIGSEGV), then the CPUs go idle
 *   amx-ctx-test fork N              fork copies a live context; a new thread starts
 *                                    without one
 *   amx-ctx-test exec                exec discards the context
 *
 * Exit status 0 means pass. No output parsing needed beyond the last line.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <asm/sigcontext.h>

#define IMG	5120

enum { LDX = 0, LDY = 1, STX = 2, STY = 3, LDZ = 4, STZ = 5, FMA32 = 12 };

/* "0%1" turns the register name xN into 0xN; the arithmetic makes it N again. */
#define AMX_OP(op, val)							\
	__asm__ volatile(".word (0x201000 + (%0 << 5) + 0%1 - ((0%1 >> 4) * 6))" \
			 : : "i"(op), "r"((uint64_t)(val)) : "memory")

static inline void amx_set(void)
{
	__asm__ volatile("nop\n\tnop\n\tnop\n\t.word 0x201220" : : : "memory");
}

static inline void amx_clr(void)
{
	__asm__ volatile("nop\n\tnop\n\tnop\n\t.word 0x201221" : : : "memory");
}

static void load_image(const uint8_t *p)
{
	uint64_t i;

	for (i = 0; i < 8; i++, p += 64)
		AMX_OP(LDX, (uint64_t)p | i << 56);
	for (i = 0; i < 8; i++, p += 64)
		AMX_OP(LDY, (uint64_t)p | i << 56);
	for (i = 0; i < 64; i++, p += 64)
		AMX_OP(LDZ, (uint64_t)p | i << 56);
}

static void save_image(uint8_t *p)
{
	uint64_t i;

	for (i = 0; i < 8; i++, p += 64)
		AMX_OP(STX, (uint64_t)p | i << 56);
	for (i = 0; i < 8; i++, p += 64)
		AMX_OP(STY, (uint64_t)p | i << 56);
	for (i = 0; i < 64; i++, p += 64)
		AMX_OP(STZ, (uint64_t)p | i << 56);
	__asm__ volatile("dsb sy" : : : "memory");
}

static uint64_t splitmix(uint64_t *s)
{
	uint64_t z = (*s += 0x9e3779b97f4a7c15ULL);

	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

static void pattern(uint8_t *p, uint64_t seed)
{
	uint64_t s = seed, v;
	int i;

	for (i = 0; i < IMG; i += 8) {
		v = splitmix(&s);
		memcpy(p + i, &v, 8);
	}
}

static uint8_t *buf(void)
{
	uint8_t *p = aligned_alloc(128, IMG);

	if (!p) {
		perror("aligned_alloc");
		exit(2);
	}
	return p;
}

static int ncpu;

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static void pin(int cpu)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	if (sched_setaffinity(0, sizeof(set), &set)) {
		perror("sched_setaffinity");
		exit(2);
	}
}

static void unpin(void)
{
	cpu_set_t set;
	int i;

	CPU_ZERO(&set);
	for (i = 0; i < ncpu; i++)
		CPU_SET(i, &set);
	sched_setaffinity(0, sizeof(set), &set);
}

static void spin_us(long us)
{
	double end = now() + us * 1e-6;

	while (now() < end)
		;
}

/* One random disturbance; returns 1 if it moved the thread. */
static int disturb(uint64_t *s)
{
	uint64_t r = splitmix(s);
	struct timespec ts = { 0, 0 };
	int cpu;

	switch (r % 6) {
	case 0:
		return 0;
	case 1:
		sched_yield();
		return 0;
	case 2:
		ts.tv_nsec = (long)((r >> 8) % 1000) * 1000;
		nanosleep(&ts, NULL);
		return 0;
	case 3:
		spin_us((long)((r >> 8) % 200));
		return 0;
	case 4:
		/* Live migration: the context is saved here and restored there. */
		cpu = (int)((r >> 8) % ncpu);
		pin(cpu);
		return sched_getcpu() == cpu;
	default:
		unpin();
		sched_yield();
		return 0;
	}
}

/* ---- denied ---- */

static sigjmp_buf jb;
static volatile uint64_t got_esr;
static volatile int got_code;

static void on_sigill(int sig, siginfo_t *si, void *uc_)
{
	ucontext_t *uc = uc_;
	struct _aarch64_ctx *h = (struct _aarch64_ctx *)uc->uc_mcontext.__reserved;

	(void)sig;
	got_code = si->si_code;
	while (h->magic) {
		if (h->magic == ESR_MAGIC) {
			got_esr = ((struct esr_context *)h)->esr;
			break;
		}
		h = (struct _aarch64_ctx *)((char *)h + h->size);
	}
	siglongjmp(jb, 1);
}

static int t_denied(void)
{
	struct sigaction sa = { .sa_sigaction = on_sigill, .sa_flags = SA_SIGINFO };

	sigaction(SIGILL, &sa, NULL);
	if (sigsetjmp(jb, 1)) {
		printf("DENIED SIGILL si_code %d esr 0x%llx\n", got_code,
		       (unsigned long long)got_esr);
		return got_esr == 0xfe000003 ? 0 : 1;
	}
	amx_set();
	amx_clr();
	printf("ALLOWED\n");
	return 0;
}

/* ---- image ---- */

struct worker {
	pthread_t th;
	int id;
	double seconds;
	unsigned long rounds, checks, bad, moves;
};

static void *image_worker(void *arg)
{
	struct worker *w = arg;
	uint8_t *a = buf(), *b = buf();
	uint64_t s = 0x1234 + w->id * 0x10001ULL;
	double end = now() + w->seconds;
	int k;

	while (now() < end) {
		pattern(a, splitmix(&s));
		amx_set();
		load_image(a);
		for (k = 0; k < 8; k++) {
			w->moves += disturb(&s);
			memset(b, 0xa5, IMG);
			save_image(b);
			w->checks++;
			if (memcmp(a, b, IMG)) {
				int i = 0;

				while (a[i] == b[i])
					i++;
				if (w->bad++ < 5)
					fprintf(stderr, "thread %d round %lu: image differs from byte %d\n",
						w->id, w->rounds, i);
			}
		}
		amx_clr();
		/* Also leave and come back with no live context. */
		w->moves += disturb(&s);
		w->rounds++;
	}
	return NULL;
}

static int run_workers(int n, double seconds, void *(*fn)(void *), const char *name)
{
	struct worker *w = calloc(n, sizeof(*w));
	unsigned long rounds = 0, checks = 0, bad = 0, moves = 0;
	int i;

	for (i = 0; i < n; i++) {
		w[i].id = i;
		w[i].seconds = seconds;
		pthread_create(&w[i].th, NULL, fn, &w[i]);
	}
	for (i = 0; i < n; i++) {
		pthread_join(w[i].th, NULL);
		rounds += w[i].rounds;
		checks += w[i].checks;
		bad += w[i].bad;
		moves += w[i].moves;
	}
	printf("%s threads %d seconds %.0f rounds %lu checks %lu migrations %lu bad %lu: %s\n",
	       name, n, seconds, rounds, checks, moves, bad, bad ? "FAIL" : "PASS");
	return bad ? 1 : 0;
}

/* ---- fma ---- */

#define FMA_STEPS	256

/* X row 0 and Y row 0 hold small integers as floats, Z starts at zero. */
static void fma_start(uint8_t *img, uint64_t seed)
{
	float *f = (float *)img;
	uint64_t s = seed;
	int i;

	memset(img, 0, IMG);
	for (i = 0; i < 16; i++) {
		f[i] = (float)(splitmix(&s) % 8);		/* X0 */
		f[128 + i] = (float)(splitmix(&s) % 8);	/* Y0 */
	}
}

static void fma_run(uint8_t *out, uint64_t seed, uint64_t *s, unsigned long *moves)
{
	uint8_t *in = buf();
	int k;

	fma_start(in, seed);
	amx_set();
	load_image(in);
	for (k = 0; k < FMA_STEPS; k++) {
		AMX_OP(FMA32, 0);	/* Z += X0 (outer) Y0, 32-bit floats */
		if (s)
			*moves += disturb(s);
	}
	save_image(out);
	amx_clr();
	free(in);
}

static void *fma_worker(void *arg)
{
	struct worker *w = arg;
	uint8_t *ref = buf(), *got = buf(), *start = buf();
	uint64_t s = 0x777 + w->id * 0x10001ULL, seed;
	double end = now() + w->seconds;

	while (now() < end) {
		seed = splitmix(&s);
		/* The reference: undisturbed, on one CPU. */
		pin(sched_getcpu());
		fma_run(ref, seed, NULL, NULL);
		unpin();
		fma_start(start, seed);
		if (!memcmp(ref, start, IMG)) {
			if (w->bad++ < 5)
				fprintf(stderr, "thread %d: FMA32 changed nothing\n", w->id);
			continue;
		}
		fma_run(got, seed, &s, &w->moves);
		w->checks++;
		if (memcmp(ref, got, IMG) && w->bad++ < 5)
			fprintf(stderr, "thread %d round %lu: disturbed result differs\n",
				w->id, w->rounds);
		w->rounds++;
	}
	return NULL;
}

/* ---- idle ---- */

static long idle_usage(int cpu, int state)
{
	char path[128];
	long v = -1;
	FILE *f;

	snprintf(path, sizeof(path),
		 "/sys/devices/system/cpu/cpu%d/cpuidle/state%d/usage", cpu, state);
	f = fopen(path, "r");
	if (f) {
		if (fscanf(f, "%ld", &v) != 1)
			v = -1;
		fclose(f);
	}
	return v;
}

static int t_idle(int n, int ms, int cpu)
{
	uint8_t *a = buf(), *b = buf();
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
	long pd0, pd1;
	int i, bad = 0;

	pin(cpu);
	pd0 = idle_usage(cpu, 1);
	for (i = 0; i < n; i++) {
		pattern(a, 0xabc + i);
		amx_set();
		load_image(a);
		nanosleep(&ts, NULL);
		save_image(b);
		amx_clr();
		if (memcmp(a, b, IMG))
			bad++;
	}
	pd1 = idle_usage(cpu, 1);
	printf("idle cpu %d rounds %d sleep %d ms power-downs %ld bad %d: %s\n",
	       cpu, n, ms, pd1 - pd0, bad, bad || pd1 - pd0 < n / 2 ? "FAIL" : "PASS");
	return bad || pd1 - pd0 < n / 2;
}

/* ---- kill ---- */

static int t_kill(int n)
{
	uint8_t *a = buf();
	struct timespec ts = { 0, 20 * 1000000L };
	int i, status, how[3] = { 0, 0, 0 };

	for (i = 0; i < n; i++) {
		int p[2], kind = i % 3;
		pid_t pid;
		char c;

		if (pipe(p))
			return 2;
		pid = fork();
		if (pid == 0) {
			pin(i % ncpu);
			pattern(a, i);
			amx_set();
			load_image(a);
			if (write(p[1], "x", 1) != 1)
				_exit(3);
			if (kind == 1)
				__asm__ volatile("udf #0");		/* SIGILL, live */
			if (kind == 2) {
				volatile int *volatile nowhere = (int *)16;

				*nowhere = 1;			/* SIGSEGV, live */
			}
			for (;;)
				load_image(a);			/* SIGKILL, live */
		}
		close(p[1]);
		if (read(p[0], &c, 1) != 1)
			return 2;
		close(p[0]);
		if (kind == 0) {
			spin_us(i % 2000);
			kill(pid, SIGKILL);
		}
		waitpid(pid, &status, 0);
		if (WIFSIGNALED(status))
			how[kind]++;
		nanosleep(&ts, NULL);	/* let the CPUs power down */
	}
	printf("kill rounds %d killed %d illegal %d segv %d: %s\n", n, how[0], how[1], how[2],
	       how[0] + how[1] + how[2] == n ? "PASS" : "FAIL");
	return how[0] + how[1] + how[2] != n;
}

/* ---- fork, thread, exec ---- */

static int check_now(const uint8_t *want)
{
	uint8_t *b = buf();
	int ok;

	memset(b, 0x3c, IMG);
	save_image(b);
	ok = !memcmp(want, b, IMG);
	free(b);
	return ok;
}

static void *fresh_thread(void *arg)
{
	uint8_t *c = buf();

	pattern(c, 0xc0ffee);
	amx_set();
	load_image(c);
	sched_yield();
	*(int *)arg = check_now(c);
	amx_clr();
	return NULL;
}

static int t_fork(int n)
{
	uint8_t *a = buf(), *b = buf();
	int i, status, bad = 0;

	for (i = 0; i < n; i++) {
		pthread_t th;
		int tok = 0;
		pid_t pid;

		pattern(a, 0x5000 + i);
		amx_set();
		load_image(a);
		pid = fork();
		if (pid == 0) {
			if (!check_now(a))
				_exit(1);
			pattern(b, 0x6000 + i);
			load_image(b);
			sched_yield();
			_exit(check_now(b) ? 0 : 1);
		}
		waitpid(pid, &status, 0);
		if (!WIFEXITED(status) || WEXITSTATUS(status))
			bad++;
		pthread_create(&th, NULL, fresh_thread, &tok);
		pthread_join(th, NULL);
		if (!tok)
			bad++;
		if (!check_now(a))
			bad++;
		amx_clr();
	}
	printf("fork rounds %d bad %d: %s\n", n, bad, bad ? "FAIL" : "PASS");
	return bad != 0;
}

static int t_exec_child(void)
{
	uint8_t *a = buf();

	pattern(a, 0xe8ec);
	amx_set();
	load_image(a);
	sched_yield();
	if (!check_now(a)) {
		printf("exec: FAIL\n");
		return 1;
	}
	amx_clr();
	printf("exec: PASS\n");
	return 0;
}

static int t_exec(void)
{
	uint8_t *a = buf();

	pattern(a, 0xe8);
	amx_set();
	load_image(a);
	execl("/proc/self/exe", "amx-ctx-test", "exec-child", (char *)NULL);
	perror("execl");
	return 2;
}

int main(int argc, char **argv)
{
	const char *m = argc > 1 ? argv[1] : "";

	setvbuf(stdout, NULL, _IOLBF, 0);
	ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
	if (!strcmp(m, "denied"))
		return t_denied();
	if (!strcmp(m, "image") && argc == 4)
		return run_workers(atoi(argv[2]), atof(argv[3]), image_worker, "image");
	if (!strcmp(m, "fma") && argc == 4)
		return run_workers(atoi(argv[2]), atof(argv[3]), fma_worker, "fma");
	if (!strcmp(m, "idle") && argc == 5)
		return t_idle(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));
	if (!strcmp(m, "kill") && argc == 3)
		return t_kill(atoi(argv[2]));
	if (!strcmp(m, "fork") && argc == 3)
		return t_fork(atoi(argv[2]));
	if (!strcmp(m, "exec"))
		return t_exec();
	if (!strcmp(m, "exec-child"))
		return t_exec_child();
	fprintf(stderr, "usage: see the comment at the top of %s\n", __FILE__);
	return 2;
}
