#ifndef OS_PROCESS_METRICS_SNAPSHOT_H
#define OS_PROCESS_METRICS_SNAPSHOT_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "abi/process_metrics.h"

typedef struct {
    uint64_t instance_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
    uint64_t cpu_ticks;
    uint64_t memory_pages;
    uint32_t thread_count;
    uint32_t state;
    uint32_t metric_flags;
    char application_id[OS_PROCESS_METRICS_NAME_MAX + 1U];
    char display_name[OS_PROCESS_METRICS_NAME_MAX + 1U];
} process_metrics_process_t;

static inline int process_metrics_name_valid(const uint8_t *text,
                                             uint32_t length) {
    if (!text || length > OS_PROCESS_METRICS_NAME_MAX) return 0;
    for (uint32_t i = 0; i < length; ++i)
        if (text[i] < 0x20U || text[i] > 0x7eU) return 0;
    return 1;
}

/* Decode a complete snapshot that matches the authenticated service reply.
 * The caller publishes output only after this returns success. */
static inline int process_metrics_snapshot_decode(
    const uint8_t *bytes, size_t size, uint64_t generation, uint64_t count,
    uint32_t expected_tick_hz,
    process_metrics_process_t output[OS_PROCESS_METRICS_RECORD_LIMIT]) {
    if (!bytes || !output ||
        size < sizeof(os_process_metrics_snapshot_v1_t) ||
        !generation || count > OS_PROCESS_METRICS_RECORD_LIMIT)
        return -1;
    os_process_metrics_snapshot_v1_t header;
    memcpy(&header, bytes, sizeof(header));
    if (header.magic != OS_PROCESS_METRICS_SNAPSHOT_MAGIC ||
        header.version != OS_PROCESS_METRICS_SNAPSHOT_VERSION ||
        header.header_size != sizeof(header) ||
        header.total_size < sizeof(header) || header.total_size > size ||
        header.record_count != count ||
        header.generation != generation ||
        header.records_offset != sizeof(header) ||
        header.cpu_tick_hz != expected_tick_hz ||
        (header.snapshot_flags & ~OS_PROCESS_METRICS_SNAPSHOT_FLAGS_KNOWN) ||
        header.reserved != 0)
        return -1;
    uint64_t records_end = (uint64_t)header.records_offset +
        (uint64_t)header.record_count * sizeof(os_process_metrics_record_v1_t);
    if (records_end > header.total_size ||
        header.strings_offset != records_end ||
        header.strings_offset > header.total_size ||
        header.strings_size != header.total_size - header.strings_offset)
        return -1;
    memset(output, 0,
           sizeof(*output) * OS_PROCESS_METRICS_RECORD_LIMIT);
    for (uint32_t i = 0; i < header.record_count; ++i) {
        os_process_metrics_record_v1_t record;
        memcpy(&record,
               bytes + header.records_offset +
                   (size_t)i * sizeof(record), sizeof(record));
        if (!record.instance_id || !record.process_group_id ||
            !record.app_entry_id ||
            (record.state != OS_PROCESS_METRICS_STATE_RUNNING &&
             record.state != OS_PROCESS_METRICS_STATE_EXITED) ||
            (record.metric_flags & ~OS_PROCESS_METRICS_RECORD_METRIC_FLAGS_KNOWN) ||
            record.display_name_length > OS_PROCESS_METRICS_NAME_MAX ||
            record.application_id_length > OS_PROCESS_METRICS_NAME_MAX ||
            record.display_name_offset < header.strings_offset ||
            record.application_id_offset < header.strings_offset ||
            record.display_name_offset > header.total_size ||
            record.application_id_offset > header.total_size ||
            record.display_name_length >
                header.total_size - record.display_name_offset ||
            record.application_id_length >
                header.total_size - record.application_id_offset)
            return -1;
        const uint8_t *app_id = bytes + record.application_id_offset;
        const uint8_t *name = bytes + record.display_name_offset;
        if (!process_metrics_name_valid(app_id, record.application_id_length) ||
            !process_metrics_name_valid(name, record.display_name_length))
            return -1;
        for (uint32_t j = 0; j < i; ++j)
            if (output[j].instance_id == record.instance_id) return -1;
        process_metrics_process_t *out = &output[i];
        out->instance_id = record.instance_id;
        out->process_group_id = record.process_group_id;
        out->app_entry_id = record.app_entry_id;
        out->cpu_ticks = record.cpu_ticks;
        out->memory_pages = record.memory_pages;
        out->thread_count = record.thread_count;
        out->state = record.state;
        out->metric_flags = record.metric_flags;
        memcpy(out->application_id, app_id, record.application_id_length);
        memcpy(out->display_name, name, record.display_name_length);
    }
    return 0;
}

/* True when the snapshot reports at least one record whose given metric was
 * actually measured. Used to avoid presenting an unavailable value as zero. */
static inline int process_metrics_any_valid(
    const process_metrics_process_t *records, uint32_t count,
    uint32_t metric_flag) {
    if (!records) return 0;
    for (uint32_t i = 0; i < count; ++i)
        if (records[i].metric_flags & metric_flag) return 1;
    return 0;
}

#endif
