/* E7 thread diagnostics (e7/e7_diag.cpp). */
#ifndef E7_DIAG_H
#define E7_DIAG_H
#ifdef __cplusplus
extern "C" {
#endif
unsigned long e7ThreadId(void);
/* this thread's Symbian priority from an N64 OSPri (e7_diag.cpp) */
void e7ThreadPriority(int n64pri);
/* VFP RunFast for the calling thread; e7RunFast = 0 (ieee.on): leave IEEE mode */
extern int e7RunFast;
void e7FpRunFast(void);
/* name this thread in perf.log's CPU line */
void e7CpuRegister(const char *name);
/* "cpu: render 61% game 14% ...": each thread's share since the last call */
void e7CpuReport(char *buf, int len);
/* sample.on: where every registered thread runs (samples.bin, e7/prof/samples.py) */
void e7SamplerStart(void);
/* the speed test, part of sample.on: 0 normal, 1 glFinish before the swap,
 * 2 an 80x45 corner instead of the full picture, 3 no draw calls; -1 = off.
 * Called at every perf.log report; returns the mode for the next stretch. */
extern volatile int e7TestMode;
int e7TestNext(void);
void e7SystemCpuReport(char *buf, int len);
/* CPU time of the calling thread, in us */
unsigned e7ThreadCpuUs(void);
void e7DumpThread(unsigned long tid, const char *name);
#ifdef __cplusplus
}
#endif
#endif
