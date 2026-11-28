#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>
#include <time.h>
int main(int argc, char **argv)
{
	long iters = 5000000;
	int cpu = -1;
	if (argc > 1) iters = atol(argv[1]);
	if (argc > 2) cpu = atoi(argv[2]);
	if (cpu >= 0) {
		cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s);
		if (sched_setaffinity(0, sizeof(s), &s)) perror("affinity");
	}
	volatile unsigned long x = 1;
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (long i = 0; i < iters; i++)
		x = x + 1;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double sec = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
	/* 5 dependent adds per iteration -> 5 * iters adds */
	printf("cpu=%d sec=%.3f Msays/s=%.1f (add/s=%.1f)\n", cpu, sec,
	       iters / sec / 1e6, iters * 5 / sec / 1e6);
	return 0;
}
