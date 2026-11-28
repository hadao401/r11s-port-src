#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#define BUFSZ (256 * 1024)

static volatile int stop;
static volatile unsigned long bad;

static unsigned long mix(unsigned long h, unsigned long v)
{
	h ^= v; h *= 0x100000001b3UL; h ^= h >> 29; h *= 0x9e3779b97f4a7c15UL;
	return h ^ (h >> 32);
}

static void *worker(void *arg)
{
	long id = (long)arg;
	cpu_set_t s;
	unsigned long *buf = malloc(BUFSZ);
	unsigned long ref, iters = 0;
	int i;

	CPU_ZERO(&s); CPU_SET(id, &s); sched_setaffinity(0, sizeof(s), &s);

	for (;;) {
		/* deterministic data-dependent workload with verifiable checksum */
		{
			unsigned long ref = 0x9e3779b97f4a7c15UL;
			unsigned long got = 0x9e3779b97f4a7c15UL;
			int n = BUFSZ / sizeof(*buf);

			for (i = 0; i < n; i++)
				buf[i] = mix(0x9e3779b97f4a7c15UL,
					     (unsigned long)i + iters);
			/* expected chain over the *computed* values */
			for (i = 0; i < n; i++)
				ref = mix(ref, mix(0x9e3779b97f4a7c15UL,
						   (unsigned long)i + iters));
			/* actual chain read back from memory */
			for (i = 0; i < n; i++)
				got = mix(got, buf[i]);
			if (got != ref)
				bad++;
		}
		iters++;
		if (stop)
			break;
	}
	free(buf);
	return NULL;
}

int main(int argc, char **argv)
{
	int secs = argc > 1 ? atoi(argv[1]) : 30;
	pthread_t th[8];
	int ncpu = sysconf(_SC_NPROCESSORS_ONLN), i;

	if (ncpu > 8) ncpu = 8;
	for (i = 0; i < ncpu; i++)
		pthread_create(&th[i], NULL, worker, (void *)(long)i);
	sleep(secs);
	stop = 1;
	for (i = 0; i < ncpu; i++)
		pthread_join(th[i], NULL);
	printf("stress %ds on %d cpus: mismatches=%lu -> %s\n", secs, ncpu, bad,
	       bad ? "CORRUPTION DETECTED" : "clean");
	return bad ? 1 : 0;
}
