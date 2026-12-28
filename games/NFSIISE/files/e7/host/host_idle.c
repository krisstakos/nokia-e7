/* nfs_idle() for the host reference build: the race loop calls it while it waits for the next
 * game tick. Sleeping (instead of spinning) makes the game thread's CPU time per frame the real
 * cost of the game code, which is what bench.sh measures. */
#include <unistd.h>
void nfs_idle(void) { usleep(2000); }

/* the game's force-feedback jolts (optimize.py pass "ff"; the phone sends them to its vibra):
 * NFS_FF_LOG=1 prints them, for checking which hits produce what */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
void e7_ff_jolt(int32_t dir, int32_t ms, int32_t mag)
{
	static int log = -1;
	if (log < 0)
		log = getenv("NFS_FF_LOG") != NULL;
	if (log)
	{
		struct timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		fprintf(stderr, "ff_jolt %ld.%03ld dir=%d ms=%d mag=%d\n", (long)t.tv_sec, t.tv_nsec / 1000000, (int)dir, (int)ms, (int)mag);
	}
}
