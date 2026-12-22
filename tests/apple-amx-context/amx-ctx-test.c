// SPDX-License-Identifier: GPL-2.0-only
/*
 * Tests for the kernel-managed Apple AMX context (patch 0100,
 * docs/apple-amx-context.md). Run on an M1 or M1 Max booted with apple_amx=on,
 * except "denied", which also runs without it.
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
 *   amx-ctx-test signal S            signal frames carry a live context (record,
 *                                    none, rewritten), then S seconds of timer
 *                                    signals whose handler uses AMX too
 *   amx-ctx-test ptrace              NT_ARM_APPLE_AMX reads and writes a stopped child
 *   amx-ctx-test core-child          dies by SIGABRT with a live context
 *   amx-ctx-test core-check FILE     its core file has the NT_ARM_APPLE_AMX note
 *   amx-ctx-test switch CPU N        cost of a switch with live contexts (N round trips)
 *   amx-ctx-test peak CPU S [amx|neon]  AMX FMA32 and/or NEON FMLA, GFLOP/s on one CPU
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
#include <elf.h>
#include <sys/auxv.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/uio.h>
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

/* ---- signal frames, ptrace, core dumps ---- */

#ifndef APPLE_AMX_MAGIC
#define APPLE_AMX_MAGIC		0x414d5830
#define APPLE_AMX_FLAG_LIVE	0x1
struct apple_amx_state {
	uint32_t flags;
	uint32_t __reserved[3];
	uint8_t rows[IMG];
};
struct apple_amx_context {
	struct _aarch64_ctx head;
	uint32_t __pad[2];
	struct apple_amx_state state;
};
#endif
#ifndef NT_ARM_APPLE_AMX
#define NT_ARM_APPLE_AMX	0x4a0
#endif

/* The frame's AMX record, following extra_context, or NULL. */
static struct apple_amx_context *find_amx(ucontext_t *uc)
{
	struct _aarch64_ctx *h = (struct _aarch64_ctx *)uc->uc_mcontext.__reserved;

	while (h->magic) {
		if (h->magic == APPLE_AMX_MAGIC)
			return (struct apple_amx_context *)h;
		if (h->magic == EXTRA_MAGIC) {
			h = (struct _aarch64_ctx *)(uintptr_t)((struct extra_context *)h)->datap;
			continue;
		}
		h = (struct _aarch64_ctx *)((char *)h + h->size);
	}
	return NULL;
}

static uint8_t *sig_main_img, *sig_h_img, *sig_h_tmp;
static volatile int sig_stable;		/* main's image is fully loaded */
static volatile unsigned long sig_n, sig_rec, sig_rec_bad, sig_norec_bad,
	sig_h_bad, sig_size_bad;
static const uint8_t *volatile sig_swap_to;	/* synchronous test: rewrite the record */

static void on_amx_signal(int sig, siginfo_t *si, void *uc_)
{
	struct apple_amx_context *r = find_amx(uc_);
	int stable = sig_stable;
	unsigned long n = ++sig_n;

	(void)sig;
	(void)si;
	if (r) {
		sig_rec++;
		if (r->head.size != sizeof(*r) || r->state.flags != APPLE_AMX_FLAG_LIVE)
			sig_size_bad++;
		if (stable && memcmp(r->state.rows, sig_main_img, IMG))
			sig_rec_bad++;
		if (sig_swap_to)
			memcpy(r->state.rows, sig_swap_to, IMG);
	} else if (stable) {
		sig_norec_bad++;
	}
	/* The handler's own context; left live every other time. */
	pattern(sig_h_img, n * 77 + 1);
	amx_set();
	load_image(sig_h_img);
	save_image(sig_h_tmp);
	if (memcmp(sig_h_img, sig_h_tmp, IMG))
		sig_h_bad++;
	if (n & 1)
		amx_clr();
}

static int t_signal(double seconds)
{
	struct sigaction sa = { .sa_sigaction = on_amx_signal, .sa_flags = SA_SIGINFO | SA_RESTART };
	struct itimerval it = { { 0, 150 }, { 0, 150 } };
	uint8_t *tmp = buf(), *swap = buf();
	unsigned long checks = 0, bad = 0, n0;
	double end;
	int fail = 0;

	sig_main_img = buf();
	sig_h_img = buf();
	sig_h_tmp = buf();
	sigemptyset(&sa.sa_mask);
	sigaction(SIGALRM, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);

	/* 1: no live context, no record. */
	raise(SIGUSR1);
	if (sig_rec) {
		printf("signal: record without a live context\n");
		fail = 1;
	}

	/* 2: a live context arrives intact; the handler's own does not leak back. */
	pattern(sig_main_img, 0x5157);
	amx_set();
	load_image(sig_main_img);
	sig_stable = 1;
	n0 = sig_rec;
	raise(SIGUSR1);
	if (sig_rec != n0 + 1 || !check_now(sig_main_img)) {
		printf("signal: live context not carried through a handler\n");
		fail = 1;
	}

	/* 3: a handler that rewrites the record changes the context. */
	pattern(swap, 0x5a5a);
	sig_swap_to = swap;
	raise(SIGUSR1);
	sig_swap_to = NULL;
	if (!check_now(swap)) {
		uint8_t *h = buf();
		int i, ms = 0, mp = 0, mh = 0;

		memset(tmp, 0x3c, IMG);
		save_image(tmp);
		pattern(h, 3 * 77 + 1);
		for (i = 0; i < IMG; i++) {
			ms += tmp[i] == swap[i];
			mp += tmp[i] == sig_main_img[i];
			mh += tmp[i] == h[i];
		}
		printf("signal: rewritten record not restored (bytes matching: record %d, "
		       "old image %d, handler's %d of %d)\n", ms, mp, mh, IMG);
		fail = 1;
	}
	load_image(sig_main_img);

	/* 4: timer signals at random points of an AMX loop. */
	setitimer(ITIMER_REAL, &it, NULL);
	end = now() + seconds;
	while (now() < end) {
		save_image(tmp);
		checks++;
		if (memcmp(tmp, sig_main_img, IMG))
			bad++;
	}
	memset(&it, 0, sizeof(it));
	setitimer(ITIMER_REAL, &it, NULL);
	sig_stable = 0;
	amx_clr();

	printf("signal: %lu signals, %lu records, %lu checks: bad image %lu, "
	       "bad record %lu, missing record %lu, bad header %lu, bad handler image %lu; "
	       "AT_MINSIGSTKSZ %lu\n",
	       sig_n, sig_rec, checks, bad, sig_rec_bad, sig_norec_bad, sig_size_bad,
	       sig_h_bad, getauxval(AT_MINSIGSTKSZ));
	if (bad || sig_rec_bad || sig_norec_bad || sig_size_bad || sig_h_bad || sig_n < 100)
		fail = 1;
	printf("%s\n", fail ? "FAIL" : "PASS");
	return fail;
}

static int t_ptrace(void)
{
	struct apple_amx_state *st = aligned_alloc(16, sizeof(*st));
	struct iovec iov = { st, sizeof(*st) };
	uint8_t *p = buf(), *r = buf();
	int status, fail = 0, k;
	pid_t pid;

	pattern(p, 0x7ace);
	pattern(r, 0x7ace + 1);
	for (k = 0; k < 2; k++) {
		pid = fork();
		if (pid == 0) {
			ptrace(PTRACE_TRACEME, 0, NULL, NULL);
			if (k == 1) {
				/* Never used AMX: the regset reads empty. */
				raise(SIGSTOP);
				_exit(0);
			}
			amx_set();
			load_image(p);
			raise(SIGSTOP);
			/* The tracer wrote r. */
			_exit(check_now(r) ? 0 : 1);
		}
		waitpid(pid, &status, 0);
		memset(st, 0xee, sizeof(*st));
		iov.iov_len = sizeof(*st);
		if (ptrace(PTRACE_GETREGSET, pid, (void *)NT_ARM_APPLE_AMX, &iov)) {
			perror("PTRACE_GETREGSET");
			fail = 1;
		} else if (k == 0) {
			if (iov.iov_len != sizeof(*st) || st->flags != APPLE_AMX_FLAG_LIVE ||
			    memcmp(st->rows, p, IMG)) {
				printf("ptrace: regset does not show the live context\n");
				fail = 1;
			}
			memcpy(st->rows, r, IMG);
			if (ptrace(PTRACE_SETREGSET, pid, (void *)NT_ARM_APPLE_AMX, &iov)) {
				perror("PTRACE_SETREGSET");
				fail = 1;
			}
		} else if (st->flags != 0) {
			printf("ptrace: flags %u for a task without a context\n", st->flags);
			fail = 1;
		}
		ptrace(PTRACE_CONT, pid, NULL, NULL);
		waitpid(pid, &status, 0);
		if (!WIFEXITED(status) || WEXITSTATUS(status)) {
			printf("ptrace: child %d status 0x%x\n", k, status);
			fail = 1;
		}
	}
	printf("ptrace: %s\n", fail ? "FAIL" : "PASS");
	return fail;
}

/* Dies by SIGABRT with pattern 0xc0de live, for a core dump. */
static int t_core_child(void)
{
	struct rlimit rl = { RLIM_INFINITY, RLIM_INFINITY };
	uint8_t *p = buf();

	setrlimit(RLIMIT_CORE, &rl);
	pattern(p, 0xc0de);
	amx_set();
	load_image(p);
	printf("core-child pid %d\n", getpid());
	fflush(stdout);
	abort();
}

/* Reads a core file and checks the NT_ARM_APPLE_AMX note. */
static int t_core_check(const char *path)
{
	FILE *f = fopen(path, "rb");
	uint8_t *p = buf(), *core;
	Elf64_Ehdr *eh;
	long len;
	int i, found = 0, good = 0;

	if (!f) {
		perror(path);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	rewind(f);
	core = malloc(len);
	if (!core || fread(core, 1, len, f) != (size_t)len) {
		perror("read");
		return 2;
	}
	fclose(f);
	pattern(p, 0xc0de);
	eh = (Elf64_Ehdr *)core;
	for (i = 0; i < eh->e_phnum; i++) {
		Elf64_Phdr *ph = (Elf64_Phdr *)(core + eh->e_phoff + i * eh->e_phentsize);
		uint8_t *q, *end;

		if (ph->p_type != PT_NOTE)
			continue;
		q = core + ph->p_offset;
		end = q + ph->p_filesz;
		while (q + sizeof(Elf64_Nhdr) <= end) {
			Elf64_Nhdr *nh = (Elf64_Nhdr *)q;
			uint8_t *desc = q + sizeof(*nh) + ((nh->n_namesz + 3) & ~3U);

			if (nh->n_type == NT_ARM_APPLE_AMX) {
				struct apple_amx_state *st = (struct apple_amx_state *)desc;

				found++;
				if (nh->n_descsz == sizeof(*st) &&
				    st->flags == APPLE_AMX_FLAG_LIVE && !memcmp(st->rows, p, IMG))
					good++;
			}
			q = desc + ((nh->n_descsz + 3) & ~3U);
		}
	}
	printf("core: %d AMX notes, %d with the live image\n", found, good);
	printf("%s\n", found == 1 && good == 1 ? "PASS" : "FAIL");
	return !(found == 1 && good == 1);
}

/* ---- benchmarks ---- */

struct pp {
	int cpu, amx, in, out;
	long n;
	uint8_t *img;
};

static void *pp_thread(void *arg)
{
	struct pp *t = arg;
	char c = 0;
	long i;

	pin(t->cpu);
	if (t->amx) {
		amx_set();
		load_image(t->img);
	}
	for (i = 0; i < t->n; i++) {
		if (read(t->in, &c, 1) != 1 || write(t->out, &c, 1) != 1)
			exit(2);
		if (t->amx)
			AMX_OP(LDX, (uint64_t)t->img);	/* use it, so it is restored */
	}
	if (t->amx)
		amx_clr();
	return NULL;
}

/*
 * Two threads on one CPU pass a byte back and forth: two switches a round.
 * With AMX each thread uses its live context after every switch, so each
 * switch saves one context and restores the other (one trap).
 */
static double pingpong(int cpu, int amx, long n)
{
	int a[2], b[2];
	struct pp x, y;
	pthread_t th;
	char c = 1;
	double t0, t;
	long i;

	if (pipe(a) || pipe(b))
		exit(2);
	x = (struct pp){ cpu, amx, a[0], b[1], n, buf() };
	y = (struct pp){ cpu, amx, b[0], a[1], n, buf() };
	pattern(x.img, 1);
	pattern(y.img, 2);
	pthread_create(&th, NULL, pp_thread, &x);
	pin(cpu);
	if (amx) {
		amx_set();
		load_image(y.img);
	}
	t0 = now();
	for (i = 0; i < n; i++) {
		if (write(a[1], &c, 1) != 1 || read(b[0], &c, 1) != 1)
			exit(2);
		if (amx)
			AMX_OP(LDX, (uint64_t)y.img);
	}
	t = now() - t0;
	if (amx)
		amx_clr();
	pthread_join(th, NULL);
	close(a[0]); close(a[1]); close(b[0]); close(b[1]);
	return t / n * 1e9;
}

static int t_switch(int cpu, long n)
{
	double plain, amx;
	int k;

	for (k = 0; k < 3; k++) {
		plain = pingpong(cpu, 0, n);
		amx = pingpong(cpu, 1, n);
		printf("switch cpu %d: round trip %.0f ns without AMX, %.0f ns with; "
		       "%.0f ns more per switch\n", cpu, plain, amx, (amx - plain) / 2);
	}
	return 0;
}

/* Peak multiply-add rate of one core: AMX FMA32 and/or NEON FMLA (fp32). */
static int t_peak(int cpu, double seconds, const char *which)
{
	uint8_t *z = buf();
	unsigned long it = 0, k;
	double t0, t;
	int amx = strcmp(which, "neon") != 0, neon = strcmp(which, "amx") != 0;

	pin(cpu);
	if (!amx)
		goto do_neon;
	memset(z, 0, IMG);
	amx_set();
	load_image(z);
	t0 = now();
	do {
		for (k = 0; k < 1000; k++) {
			/* Four independent 16x16 accumulators: Z rows 0-3 mod 4. */
			AMX_OP(FMA32, 0ULL << 20);
			AMX_OP(FMA32, 1ULL << 20);
			AMX_OP(FMA32, 2ULL << 20);
			AMX_OP(FMA32, 3ULL << 20);
			AMX_OP(FMA32, 0ULL << 20);
			AMX_OP(FMA32, 1ULL << 20);
			AMX_OP(FMA32, 2ULL << 20);
			AMX_OP(FMA32, 3ULL << 20);
		}
		save_image(z);	/* wait for the unit */
		it++;
		t = now() - t0;
	} while (t < seconds);
	amx_clr();
	printf("peak cpu %d: AMX FMA32 %.1f GFLOP/s over %.1f s\n", cpu, it * 8000.0 * 512 / t / 1e9, t);
	if (!neon)
		return 0;
do_neon:

	it = 0;
	t0 = now();
	do {
		__asm__ volatile(
			"fmov v16.4s, #1.0\n fmov v17.4s, #0.5\n"
			"mov x9, #1000\n"
			"1:\n"
			"fmla v0.4s, v16.4s, v17.4s\n fmla v1.4s, v16.4s, v17.4s\n"
			"fmla v2.4s, v16.4s, v17.4s\n fmla v3.4s, v16.4s, v17.4s\n"
			"fmla v4.4s, v16.4s, v17.4s\n fmla v5.4s, v16.4s, v17.4s\n"
			"fmla v6.4s, v16.4s, v17.4s\n fmla v7.4s, v16.4s, v17.4s\n"
			"fmla v8.4s, v16.4s, v17.4s\n fmla v9.4s, v16.4s, v17.4s\n"
			"fmla v10.4s, v16.4s, v17.4s\n fmla v11.4s, v16.4s, v17.4s\n"
			"fmla v12.4s, v16.4s, v17.4s\n fmla v13.4s, v16.4s, v17.4s\n"
			"fmla v14.4s, v16.4s, v17.4s\n fmla v15.4s, v16.4s, v17.4s\n"
			"subs x9, x9, #1\n b.ne 1b\n"
			: : : "x9", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8",
			  "v9", "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "cc");
		it++;
		t = now() - t0;
	} while (t < seconds);
	printf("peak cpu %d: NEON FMLA %.1f GFLOP/s over %.1f s\n", cpu, it * 16000.0 * 8 / t / 1e9, t);
	return 0;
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
	if (!strcmp(m, "signal") && argc == 3)
		return t_signal(atof(argv[2]));
	if (!strcmp(m, "ptrace"))
		return t_ptrace();
	if (!strcmp(m, "core-child"))
		return t_core_child();
	if (!strcmp(m, "core-check") && argc == 3)
		return t_core_check(argv[2]);
	if (!strcmp(m, "switch") && argc == 4)
		return t_switch(atoi(argv[2]), atol(argv[3]));
	if (!strcmp(m, "peak") && (argc == 4 || argc == 5))
		return t_peak(atoi(argv[2]), atof(argv[3]), argc == 5 ? argv[4] : "both");
	fprintf(stderr, "usage: see the comment at the top of %s\n", __FILE__);
	return 2;
}
