#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/process_metrics_format.h"
#include "../kernel/user/process_metrics_snapshot.h"

static uint8_t image[OS_PROCESS_METRICS_SNAPSHOT_PAGES * 4096U];

typedef struct {
    uint64_t instance_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
    uint64_t cpu_ticks;
    uint64_t memory_pages;
    uint32_t thread_count;
    uint32_t state;
    uint32_t metric_flags;
    const char *application_id;
    const char *display_name;
} test_row_t;

static size_t make_snapshot(const test_row_t *rows, uint32_t count) {
    memset(image, 0, sizeof(image));
    os_process_metrics_snapshot_v1_t header = {0};
    header.magic = OS_PROCESS_METRICS_SNAPSHOT_MAGIC;
    header.version = OS_PROCESS_METRICS_SNAPSHOT_VERSION;
    header.header_size = sizeof(header);
    header.record_count = count;
    header.generation = 7U;
    header.records_offset = sizeof(header);
    header.cpu_tick_hz = OS_PROCESS_METRICS_CPU_TICK_HZ;
    uint32_t cursor = header.records_offset +
        count * (uint32_t)sizeof(os_process_metrics_record_v1_t);
    header.strings_offset = cursor;
    for (uint32_t i = 0; i < count; ++i) {
        os_process_metrics_record_v1_t record = {0};
        record.instance_id = rows[i].instance_id;
        record.process_group_id = rows[i].process_group_id;
        record.app_entry_id = rows[i].app_entry_id;
        record.cpu_ticks = rows[i].cpu_ticks;
        record.memory_pages = rows[i].memory_pages;
        record.thread_count = rows[i].thread_count;
        record.state = rows[i].state;
        record.metric_flags = rows[i].metric_flags;
        size_t id_length = strlen(rows[i].application_id);
        size_t name_length = strlen(rows[i].display_name);
        record.application_id_offset = cursor;
        record.application_id_length = (uint32_t)id_length;
        memcpy(image + cursor, rows[i].application_id, id_length);
        cursor += (uint32_t)id_length;
        record.display_name_offset = cursor;
        record.display_name_length = (uint32_t)name_length;
        memcpy(image + cursor, rows[i].display_name, name_length);
        cursor += (uint32_t)name_length;
        memcpy(image + header.records_offset +
                   i * sizeof(record), &record, sizeof(record));
    }
    header.strings_size = cursor - header.strings_offset;
    header.total_size = cursor;
    memcpy(image, &header, sizeof(header));
    return header.total_size;
}

static os_process_metrics_snapshot_v1_t load_header(void) {
    os_process_metrics_snapshot_v1_t header;
    memcpy(&header, image, sizeof(header));
    return header;
}

static os_process_metrics_record_v1_t load_record(uint32_t index) {
    os_process_metrics_snapshot_v1_t header = load_header();
    os_process_metrics_record_v1_t record;
    memcpy(&record, image + header.records_offset +
               index * sizeof(record), sizeof(record));
    return record;
}

static void store_header(const os_process_metrics_snapshot_v1_t *header) {
    memcpy(image, header, sizeof(*header));
}

static void store_record(uint32_t index,
                         const os_process_metrics_record_v1_t *record) {
    os_process_metrics_snapshot_v1_t header = load_header();
    memcpy(image + header.records_offset + index * sizeof(*record),
           record, sizeof(*record));
}

static int decode(process_metrics_process_t *out, size_t size,
                  uint64_t generation, uint64_t count) {
    return process_metrics_snapshot_decode(
        image, size, generation, count, OS_PROCESS_METRICS_CPU_TICK_HZ, out);
}

static const test_row_t rows[] = {
    {
        .instance_id = 5U, .process_group_id = 12U,
        .app_entry_id = 8U, .cpu_ticks = 1234U, .memory_pages = 77U,
        .thread_count = 3U, .state = OS_PROCESS_METRICS_STATE_RUNNING,
        .metric_flags = OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID |
                        OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID |
                        OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID,
        .application_id = "org.os.system.task-manager",
        .display_name = "Task Manager",
    },
    {
        /* Installed apps leave names empty for catalog resolution and have no
         * measured metrics yet. */
        .instance_id = 9U, .process_group_id = 21U,
        .app_entry_id = 0x4000000000000001ULL,
        .state = OS_PROCESS_METRICS_STATE_EXITED,
        .application_id = "", .display_name = "",
    },
};

int main(void) {
    process_metrics_process_t decoded[OS_PROCESS_METRICS_RECORD_LIMIT];
    size_t size = make_snapshot(rows, 2U);
    assert(size < sizeof(image));
    assert(decode(decoded, size, 7U, 2U) == 0);
    assert(decoded[0].instance_id == 5U);
    assert(decoded[0].process_group_id == 12U);
    assert(decoded[0].app_entry_id == 8U);
    assert(decoded[0].cpu_ticks == 1234U);
    assert(decoded[0].memory_pages == 77U);
    assert(decoded[0].thread_count == 3U);
    assert(decoded[0].state == OS_PROCESS_METRICS_STATE_RUNNING);
    assert(decoded[0].metric_flags == rows[0].metric_flags);
    assert(strcmp(decoded[0].application_id,
                  "org.os.system.task-manager") == 0);
    assert(strcmp(decoded[0].display_name, "Task Manager") == 0);
    assert(decoded[1].instance_id == 9U);
    assert(decoded[1].metric_flags == 0U);
    assert(decoded[1].state == OS_PROCESS_METRICS_STATE_EXITED);
    assert(decoded[1].application_id[0] == '\0');
    assert(decoded[1].display_name[0] == '\0');
    assert(process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID));
    assert(process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID));
    assert(process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID));

    /* The Task Manager detail line must keep missing data visibly unavailable
     * and must not render zero-valued fields without the corresponding valid
     * bit. */
    char line[80];
    process_metrics_format_line(0U, 0U, 0U, 0U, 0U, line, sizeof(line));
    assert(strcmp(line, "CPU n/a  THR n/a  MEM n/a") == 0);
    process_metrics_format_line(1234U, 3U, 77U, rows[0].metric_flags,
                                OS_PROCESS_METRICS_CPU_TICK_HZ, line,
                                sizeof(line));
    assert(strcmp(line, "CPU 12.34s  THR 3  MEM 308K") == 0);
    process_metrics_format_line(1234U, 0U, 0U,
                                OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID,
                                0U, line, sizeof(line));
    assert(strcmp(line, "CPU n/a  THR n/a  MEM n/a") == 0);
    process_metrics_format_line(0U, 4U, 1024U,
        OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID |
            OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID,
        OS_PROCESS_METRICS_CPU_TICK_HZ, line, sizeof(line));
    assert(strcmp(line, "CPU n/a  THR 4  MEM 4.0M") == 0);

    /* No measured fields at all: the caller must show unavailable markers. */
    test_row_t unavailable[2] = { rows[0], rows[1] };
    unavailable[0].metric_flags = 0U;
    size = make_snapshot(unavailable, 2U);
    assert(decode(decoded, size, 7U, 2U) == 0);
    assert(!process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID));
    assert(!process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID));
    assert(!process_metrics_any_valid(decoded, 2U,
        OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID));

    /* A flag may legitimately be set with a zero measured value. */
    test_row_t zero_valid[1] = { rows[0] };
    zero_valid[0].cpu_ticks = 0U;
    zero_valid[0].metric_flags = OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID;
    size = make_snapshot(zero_valid, 1U);
    assert(decode(decoded, size, 7U, 1U) == 0);
    assert(decoded[0].metric_flags ==
               OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID);
    assert(decoded[0].cpu_ticks == 0U);

    size = make_snapshot(rows, 2U);
    os_process_metrics_snapshot_v1_t header;
    os_process_metrics_record_v1_t record;

    header = load_header(); header.magic ^= 1U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.version = 2U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.total_size -= 1U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.generation = 8U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.record_count = 3U; store_header(&header);
    assert(decode(decoded, size, 7U, 3U) != 0);

    size = make_snapshot(rows, 2U);
    assert(decode(decoded, size, 7U, 3U) != 0);
    assert(decode(decoded, size, 7U, 1U) != 0);
    assert(decode(decoded, size - 1U, 7U, 2U) != 0);
    assert(decode(decoded, size, 0U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.records_offset += 1U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.strings_offset += 4U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.reserved = 1U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.snapshot_flags = 0x80000000U;
    store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header(); header.cpu_tick_hz = 50U; store_header(&header);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U); record.instance_id = 0U; store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U); record.process_group_id = 0U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U); record.app_entry_id = 0U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U); record.state = 3U; store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U); record.metric_flags = 0x80000000U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U);
    record.display_name_length = OS_PROCESS_METRICS_NAME_MAX + 1U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    header = load_header();
    record = load_record(0U);
    record.application_id_offset = header.total_size;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    image[load_record(0U).display_name_offset] = 1U;
    assert(decode(decoded, size, 7U, 2U) != 0);

    /* Zero-length strings still require an in-bounds offset; otherwise the
     * bounds subtraction would underflow. */
    size = make_snapshot(rows, 2U);
    record = load_record(0U);
    record.display_name_offset = 0xffffff00U;
    record.display_name_length = 0U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(0U);
    record.application_id_offset = 0xffffff00U;
    record.application_id_length = 0U;
    store_record(0U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    size = make_snapshot(rows, 2U);
    record = load_record(1U); record.instance_id = 5U;
    store_record(1U, &record);
    assert(decode(decoded, size, 7U, 2U) != 0);

    /* A valid truncated flag is allowed and surfaced to the caller. */
    size = make_snapshot(rows, 2U);
    header = load_header();
    header.snapshot_flags = OS_PROCESS_METRICS_SNAPSHOT_TRUNCATED;
    store_header(&header);
    assert(decode(decoded, size, 7U, 2U) == 0);

    puts("PASS process metrics snapshot decoding and malformed snapshot rejection");
    return 0;
}
