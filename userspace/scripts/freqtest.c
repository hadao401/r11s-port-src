#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <string.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>

static int perf_open_cycles(int cpu)
{
	struct perf_event_attr a;
	memset(&a, 0, sizeof(a));
	a.type = PERF_TYPE_HARDWARE;
	a.config = PERF_COUNT_HW_CPU_CYCLES;
	a.size = sizeof(a);
	a.disabled = 0;
	a.read_format = 0;
	a.exclude_kernel = 0;
	a.exclude_hv = 1;
	return syscall(__NR_perf_event_open, &a, -1, cpu, -1, 0);
}

int main(int argc, char **argv)
{
	int cpu = argc > 1 ? atoi(argv[1]) : -1;
	cpu_set_t s;
	if (cpu >= 0) { CPU_ZERO(&s); CPU_SET(cpu, &s); sched_setaffinity(0, sizeof(s), &s); }

	int fd = perf_open_cycles(cpu);
	if (fd < 0) { perror("perf_event_open"); return 1; }

	volatile unsigned long x = 1;
	struct timespec t0, t1;
	long long c0, c1;
#include <sys/ioctl.h>
	ioctl(fd, PERF_EVENT_IOC_RESET, 0);
	ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (read(fd, &c0, sizeof(c0)) != sizeof(c0)) { perror("read c0"); }
	for (long i = 0; i < 8000000; i++)
		x = x + 1;
	if (read(fd, &c1, sizeof(c1)) != sizeof(c1)) { perror("read c1"); }
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double sec = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
	printf("cpu=%-2d cycles=%lld sec=%.3f => real_freq=%.1f MHz  (%.2f cyc/iter)\n",
	       cpu, c1 - c0, sec, (c1 - c0) / sec / 1e6, (double)(c1 - c0) / 8e6);
	return 0;
}
