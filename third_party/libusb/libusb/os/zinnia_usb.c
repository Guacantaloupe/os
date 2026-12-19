/* Zinnia OS backend for upstream libusb 1.0.29.
 *
 * USB controller authority stays in the CherryUSB Ring 3 service. This
 * backend passes bounded MemoryObjects over the process's explicit USB
 * capability endpoint and never opens host OS usbfs/sysfs nodes. */
#include "libusbi.h"
#include "zinnia_usb.h"

#include "linux_ipc.h"
#include "usb_host.h"

#include <pthread.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define ZINNIA_DEVICE_LIST_BYTES \
    (OS_USB_HOST_MAX_DEVICES * sizeof(os_usb_host_device_v1_t))
#define ZINNIA_CONFIG_MAX OS_USB_HOST_MAX_CONFIG_DESCRIPTOR
#define ZINNIA_MEMOBJ_MAP_BASE OS_LINUX_MEMOBJ_MAP_BASE

typedef struct {
    uint64_t session_id;
    uint16_t config_length;
    uint8_t descriptor[18];
} zinnia_device_priv_t;

typedef struct {
    uint32_t claimed_interfaces;
} zinnia_handle_priv_t;

typedef struct {
    volatile uint32_t completed;
    int result;
    int transferred;
} zinnia_transfer_priv_t;

typedef struct {
    struct usbi_transfer *itransfer;
    struct libusb_transfer *transfer;
    uint8_t *buffer;
    uint32_t length;
    uint32_t timeout_ms;
    uint32_t interface_number;
    uint32_t transfer_type;
    uint64_t session_id;
} zinnia_transfer_worker_t;

static uint32_t zinnia_endpoint_capability = UINT32_MAX;
static uint32_t zinnia_memory_broker_capability = UINT32_MAX;
static volatile uint32_t zinnia_service_lock;

static long zinnia_syscall2(long number, long arg1, long arg2) {
    long result;
    __asm__ volatile("syscall" : "=a"(result)
                     : "a"(number), "D"(arg1), "S"(arg2)
                     : "rcx", "r11", "memory");
    return result;
}

static long zinnia_syscall3(long number, long arg1, long arg2, long arg3) {
    long result;
    __asm__ volatile("syscall" : "=a"(result)
                     : "a"(number), "D"(arg1), "S"(arg2), "d"(arg3)
                     : "rcx", "r11", "memory");
    return result;
}

static void zinnia_lock(void) {
    while (__atomic_test_and_set(&zinnia_service_lock, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&zinnia_service_lock, __ATOMIC_RELAXED))
            __asm__ volatile("pause");
    }
}

static void zinnia_unlock(void) {
    __atomic_clear(&zinnia_service_lock, __ATOMIC_RELEASE);
}

static int zinnia_error_from_status(uint64_t status) {
    switch (status) {
    case OS_USB_HOST_STATUS_OK: return LIBUSB_SUCCESS;
    case OS_USB_HOST_STATUS_NO_DEVICE: return LIBUSB_ERROR_NO_DEVICE;
    case OS_USB_HOST_STATUS_BUSY: return LIBUSB_ERROR_BUSY;
    case OS_USB_HOST_STATUS_NOT_SUPPORTED: return LIBUSB_ERROR_NOT_SUPPORTED;
    case OS_USB_HOST_STATUS_TOO_LARGE: return LIBUSB_ERROR_INVALID_PARAM;
    case OS_USB_HOST_STATUS_IO_ERROR: return LIBUSB_ERROR_IO;
    case OS_USB_HOST_STATUS_INVALID: return LIBUSB_ERROR_INVALID_PARAM;
    default: return LIBUSB_ERROR_OTHER;
    }
}

/* One serialized endpoint call. The MemoryObject remains in the client so
 * the reply payload can be read after the service drops its received cap. */
static int zinnia_service_call(uint32_t operation, uint64_t arg1,
                              uint64_t arg2, void *buffer, size_t length,
                              uint8_t capability_rights, int output,
                              uint32_t timeout_ms, uint64_t *transferred,
                              uint64_t *value) {
    int result = LIBUSB_ERROR_ACCESS;
    int32_t memobj = -1;
    int mapped = 0;
    uint32_t pages = 0;
    ipc_msg_t request = {0};
    if (transferred) *transferred = 0;
    if (value) *value = 0;
    if (zinnia_endpoint_capability >= OS_LINUX_CAP_HANDLE_LIMIT ||
        zinnia_memory_broker_capability >= OS_LINUX_CAP_HANDLE_LIMIT)
        return LIBUSB_ERROR_ACCESS;
    if (length > OS_USB_HOST_MAX_TRANSFER_BYTES + 8U ||
        (length && !buffer))
        return LIBUSB_ERROR_INVALID_PARAM;

    zinnia_lock();
    if (length) {
        pages = (uint32_t)((length + 4095U) / 4096U);
        if (!pages || pages > OS_USB_HOST_MEMORY_QUOTA_PAGES) {
            result = LIBUSB_ERROR_INVALID_PARAM;
            goto done;
        }
        long handle = zinnia_syscall2(
            OS_LINUX_SYS_MEMOBJ_CREATE,
            zinnia_memory_broker_capability, pages);
        if (handle < 0 || handle >= OS_LINUX_CAP_HANDLE_LIMIT) {
            result = LIBUSB_ERROR_NO_MEM;
            goto done;
        }
        memobj = (int32_t)handle;
        if (zinnia_syscall3(OS_LINUX_SYS_MEMOBJ_MAP, memobj,
                            ZINNIA_MEMOBJ_MAP_BASE,
                            OS_LINUX_MEMOBJ_MAP_WRITE) != 0) {
            result = LIBUSB_ERROR_IO;
            goto revoke;
        }
        mapped = 1;
        if (output)
            memset((void *)(uintptr_t)ZINNIA_MEMOBJ_MAP_BASE, 0, length);
        else
            memcpy((void *)(uintptr_t)ZINNIA_MEMOBJ_MAP_BASE, buffer, length);
        if (zinnia_syscall3(OS_LINUX_SYS_MEMOBJ_UNMAP, memobj,
                            ZINNIA_MEMOBJ_MAP_BASE, 0) != 0) {
            mapped = 0;
            result = LIBUSB_ERROR_IO;
            goto revoke;
        }
        mapped = 0;
    }

    request.label = OS_USB_HOST_REQUEST_LABEL;
    request.data[0] = operation;
    request.data[1] = arg1;
    request.data[2] = arg2;
    request.cap_handle = memobj;
    request.cap_rights = length ? capability_rights : 0;
    request.cap_flags = length ? OS_LINUX_IPC_CAP_PRESENT : 0;
    long call_result = zinnia_syscall3(
        OS_LINUX_SYS_ENDPOINT_CALL_TIMEOUT, zinnia_endpoint_capability,
        (long)(uintptr_t)&request,
        timeout_ms ? timeout_ms : OS_LINUX_ENDPOINT_CALL_TIMEOUT_MAX_TICKS);
    if (call_result != 0) {
        result = call_result == -110 ? LIBUSB_ERROR_TIMEOUT
                                     : LIBUSB_ERROR_NO_DEVICE;
        goto revoke;
    }
    if (request.label != OS_USB_HOST_REPLY_LABEL) {
        result = LIBUSB_ERROR_IO;
        goto revoke;
    }
    result = zinnia_error_from_status(request.data[0]);
    if (result != LIBUSB_SUCCESS) goto revoke;
    if (transferred) *transferred = request.data[1];
    if (value) *value = request.data[2];
    if ((output || operation == OS_USB_HOST_OP_CONTROL_READ) && length &&
        (request.data[1] || operation == OS_USB_HOST_OP_ENUMERATE)) {
        if (zinnia_syscall3(OS_LINUX_SYS_MEMOBJ_MAP, memobj,
                            ZINNIA_MEMOBJ_MAP_BASE, 0) != 0) {
            result = LIBUSB_ERROR_IO;
            goto revoke;
        }
        mapped = 1;
        size_t copy_length = length;
        if (operation == OS_USB_HOST_OP_CONTROL_READ) {
            size_t control_bytes = (size_t)request.data[1] + 8U;
            if (control_bytes < copy_length) copy_length = control_bytes;
        } else if (request.data[1] < copy_length && operation !=
                   OS_USB_HOST_OP_ENUMERATE) {
            copy_length = (size_t)request.data[1];
        }
        memcpy(buffer, (const void *)(uintptr_t)ZINNIA_MEMOBJ_MAP_BASE,
               copy_length);
        if (zinnia_syscall3(OS_LINUX_SYS_MEMOBJ_UNMAP, memobj,
                            ZINNIA_MEMOBJ_MAP_BASE, 0) != 0) {
            mapped = 0;
            result = LIBUSB_ERROR_IO;
            goto revoke;
        }
        mapped = 0;
    }

revoke:
    if (mapped)
        (void)zinnia_syscall3(OS_LINUX_SYS_MEMOBJ_UNMAP, memobj,
                              ZINNIA_MEMOBJ_MAP_BASE, 0);
    if (memobj >= 0)
        (void)zinnia_syscall2(OS_LINUX_SYS_CAP_REVOKE, memobj,
                              OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE |
                                  OS_LINUX_CAP_GRANT);
done:
    zinnia_unlock();
    return result;
}

int libusb_os_set_service_capabilities(uint32_t endpoint_capability,
                                       uint32_t memory_broker_capability) {
    if (endpoint_capability >= OS_LINUX_CAP_HANDLE_LIMIT ||
        memory_broker_capability >= OS_LINUX_CAP_HANDLE_LIMIT ||
        endpoint_capability == memory_broker_capability)
        return LIBUSB_ERROR_INVALID_PARAM;
    zinnia_endpoint_capability = endpoint_capability;
    zinnia_memory_broker_capability = memory_broker_capability;
    return LIBUSB_SUCCESS;
}

static int zinnia_init(struct libusb_context *ctx) {
    UNUSED(ctx);
    return LIBUSB_SUCCESS;
}

static void zinnia_exit(struct libusb_context *ctx) {
    UNUSED(ctx);
}

static int zinnia_get_device_list(struct libusb_context *ctx,
                                  struct discovered_devs **discdevs) {
    os_usb_host_device_v1_t records[OS_USB_HOST_MAX_DEVICES];
    uint64_t transferred = 0;
    uint64_t count = 0;
    int rc;
    UNUSED(ctx);
    if (!discdevs || !*discdevs) return LIBUSB_ERROR_INVALID_PARAM;
    rc = zinnia_service_call(
        OS_USB_HOST_OP_ENUMERATE, OS_USB_HOST_MAX_DEVICES, 0,
        records, sizeof(records), OS_LINUX_CAP_WRITE, 1, 0,
        &transferred, &count);
    if (rc != LIBUSB_SUCCESS) return rc;
    if (count > OS_USB_HOST_MAX_DEVICES ||
        transferred != count * sizeof(records[0]))
        return LIBUSB_ERROR_IO;
    for (uint32_t i = 0; i < count; ++i) {
        os_usb_host_device_v1_t *record = &records[i];
        if (!record->session_id || record->session_id > ULONG_MAX) continue;
        struct libusb_device *dev = usbi_get_device_by_session_id(
            ctx, (unsigned long)record->session_id);
        if (!dev) {
            dev = usbi_alloc_device(ctx, (unsigned long)record->session_id);
            if (!dev) return LIBUSB_ERROR_NO_MEM;
            dev->bus_number = record->bus_number;
            dev->device_address = record->device_address;
            dev->port_number = record->hub_port;
            dev->speed = (enum libusb_speed)record->speed;
            memcpy(&dev->device_descriptor, record->device_descriptor,
                   sizeof(dev->device_descriptor));
            usbi_localize_device_descriptor(&dev->device_descriptor);
            zinnia_device_priv_t *priv = usbi_get_device_priv(dev);
            priv->session_id = record->session_id;
            priv->config_length = record->config_descriptor_length;
            memcpy(priv->descriptor, record->device_descriptor,
                   sizeof(priv->descriptor));
            if (usbi_sanitize_device(dev) < 0) {
                libusb_unref_device(dev);
                continue;
            }
        } else {
            dev->bus_number = record->bus_number;
            dev->device_address = record->device_address;
        }
        struct discovered_devs *grown = discovered_devs_append(*discdevs,
                                                                dev);
        if (!grown) {
            libusb_unref_device(dev);
            return LIBUSB_ERROR_NO_MEM;
        }
        *discdevs = grown;
    }
    return LIBUSB_SUCCESS;
}

static int zinnia_open(struct libusb_device_handle *handle) {
    zinnia_handle_priv_t *priv;
    if (!handle || !handle->dev) return LIBUSB_ERROR_INVALID_PARAM;
    if (zinnia_endpoint_capability >= OS_LINUX_CAP_HANDLE_LIMIT ||
        zinnia_memory_broker_capability >= OS_LINUX_CAP_HANDLE_LIMIT)
        return LIBUSB_ERROR_ACCESS;
    priv = usbi_get_device_handle_priv(handle);
    memset(priv, 0, sizeof(*priv));
    return LIBUSB_SUCCESS;
}

static void zinnia_close(struct libusb_device_handle *handle) {
    UNUSED(handle);
}

static int zinnia_get_config_descriptor(struct libusb_device *dev,
                                         uint8_t index, void *buffer,
                                         size_t length) {
    if (!dev || !buffer || index != 0) return LIBUSB_ERROR_NOT_FOUND;
    zinnia_device_priv_t *priv = usbi_get_device_priv(dev);
    if (!priv->config_length || priv->config_length > ZINNIA_CONFIG_MAX)
        return LIBUSB_ERROR_NOT_SUPPORTED;
    if (length < priv->config_length) return LIBUSB_ERROR_OVERFLOW;
    uint64_t transferred = 0;
    int rc = zinnia_service_call(
        OS_USB_HOST_OP_GET_CONFIG_DESCRIPTOR, priv->session_id,
        priv->config_length, buffer, priv->config_length,
        OS_LINUX_CAP_WRITE, 1, 0, &transferred, NULL);
    if (rc != LIBUSB_SUCCESS) return rc;
    return transferred == priv->config_length
        ? (int)transferred : LIBUSB_ERROR_IO;
}

static int zinnia_get_active_config_descriptor(struct libusb_device *dev,
                                                void *buffer, size_t length) {
    return zinnia_get_config_descriptor(dev, 0, buffer, length) < 0
        ? LIBUSB_ERROR_NOT_FOUND : LIBUSB_SUCCESS;
}

static int zinnia_get_configuration(struct libusb_device_handle *handle,
                                    uint8_t *configuration) {
    if (!handle || !configuration) return LIBUSB_ERROR_INVALID_PARAM;
    uint8_t descriptor[ZINNIA_CONFIG_MAX];
    int rc = zinnia_get_config_descriptor(handle->dev, 0, descriptor,
                                           sizeof(descriptor));
    if (rc < 9) return rc < 0 ? rc : LIBUSB_ERROR_IO;
    *configuration = descriptor[5];
    return LIBUSB_SUCCESS;
}

static int zinnia_set_configuration(struct libusb_device_handle *handle,
                                    int configuration) {
    uint8_t current = 0;
    int rc = zinnia_get_configuration(handle, &current);
    if (rc != LIBUSB_SUCCESS) return rc;
    return configuration == current ? LIBUSB_SUCCESS
                                    : LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_claim_interface(struct libusb_device_handle *handle,
                                  uint8_t interface_number) {
    if (!handle || interface_number >= 32U) return LIBUSB_ERROR_INVALID_PARAM;
    zinnia_handle_priv_t *priv = usbi_get_device_handle_priv(handle);
    uint64_t value = 0;
    int rc = zinnia_service_call(OS_USB_HOST_OP_CLAIM_INTERFACE,
                                 handle->dev->session_data, interface_number,
                                 NULL, 0, 0, 0, 0, NULL, &value);
    if (rc == LIBUSB_SUCCESS)
        priv->claimed_interfaces |= 1U << interface_number;
    return rc;
}

static int zinnia_release_interface(struct libusb_device_handle *handle,
                                    uint8_t interface_number) {
    if (!handle || interface_number >= 32U) return LIBUSB_ERROR_INVALID_PARAM;
    zinnia_handle_priv_t *priv = usbi_get_device_handle_priv(handle);
    int rc = zinnia_service_call(OS_USB_HOST_OP_RELEASE_INTERFACE,
                                 handle->dev->session_data, interface_number,
                                 NULL, 0, 0, 0, 0, NULL, NULL);
    if (rc == LIBUSB_SUCCESS)
        priv->claimed_interfaces &= ~(1U << interface_number);
    return rc;
}

static int zinnia_set_interface_altsetting(
    struct libusb_device_handle *handle, uint8_t interface_number,
    uint8_t altsetting) {
    UNUSED(interface_number);
    return handle && altsetting == 0 ? LIBUSB_SUCCESS
                                     : LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_clear_halt(struct libusb_device_handle *handle,
                             unsigned char endpoint) {
    UNUSED(handle);
    UNUSED(endpoint);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_wrap_sys_device(struct libusb_context *ctx,
                                  struct libusb_device_handle *handle,
                                  intptr_t sys_dev) {
    UNUSED(ctx);
    UNUSED(handle);
    UNUSED(sys_dev);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_alloc_streams(struct libusb_device_handle *handle,
                                uint32_t count, unsigned char *endpoints,
                                int endpoint_count) {
    UNUSED(handle);
    UNUSED(count);
    UNUSED(endpoints);
    UNUSED(endpoint_count);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_free_streams(struct libusb_device_handle *handle,
                               unsigned char *endpoints,
                               int endpoint_count) {
    UNUSED(handle);
    UNUSED(endpoints);
    UNUSED(endpoint_count);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static int zinnia_dev_mem_free(struct libusb_device_handle *handle,
                               void *buffer, size_t length) {
    UNUSED(handle);
    UNUSED(buffer);
    UNUSED(length);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static void zinnia_destroy_device(struct libusb_device *dev) {
    UNUSED(dev);
}

static void *zinnia_transfer_worker_main(void *argument) {
    zinnia_transfer_worker_t *worker = argument;
    struct libusb_transfer *transfer = worker->transfer;
    uint64_t transferred = 0;
    int result;
    if (worker->transfer_type == LIBUSB_TRANSFER_TYPE_CONTROL) {
        result = zinnia_service_call(
            OS_USB_HOST_OP_CONTROL_READ, worker->session_id, 0,
            worker->buffer, worker->length,
            OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE, 0,
            OS_LINUX_ENDPOINT_CALL_TIMEOUT_MAX_TICKS,
            &transferred, NULL);
    } else {
        uint64_t packed = worker->interface_number |
            ((uint64_t)transfer->endpoint << 8) |
            ((uint64_t)worker->length << 16) |
            ((uint64_t)worker->timeout_ms << 32) |
            ((uint64_t)worker->transfer_type << 48);
        int output = (transfer->endpoint & LIBUSB_ENDPOINT_DIR_MASK) ==
                     LIBUSB_ENDPOINT_IN;
        result = zinnia_service_call(
            OS_USB_HOST_OP_TRANSFER, worker->session_id, packed,
            worker->buffer, worker->length,
            OS_LINUX_CAP_READ | OS_LINUX_CAP_WRITE, output,
            OS_LINUX_ENDPOINT_CALL_TIMEOUT_MAX_TICKS,
            &transferred, NULL);
    }
    if (result == LIBUSB_SUCCESS) {
        if (worker->transfer_type == LIBUSB_TRANSFER_TYPE_CONTROL) {
            if (worker->length >= LIBUSB_CONTROL_SETUP_SIZE)
                memcpy(transfer->buffer, worker->buffer, worker->length);
            transferred += LIBUSB_CONTROL_SETUP_SIZE;
        } else if ((transfer->endpoint & LIBUSB_ENDPOINT_DIR_MASK) ==
                   LIBUSB_ENDPOINT_IN) {
            memcpy(transfer->buffer, worker->buffer,
                   transferred <= worker->length
                       ? (size_t)transferred : worker->length);
        }
    }
    zinnia_transfer_priv_t *priv =
        usbi_get_transfer_priv(worker->itransfer);
    priv->result = result;
    priv->transferred = result == LIBUSB_SUCCESS
        ? (int)transferred : 0;
    __atomic_store_n(&priv->completed, 1U, __ATOMIC_RELEASE);
    struct usbi_transfer *itransfer = worker->itransfer;
    free(worker->buffer);
    free(worker);
    usbi_signal_transfer_completion(itransfer);
    return NULL;
}

static int zinnia_submit_transfer(struct usbi_transfer *itransfer) {
    struct libusb_transfer *transfer =
        USBI_TRANSFER_TO_LIBUSB_TRANSFER(itransfer);
    if (!transfer || !transfer->dev_handle || transfer->length < 0 ||
        (transfer->type != LIBUSB_TRANSFER_TYPE_CONTROL &&
         transfer->type != LIBUSB_TRANSFER_TYPE_BULK &&
         transfer->type != LIBUSB_TRANSFER_TYPE_INTERRUPT))
        return LIBUSB_ERROR_NOT_SUPPORTED;
    if ((uint32_t)transfer->length > OS_USB_HOST_MAX_TRANSFER_BYTES + 8U)
        return LIBUSB_ERROR_INVALID_PARAM;
    zinnia_transfer_worker_t *worker = calloc(1, sizeof(*worker));
    if (!worker) return LIBUSB_ERROR_NO_MEM;
    worker->itransfer = itransfer;
    worker->transfer = transfer;
    worker->length = (uint32_t)transfer->length;
    worker->timeout_ms = transfer->timeout
        ? MIN(transfer->timeout, OS_USB_HOST_MAX_TIMEOUT_MS)
        : OS_USB_HOST_MAX_TIMEOUT_MS;
    worker->transfer_type = transfer->type;
    worker->session_id = transfer->dev_handle->dev->session_data;
    worker->buffer = calloc(1, worker->length ? worker->length : 1U);
    if (!worker->buffer) {
        free(worker);
        return LIBUSB_ERROR_NO_MEM;
    }
    if (transfer->type == LIBUSB_TRANSFER_TYPE_CONTROL ||
        (transfer->endpoint & LIBUSB_ENDPOINT_DIR_MASK) ==
            LIBUSB_ENDPOINT_OUT)
        memcpy(worker->buffer, transfer->buffer, worker->length);
    if (transfer->type != LIBUSB_TRANSFER_TYPE_CONTROL) {
        zinnia_handle_priv_t *handle_priv =
            usbi_get_device_handle_priv(transfer->dev_handle);
        uint32_t claims = handle_priv->claimed_interfaces;
        if (!claims || (claims & (claims - 1U))) {
            free(worker->buffer);
            free(worker);
            return LIBUSB_ERROR_NOT_SUPPORTED;
        }
        for (uint32_t i = 0; i < 32U; ++i)
            if (claims & (1U << i)) worker->interface_number = i;
    }
    zinnia_transfer_priv_t *priv = usbi_get_transfer_priv(itransfer);
    memset(priv, 0, sizeof(*priv));
    itransfer->timeout_flags |= USBI_TRANSFER_OS_HANDLES_TIMEOUT;
    pthread_t thread;
    if (pthread_create(&thread, NULL,
                       zinnia_transfer_worker_main, worker) != 0) {
        free(worker->buffer);
        free(worker);
        return LIBUSB_ERROR_NO_MEM;
    }
    (void)pthread_detach(thread);
    return LIBUSB_SUCCESS;
}

static int zinnia_cancel_transfer(struct usbi_transfer *itransfer) {
    UNUSED(itransfer);
    return LIBUSB_ERROR_NOT_SUPPORTED;
}

static void zinnia_clear_transfer_priv(struct usbi_transfer *itransfer) {
    UNUSED(itransfer);
}

static int zinnia_handle_transfer_completion(struct usbi_transfer *itransfer) {
    zinnia_transfer_priv_t *priv = usbi_get_transfer_priv(itransfer);
    if (!__atomic_load_n(&priv->completed, __ATOMIC_ACQUIRE))
        return LIBUSB_ERROR_IO;
    itransfer->transferred = priv->transferred;
    enum libusb_transfer_status status =
        priv->result == LIBUSB_SUCCESS ? LIBUSB_TRANSFER_COMPLETED :
        priv->result == LIBUSB_ERROR_NO_DEVICE ? LIBUSB_TRANSFER_NO_DEVICE :
        priv->result == LIBUSB_ERROR_TIMEOUT ? LIBUSB_TRANSFER_TIMED_OUT :
        priv->result == LIBUSB_ERROR_PIPE ? LIBUSB_TRANSFER_STALL :
        LIBUSB_TRANSFER_ERROR;
    return usbi_handle_transfer_completion(itransfer, status);
}

const struct usbi_os_backend usbi_backend = {
    .name = "Zinnia CherryUSB capability backend",
    .caps = 0,
    .init = zinnia_init,
    .exit = zinnia_exit,
    .get_device_list = zinnia_get_device_list,
    .wrap_sys_device = zinnia_wrap_sys_device,
    .open = zinnia_open,
    .close = zinnia_close,
    .get_active_config_descriptor = zinnia_get_active_config_descriptor,
    .get_config_descriptor = zinnia_get_config_descriptor,
    .get_configuration = zinnia_get_configuration,
    .set_configuration = zinnia_set_configuration,
    .claim_interface = zinnia_claim_interface,
    .release_interface = zinnia_release_interface,
    .set_interface_altsetting = zinnia_set_interface_altsetting,
    .clear_halt = zinnia_clear_halt,
    .alloc_streams = zinnia_alloc_streams,
    .free_streams = zinnia_free_streams,
    .dev_mem_free = zinnia_dev_mem_free,
    .destroy_device = zinnia_destroy_device,
    .submit_transfer = zinnia_submit_transfer,
    .cancel_transfer = zinnia_cancel_transfer,
    .clear_transfer_priv = zinnia_clear_transfer_priv,
    .handle_transfer_completion = zinnia_handle_transfer_completion,
    .device_priv_size = sizeof(zinnia_device_priv_t),
    .device_handle_priv_size = sizeof(zinnia_handle_priv_t),
    .transfer_priv_size = sizeof(zinnia_transfer_priv_t),
};
