#ifndef OS_PROCESS_METRICS_FORMAT_H
#define OS_PROCESS_METRICS_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "abi/process_metrics.h"

/* Format per-process metrics for the Task Manager detail line. A metric whose
 * valid bit is clear is always shown as the literal "n/a"; no placeholder or
 * inferred value is ever presented as a measurement. */
static inline void process_metrics_format_cpu(uint64_t ticks, uint32_t flags,
                                              uint32_t tick_hz, char *output,
                                              size_t capacity) {
    if (!output || !capacity) return;
    if ((flags & OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID) && tick_hz) {
        uint64_t hz = tick_hz;
        snprintf(output, capacity, "%lu.%02lus",
                 (unsigned long)(ticks / hz),
                 (unsigned long)((ticks % hz) * 100U / hz));
    } else {
        snprintf(output, capacity, "n/a");
    }
}

static inline void process_metrics_format_threads(uint32_t threads,
                                                  uint32_t flags,
                                                  char *output,
                                                  size_t capacity) {
    if (!output || !capacity) return;
    if (flags & OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID)
        snprintf(output, capacity, "%u", threads);
    else
        snprintf(output, capacity, "n/a");
}

static inline void process_metrics_format_memory(uint64_t pages,
                                                 uint32_t flags, char *output,
                                                 size_t capacity) {
    if (!output || !capacity) return;
    if (flags & OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID) {
        uint64_t kib = pages * 4U;
        if (kib >= 1024U)
            snprintf(output, capacity, "%lu.%luM",
                     (unsigned long)(kib / 1024U),
                     (unsigned long)((kib % 1024U) * 10U / 1024U));
        else
            snprintf(output, capacity, "%luK", (unsigned long)kib);
    } else {
        snprintf(output, capacity, "n/a");
    }
}

static inline void process_metrics_format_line(uint64_t ticks,
                                               uint32_t threads,
                                               uint64_t pages, uint32_t flags,
                                               uint32_t tick_hz, char *output,
                                               size_t capacity) {
    if (!output || !capacity) return;
    char cpu[24], thread_text[16], memory[24];
    process_metrics_format_cpu(ticks, flags, tick_hz, cpu, sizeof(cpu));
    process_metrics_format_threads(threads, flags, thread_text,
                                   sizeof(thread_text));
    process_metrics_format_memory(pages, flags, memory, sizeof(memory));
    snprintf(output, capacity, "CPU %s  THR %s  MEM %s",
             cpu, thread_text, memory);
}

#endif
