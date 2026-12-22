#ifndef PERF_H
#define PERF_H

/* Performance logging for --perf.  Until perf_enable() is called every other
 * function returns at once.  Lines go through vtree_log(), so debug logging has
 * to be on as well.  Main thread only. */

/* Start measuring; times in the log are counted from this call. */
void perf_enable(void);

/* Around each frame: before the first draw call, before the present and after
 * it.  perf_present_end() logs the time to the first frame and, every 5 s, one
 * summary line (frame rate, draw and present time, CPU, memory, text cache). */
void perf_draw_begin(void);
void perf_draw_end(void);
void perf_present_end(void);

/* Log a named point with the time since the previous perf_mark(), so a pair of
 * marks around an operation gives its duration. */
void perf_mark(const char *what);

/* The value of a "Key:   1234 kB" line of /proc/self/status or /proc/meminfo,
 * or -1 if line is not for key or has no number. */
long perf_parse_kb(const char *line, const char *key);

#endif /* PERF_H */
