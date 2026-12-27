#ifndef OS_ABI_WINDOWS_DRIVER_IO_H
#define OS_ABI_WINDOWS_DRIVER_IO_H

#include <stdint.h>

/* Capability-authorized RPC protocol for one Windows DBT runner. The endpoint
 * capability names the driver; sender_group_id identifies the calling app.
 * Bulk buffered-IOCTL data travels in one read/write MemoryObject capability.
 * Request data[0] is (key << 32) | operation, data[1] is the IOCTL code, and
 * data[2] is (input_bytes << 32) | output_bytes. READ uses only output_bytes
 * and WRITE uses only input_bytes, with data[1] zero; both carry the
 * SystemBuffer in one read/write MemoryObject capability for nonzero lengths.
 * QUERY_INFORMATION uses data[1] as FileInformationClass and output_bytes as
 * its output length, with a read/write MemoryObject capability. QUERY, OPEN,
 * and CLOSE require data[1] and data[2] to be zero. OPEN uses a device index as
 * key and returns a per-caller session token there; CLOSE, QUERY_INFORMATION,
 * READ, WRITE, and DEVICE_CONTROL use that token. For regular replies data[1] packs
 * dispatch NTSTATUS in its high word and IoStatus.Status in its low word,
 * while data[2] is the full Information value. QUERY replies put device count
 * in data[1] and device type/characteristics in the low/high words of data[2]. */
#define OS_WINDOWS_DRIVER_IO_LABEL 0x4F53445249563131ULL
#define OS_WINDOWS_DRIVER_IO_BUFFER_MAX (1024U * 1024U)

typedef enum {
    OS_WINDOWS_DRIVER_IO_QUERY_DEVICE = 1,
    OS_WINDOWS_DRIVER_IO_OPEN = 2,
    OS_WINDOWS_DRIVER_IO_CLOSE = 3,
    OS_WINDOWS_DRIVER_IO_DEVICE_CONTROL = 4,
    OS_WINDOWS_DRIVER_IO_READ = 5,
    OS_WINDOWS_DRIVER_IO_WRITE = 6,
    OS_WINDOWS_DRIVER_IO_QUERY_INFORMATION = 7,
    /* Test RPC extension (not a Windows user-mode API): open a device via a
     * symbolic link (\DosDevices\...) or a direct device object name
     * (\Device\...) in the runner's bounded sandbox namespace. Request:
     * data[0] = (0 << 32) | OS_WINDOWS_DRIVER_IO_OPEN_NAMED, data[1] = 0,
     * data[2] = UTF-16LE name byte length (even, 2..256), carrying one
     * read/write MemoryObject capability (cap_rights = CAP_READ|CAP_WRITE).
     * Replies use OS_WINDOWS_DRIVER_IO_OPEN format: data[0] has operation OPEN
     * and value token on success (key 0 on error), data[1] packed statuses,
     * data[2] Information. */
    OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8,
} os_windows_driver_io_operation_t;

static inline uint64_t os_windows_driver_io_request_key(
    uint32_t operation, uint32_t key) {
    return ((uint64_t)key << 32U) | operation;
}

static inline uint32_t os_windows_driver_io_request_operation(
    uint64_t key) {
    return (uint32_t)key;
}

static inline uint32_t os_windows_driver_io_request_value(uint64_t key) {
    return (uint32_t)(key >> 32U);
}

static inline uint64_t os_windows_driver_io_pack_lengths(
    uint32_t input_bytes, uint32_t output_bytes) {
    return ((uint64_t)input_bytes << 32U) | output_bytes;
}

static inline uint32_t os_windows_driver_io_input_bytes(uint64_t lengths) {
    return (uint32_t)(lengths >> 32U);
}

static inline uint32_t os_windows_driver_io_output_bytes(uint64_t lengths) {
    return (uint32_t)lengths;
}

static inline int32_t os_windows_driver_io_dispatch_status(uint64_t statuses) {
    return (int32_t)(uint32_t)(statuses >> 32U);
}

static inline int32_t os_windows_driver_io_status(uint64_t statuses) {
    return (int32_t)(uint32_t)statuses;
}

#endif
