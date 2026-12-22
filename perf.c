// perf.c — frame, CPU and memory figures for --perf
#include "perf.h"
#include "appcontext.h"
#include "render.h"
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#define PERF_INTERVAL_MS 5000.0

/* Module-internal state: the frame hooks sit on the per-frame path and need no
 * context.  Nothing here is allocated. */
static struct {
    bool     enabled;
    bool     first_frame_done;
    double   start_ms, mark_ms;
    double   draw_begin_ms, draw_end_ms;
    /* current reporting interval */
    double   window_ms, window_cpu_ms;
    unsigned frames;
    double   draw_sum, draw_max, present_sum;
    unsigned hits, misses;          /* cache totals when the interval began */
} perf;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

// User plus system time of the whole process, all threads
static double cpu_ms(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0.0;
    return (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000.0 +
           (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1000.0;
}

long perf_parse_kb(const char *line, const char *key) {
    size_t n = strlen(key);
    if (strncmp(line, key, n) != 0 || line[n] != ':') return -1;
    const char *p = line + n + 1;
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    errno = 0;
    long v = strtol(p, NULL, 10);
    return errno ? -1 : v;
}

// Fill out[i] with the value of keys[i] in the file, or -1
static void read_kb(const char *file, const char *const *keys, long *out, int count) {
    for (int i = 0; i < count; i++) out[i] = -1;
    FILE *f = fopen(file, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        for (int i = 0; i < count; i++)
            if (out[i] < 0) out[i] = perf_parse_kb(line, keys[i]);
    }
    fclose(f);
}

static void start_window(double now) {
    size_t bytes;
    perf.window_ms     = now;
    perf.window_cpu_ms = cpu_ms();
    perf.frames        = 0;
    perf.draw_sum = perf.draw_max = perf.present_sum = 0.0;
    render_cache_stats(&perf.hits, &perf.misses, &bytes);
}

static void report(double now) {
    static const char *const status_keys[] = { "VmRSS", "VmHWM" };
    static const char *const mem_keys[]    = { "MemAvailable" };
    long status[2], mem[1];
    read_kb("/proc/self/status", status_keys, status, 2);
    read_kb("/proc/meminfo", mem_keys, mem, 1);

    unsigned hits, misses;
    size_t bytes;
    render_cache_stats(&hits, &misses, &bytes);

    double elapsed = now - perf.window_ms;
    vtree_log("[perf] fps=%.1f draw_ms=%.2f/%.2f present_ms=%.2f cpu=%.1f%% "
              "rss_kb=%ld hwm_kb=%ld avail_kb=%ld txt_hit=%u txt_miss=%u txt_bytes=%zu\n",
              perf.frames * 1000.0 / elapsed,
              perf.draw_sum / perf.frames, perf.draw_max,
              perf.present_sum / perf.frames,
              (cpu_ms() - perf.window_cpu_ms) * 100.0 / elapsed,
              status[0], status[1], mem[0],
              hits - perf.hits, misses - perf.misses, bytes);
}

void perf_enable(void) {
    perf.enabled  = true;
    perf.start_ms = perf.mark_ms = now_ms();
    start_window(perf.start_ms);
}

void perf_draw_begin(void) {
    if (!perf.enabled) return;
    perf.draw_begin_ms = now_ms();
}

void perf_draw_end(void) {
    if (!perf.enabled) return;
    perf.draw_end_ms = now_ms();
}

void perf_present_end(void) {
    if (!perf.enabled) return;
    double now  = now_ms();
    double draw = perf.draw_end_ms - perf.draw_begin_ms;
    perf.frames++;
    perf.draw_sum    += draw;
    perf.present_sum += now - perf.draw_end_ms;
    if (draw > perf.draw_max) perf.draw_max = draw;

    if (!perf.first_frame_done) {
        perf.first_frame_done = true;
        vtree_log("[perf] first frame after %.1f ms\n", now - perf.start_ms);
    }
    if (now - perf.window_ms >= PERF_INTERVAL_MS) {
        report(now);
        start_window(now_ms());    // the report's own time is not counted
    }
}

void perf_mark(const char *what) {
    if (!perf.enabled) return;
    double now = now_ms();
    vtree_log("[perf] %s: +%.1f ms (at %.1f ms)\n", what, now - perf.mark_ms, now - perf.start_ms);
    perf.mark_ms = now_ms();       // the log write is not counted
}
