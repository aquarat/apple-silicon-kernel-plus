// SPDX-License-Identifier: GPL-2.0-only
/*
 * Context-switch cost: two processes bounce a byte over two pipes, as
 * "perf bench sched pipe" does (used when perf is not installed). With
 * -c a,b both are pinned (to one CPU for pure switch cost: -c 2,2).
 *
 *   pipebench [-l loops] [-c cpu,cpu]
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void pin(int cpu)
{
	cpu_set_t set;

	if (cpu < 0)
		return;
	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	sched_setaffinity(0, sizeof(set), &set);
}

int main(int argc, char **argv)
{
	int ab[2], ba[2], o, c0 = -1, c1 = -1;
	long loops = 1000000, i;
	struct timespec t0, t1;
	char b = 0;
	double s;
	pid_t pid;

	while ((o = getopt(argc, argv, "l:c:")) != -1) {
		switch (o) {
		case 'l': loops = atol(optarg); break;
		case 'c': if (sscanf(optarg, "%d,%d", &c0, &c1) != 2) return 2; break;
		default:
			fprintf(stderr, "usage: %s [-l loops] [-c cpu,cpu]\n", argv[0]);
			return 2;
		}
	}
	if (pipe(ab) || pipe(ba))
		return 1;
	pid = fork();
	if (pid < 0)
		return 1;
	if (!pid) {
		pin(c1);
		for (i = 0; i < loops; i++)
			if (read(ab[0], &b, 1) != 1 || write(ba[1], &b, 1) != 1)
				_exit(1);
		_exit(0);
	}
	pin(c0);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (i = 0; i < loops; i++)
		if (write(ab[1], &b, 1) != 1 || read(ba[0], &b, 1) != 1)
			return 1;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	waitpid(pid, NULL, 0);
	s = t1.tv_sec - t0.tv_sec + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
	printf("pipebench loops %ld usecs_per_op %.3f ops_per_sec %.0f\n", loops, s * 1e6 / loops,
	       loops / s);
	return 0;
}
