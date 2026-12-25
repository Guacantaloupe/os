#ifndef OS_ABI_PROCESS_METRICS_H
#define OS_ABI_PROCESS_METRICS_H

#include <stdint.h>

/* Read-only process metrics service used by the immutable Task Manager system
 * app. The kernel installs this endpoint only into a Task Manager instance;
 * possession of the endpoint is necessary but not sufficient: the service also
 * verifies the kernel-reported sender process group belongs to a live Task
 * Manager instance. The endpoint grants metadata reads and termination of
 * App Manager-tracked instances only. It grants no launch, install, file, or
 * arbitrary PID authority. */
#define OS_PROCESS_METRICS_REQUEST_LABEL 0x4F53504D52513121ULL /* OSPMRQ1! */
#define OS_PROCESS_METRICS_REPLY_LABEL   0x4F53504D50523121ULL /* OSPMPR1! */

enum {
    /* data[1]=data[2]=0, no capability. Returns a read-only MemoryObject
     * snapshot described by os_process_metrics_snapshot_v1_t, plus the
     * generation and row count in reply data[1]/data[2]. */
    OS_PROCESS_METRICS_OP_GET_SNAPSHOT = 1,
    /* Terminate one App Manager-tracked instance.
     * data[1]=opaque App Manager instance ID, data[2]=0, no capability.
     * The caller cannot terminate its own instance. STATUS_OK means the
     * termination request was accepted; cleanup may still be in progress. */
    OS_PROCESS_METRICS_OP_TERMINATE_INSTANCE = 2,
};

enum {
    OS_PROCESS_METRICS_STATUS_OK = 0,
    OS_PROCESS_METRICS_STATUS_INVALID = 1,
    OS_PROCESS_METRICS_STATUS_NOT_FOUND = 2,
    OS_PROCESS_METRICS_STATUS_UNAVAILABLE = 3,
    OS_PROCESS_METRICS_STATUS_NOT_AUTHORIZED = 4,
};

#define OS_PROCESS_METRICS_SNAPSHOT_MAGIC 0x31534D50U /* PMS1 */
#define OS_PROCESS_METRICS_SNAPSHOT_VERSION 1U
/* 16 KiB: header + 48 worst-case records (68 bytes) + 2*128 bytes of strings
 * per row stays below this bound. */
#define OS_PROCESS_METRICS_SNAPSHOT_PAGES 4U
#define OS_PROCESS_METRICS_RECORD_LIMIT 48U
#define OS_PROCESS_METRICS_NAME_MAX 128U
/* Scheduler timer rate used to express cpu_ticks in seconds. The kernel
 * asserts it equals KERNEL_CLOCK_TICK_HZ; user code validates the header
 * cpu_tick_hz against this value before displaying CPU time. */
#define OS_PROCESS_METRICS_CPU_TICK_HZ 100U

/* Instance state. The App Manager live instance table retains an exited group
 * only while its driver exit notification is still pending; completed
 * instances otherwise move to its bounded exit history. */
#define OS_PROCESS_METRICS_STATE_RUNNING 1U
#define OS_PROCESS_METRICS_STATE_EXITED 2U

/* Per-record metric_flags. Bits outside this set are invalid. A zero bit means
 * the corresponding value is not available and must not be interpreted as a
 * real zero measurement. */
#define OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID (1U << 0)
#define OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID (1U << 1)
#define OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID (1U << 2)
#define OS_PROCESS_METRICS_RECORD_METRIC_FLAGS_KNOWN \
    (OS_PROCESS_METRICS_RECORD_CPU_TICKS_VALID | \
     OS_PROCESS_METRICS_RECORD_THREAD_COUNT_VALID | \
     OS_PROCESS_METRICS_RECORD_MEMORY_PAGES_VALID)

/* Snapshot header flags. */
#define OS_PROCESS_METRICS_SNAPSHOT_TRUNCATED (1U << 0)
#define OS_PROCESS_METRICS_SNAPSHOT_FLAGS_KNOWN \
    OS_PROCESS_METRICS_SNAPSHOT_TRUNCATED

/* The snapshot lists live App Manager-tracked instances only; kernel threads
 * and the directly booted compositor are not App Manager instances and are not
 * included. Rows may be truncated to OS_PROCESS_METRICS_RECORD_LIMIT; the
 * snapshot TRUNCATED flag then tells the caller that more instances exist.
 *
 * cpu_ticks counts scheduler timer ticks charged to the process group (summed
 * across all of its threads and CPUs). cpu_tick_hz is the tick rate used to
 * convert to seconds; zero means the conversion is unavailable. Thread count
 * and memory pages are sampled while the group is live. memory_pages is the
 * count of present user mappings in the group's address space, including
 * shared MemoryObjects (a shared page can therefore contribute to more than
 * one process); it is not a resident-set or unique-page count. A zero valid
 * bit means the kernel did not measure that field for this snapshot. */
#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t total_size;
    uint32_t record_count;
    uint64_t generation;
    uint32_t records_offset;
    uint32_t strings_offset;
    uint32_t strings_size;
    uint32_t cpu_tick_hz;
    uint32_t snapshot_flags;
    uint32_t reserved;
} os_process_metrics_snapshot_v1_t;

typedef struct {
    uint64_t instance_id;
    uint64_t process_group_id;
    uint64_t app_entry_id;
    uint64_t cpu_ticks;
    uint64_t memory_pages;
    uint32_t thread_count;
    uint32_t state;
    uint32_t metric_flags;
    uint32_t application_id_offset;
    uint32_t application_id_length;
    uint32_t display_name_offset;
    uint32_t display_name_length;
} os_process_metrics_record_v1_t;
#pragma pack(pop)

_Static_assert(sizeof(os_process_metrics_snapshot_v1_t) == 48,
               "process metrics snapshot header layout changed");
_Static_assert(sizeof(os_process_metrics_record_v1_t) == 68,
               "process metrics record layout changed");

/* Record strings are printable ASCII without terminators and are bounded by
 * OS_PROCESS_METRICS_NAME_MAX. Both lengths may be zero when the name is not
 * part of the snapshot (for example an installed app that the caller resolves
 * through the Desktop Session app catalog by app_entry_id). */

#endif
