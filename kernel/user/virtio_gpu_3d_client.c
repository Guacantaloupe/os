/* Ring 3 render-capability client for the VirtIO-GPU 3D query ABI.
 *
 * This is a trusted test client launched as a boot driver manifest.  The
 * kernel grants it the GPU render endpoint (handle 0) and a private memory
 * broker (handle 1); ordinary applications do not receive these capabilities.
 */

#include "../include/abi/gpu_3d.h"
#include "../include/abi/syscall.h"
#include "../include/abi/ipc.h"

#define CLIENT_ENDPOINT_CAP 0U
#define CLIENT_MEM_BROKER_CAP 1U
#define CLIENT_BUFFER_VIRT 0x32000000ULL
#define CLIENT_BACKING_VIRT 0x32100000ULL

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;

static void pstr(const char *s) {
    (void)syscall1(SYS_DEBUG_LOG, (u64)(uintptr_t)s);
}

static void pval(const char *label, u64 value) {
    (void)syscall2(SYS_DEBUG_U64, (u64)(uintptr_t)label, value);
}

static __attribute__((noreturn)) void fail(u32 stage) {
    pstr("virtio-gpu 3D client: FAIL");
    pval("virtio-gpu 3D client stage", stage);
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 1U);
    for (;;) {
    }
}

static void clear_msg(ipc_msg_t *message) {
    message->label = 0U;
    message->data[0] = 0U;
    message->data[1] = 0U;
    message->data[2] = 0U;
    message->cap_handle = -1;
    message->cap_rights = 0U;
    message->cap_flags = 0U;
    message->reserved = 0U;
    message->sender_group_id = 0U;
}

static int info_call(u64 *features_out, u32 *capsets_out) {
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_INFO_REQUEST_LABEL;
    message.data[0] = os_gpu_3d_info_request_data();
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -1;
    if (message.label != OS_GPU_3D_INFO_REPLY_LABEL ||
        os_gpu_3d_status_version(message.data[0]) != OS_GPU_3D_ABI_VERSION ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -2;
    u64 features = os_gpu_3d_info_feature_flags(message.data[1]);
    u32 capsets = os_gpu_3d_info_capset_count(message.data[1]);
    if (!(features & OS_GPU_3D_FEATURE_VIRGL) ||
        !(features & OS_GPU_3D_FEATURE_CAPSET_BLOB) ||
        !capsets)
        return -3;
    *features_out = features;
    *capsets_out = capsets;
    return 0;
}

static int capset_info_call(u32 ordinal, u32 *id_out, u32 *version_out) {
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_CAPSET_INFO_REQUEST_LABEL;
    message.data[0] = ordinal;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -1;
    if (message.label != OS_GPU_3D_CAPSET_INFO_REPLY_LABEL ||
        os_gpu_3d_status_version(message.data[0]) != OS_GPU_3D_ABI_VERSION ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -2;
    *id_out = os_gpu_3d_capset_info_id(message.data[1]);
    *version_out = os_gpu_3d_capset_info_max_version(message.data[1]);
    if (!*id_out || !*version_out || !message.data[2])
        return -3;
    return 0;
}

static int capset_blob_call(u32 id, u32 version) {
    u64 mem = (u64)syscall2(SYS_MEMOBJ_CREATE, CLIENT_MEM_BROKER_CAP, 1U);
    pval("virtio-gpu 3D client blob mem", mem);
    if (mem == UINT64_MAX || mem >= CAP_HANDLE_LIMIT) return -1;
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_CAPSET_BLOB_REQUEST_LABEL;
    message.data[0] = os_gpu_3d_pack_capset_ref(id, version);
    message.data[2] = 16U;
    message.cap_handle = (int32_t)mem;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    int64_t call_rc = (int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                                        (u64)(uintptr_t)&message);
    pval("virtio-gpu 3D client blob call rc", (u64)call_rc);
    pval("virtio-gpu 3D client blob label", message.label);
    pval("virtio-gpu 3D client blob status",
         (u64)os_gpu_3d_status_value(message.data[0]));
    pval("virtio-gpu 3D client blob bytes", message.data[1]);
    if (call_rc != 0) {
        (void)syscall2(SYS_CAP_REVOKE, mem, CAP_READ | CAP_WRITE | CAP_GRANT);
        return -2;
    }
    int ok = message.label == OS_GPU_3D_CAPSET_BLOB_REPLY_LABEL &&
        os_gpu_3d_status_version(message.data[0]) == OS_GPU_3D_ABI_VERSION &&
        os_gpu_3d_status_value(message.data[0]) == OS_GPU_3D_STATUS_OK &&
        message.data[1] == 16U && message.data[2] == 0U;
    if (ok && syscall3(SYS_MEMOBJ_MAP, mem, CLIENT_BUFFER_VIRT,
                       MEMOBJ_MAP_WRITE) == 0U) {
        const volatile u8 *bytes = (const volatile u8 *)(uintptr_t)
            CLIENT_BUFFER_VIRT;
        u64 nonzero = 0U;
        for (u32 i = 0U; i < 16U; ++i) nonzero += bytes[i];
        ok = nonzero != 0U;
        (void)syscall2(SYS_MEMOBJ_UNMAP, mem, CLIENT_BUFFER_VIRT);
    } else {
        ok = 0;
    }
    (void)syscall2(SYS_CAP_REVOKE, mem, CAP_READ | CAP_WRITE | CAP_GRANT);
    return ok ? 0 : -3;
}

static int context_create_call(u32 capset_id, u32 capset_version,
                               u64 *ref_out) {
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_CONTEXT_CREATE_REQUEST_LABEL;
    message.data[0] = os_gpu_3d_pack_capset_ref(capset_id, capset_version);
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -1;
    if (message.label != OS_GPU_3D_CONTEXT_CREATE_REPLY_LABEL ||
        os_gpu_3d_status_version(message.data[0]) != OS_GPU_3D_ABI_VERSION ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        !message.data[1])
        return -2;
    *ref_out = message.data[1];
    return 0;
}

static int context_destroy_call(u64 reference) {
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_CONTEXT_DESTROY_REQUEST_LABEL;
    message.data[0] = reference;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -1;
    if (message.label != OS_GPU_3D_CONTEXT_DESTROY_REPLY_LABEL ||
        os_gpu_3d_status_version(message.data[0]) != OS_GPU_3D_ABI_VERSION ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -2;
    return 0;
}

static int execbuffer_nop_call(u64 context_ref) {
    u64 exec_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                 CLIENT_MEM_BROKER_CAP, 1U);
    if (exec_mem == UINT64_MAX || exec_mem >= CAP_HANDLE_LIMIT) return -1;
    if (syscall3(SYS_MEMOBJ_MAP, exec_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -2;
    u8 *buffer = (u8 *)(uintptr_t)CLIENT_BUFFER_VIRT;
    for (u32 i = 0U; i < 40U; ++i) buffer[i] = 0U;
    os_gpu_3d_execbuffer_header_t header;
    for (u32 i = 0U; i < sizeof(header); ++i)
        ((u8 *)&header)[i] = 0U;
    header.size = (u32)sizeof(header);
    header.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    header.command_offset = 32U;
    header.command_length = 8U;
    for (u32 i = 0U; i < sizeof(header); ++i)
        buffer[i] = ((u8 *)&header)[i];
    (void)syscall2(SYS_MEMOBJ_UNMAP, exec_mem, CLIENT_BUFFER_VIRT);
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_EXECBUFFER_REQUEST_LABEL;
    message.data[0] = context_ref;
    message.data[1] = 40U;
    message.cap_handle = (int32_t)exec_mem;
    message.cap_rights = CAP_READ;
    message.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0 ||
        message.label != OS_GPU_3D_EXECBUFFER_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        !message.data[1]) {
        pval("virtio-gpu 3D client nop status",
             (u64)os_gpu_3d_status_value(message.data[0]));
        return -3;
    }
    (void)syscall2(SYS_CAP_REVOKE, exec_mem,
                   CAP_READ | CAP_WRITE | CAP_GRANT);
    return 0;
}

static int execbuffer_call(u64 context_ref, u64 resource_ref) {
    u64 exec_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                 CLIENT_MEM_BROKER_CAP, 1U);
    if (exec_mem == UINT64_MAX || exec_mem >= CAP_HANDLE_LIMIT) return -1;
    if (syscall3(SYS_MEMOBJ_MAP, exec_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -2;
    u8 *buffer = (u8 *)(uintptr_t)CLIENT_BUFFER_VIRT;
    for (u32 i = 0U; i < 48U; ++i) buffer[i] = 0U;
    os_gpu_3d_execbuffer_header_t header;
    for (u32 i = 0U; i < sizeof(header); ++i)
        ((u8 *)&header)[i] = 0U;
    header.size = (u32)sizeof(header);
    header.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    header.resource_count = 1U;
    header.command_offset = 40U;
    header.command_length = 8U;
    for (u32 i = 0U; i < sizeof(header); ++i)
        buffer[i] = ((u8 *)&header)[i];
    u32 handle = os_gpu_3d_object_ref_handle(resource_ref);
    buffer[32] = (u8)handle;
    buffer[33] = (u8)(handle >> 8);
    buffer[34] = (u8)(handle >> 16);
    buffer[35] = (u8)(handle >> 24);
    (void)syscall2(SYS_MEMOBJ_UNMAP, exec_mem, CLIENT_BUFFER_VIRT);

    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_EXECBUFFER_REQUEST_LABEL;
    message.data[0] = context_ref;
    message.data[1] = 48U;
    message.cap_handle = (int32_t)exec_mem;
    message.cap_rights = CAP_READ;
    message.cap_flags = IPC_CAP_PRESENT;
    int64_t exec_call = (int64_t)syscall2(
        SYS_EP_CALL, CLIENT_ENDPOINT_CAP, (u64)(uintptr_t)&message);
    pval("virtio-gpu 3D client exec call", (u64)exec_call);
    pval("virtio-gpu 3D client exec label", message.label);
    pval("virtio-gpu 3D client exec status",
         (u64)os_gpu_3d_status_value(message.data[0]));
    pval("virtio-gpu 3D client exec fence", message.data[1]);
    if (exec_call != 0 ||
        message.label != OS_GPU_3D_EXECBUFFER_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        !message.data[1])
        return -3;
    u64 fence = message.data[1];

    clear_msg(&message);
    message.label = OS_GPU_3D_FENCE_WAIT_REQUEST_LABEL;
    message.data[0] = context_ref;
    message.data[1] = fence;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0 ||
        message.label != OS_GPU_3D_FENCE_WAIT_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        message.data[1] != 0U)
        return -4;
    (void)syscall2(SYS_CAP_REVOKE, exec_mem,
                   CAP_READ | CAP_WRITE | CAP_GRANT);
    return 0;
}

static int transfer_call(u64 descriptor_mem, u64 resource_ref, int from_host,
                         const os_gpu_3d_transfer_t *transfer) {
    if (syscall3(SYS_MEMOBJ_MAP, descriptor_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -1;
    u8 *mapped = (u8 *)(uintptr_t)CLIENT_BUFFER_VIRT;
    for (u32 i = 0U; i < sizeof(*transfer); ++i)
        mapped[i] = ((const u8 *)transfer)[i];
    if (syscall2(SYS_MEMOBJ_UNMAP, descriptor_mem, CLIENT_BUFFER_VIRT) != 0)
        return -2;
    ipc_msg_t message;
    clear_msg(&message);
    message.label = from_host ? OS_GPU_3D_TRANSFER_FROM_HOST_REQUEST_LABEL
                              : OS_GPU_3D_TRANSFER_TO_HOST_REQUEST_LABEL;
    message.data[0] = resource_ref;
    message.cap_handle = (int32_t)descriptor_mem;
    message.cap_rights = CAP_READ;
    message.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -3;
    u64 expected = from_host ? OS_GPU_3D_TRANSFER_FROM_HOST_REPLY_LABEL
                             : OS_GPU_3D_TRANSFER_TO_HOST_REPLY_LABEL;
    if (message.label != expected ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -4;
    return 0;
}

static int resource_abi_test(u64 context_ref) {
    u64 descriptor_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                       CLIENT_MEM_BROKER_CAP, 1U);
    u64 backing_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                    CLIENT_MEM_BROKER_CAP, 1U);
    if (descriptor_mem == UINT64_MAX || descriptor_mem >= CAP_HANDLE_LIMIT ||
        backing_mem == UINT64_MAX || backing_mem >= CAP_HANDLE_LIMIT)
        return -1;
    if (syscall3(SYS_MEMOBJ_MAP, backing_mem, CLIENT_BACKING_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -2;
    for (u32 i = 0U; i < 4096U; ++i)
        ((u8 *)(uintptr_t)CLIENT_BACKING_VIRT)[i] = 0U;
    if (syscall3(SYS_MEMOBJ_MAP, descriptor_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -2;
    os_gpu_3d_resource_create_t descriptor;
    for (u32 i = 0U; i < sizeof(descriptor); ++i)
        ((u8 *)&descriptor)[i] = 0U;
    descriptor.size = (u32)sizeof(descriptor);
    descriptor.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    descriptor.target = 2U;
    descriptor.format = 1U;
    descriptor.bind = 2U;
    descriptor.width = 32U;
    descriptor.height = 32U;
    descriptor.depth = 1U;
    descriptor.array_size = 1U;
    descriptor.size_bytes = 4096U;
    descriptor.stride = 128U;
    u8 *mapped = (u8 *)(uintptr_t)CLIENT_BUFFER_VIRT;
    for (u32 i = 0U; i < sizeof(descriptor); ++i)
        mapped[i] = ((u8 *)&descriptor)[i];
    (void)syscall2(SYS_MEMOBJ_UNMAP, descriptor_mem, CLIENT_BUFFER_VIRT);

    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_RESOURCE_CREATE_REQUEST_LABEL;
    message.data[0] = ((u64)OS_GPU_3D_DESCRIPTOR_VERSION << 32) |
                      OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES;
    message.cap_handle = (int32_t)descriptor_mem;
    message.cap_rights = CAP_READ;
    message.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0 ||
        message.label != OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        !message.data[1])
        return -3;
    u64 resource_ref = message.data[1];

    clear_msg(&message);
    message.label = OS_GPU_3D_RESOURCE_ATTACH_REQUEST_LABEL;
    message.data[0] = resource_ref;
    message.cap_handle = (int32_t)backing_mem;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0 ||
        message.label != OS_GPU_3D_RESOURCE_ATTACH_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -4;
    volatile u8 *shared = (volatile u8 *)(uintptr_t)CLIENT_BACKING_VIRT;
    for (u32 i = 0U; i < 16U; ++i) shared[i] = (u8)(0xA0U + i);
    for (u32 i = 0U; i < 16U; ++i)
        if (shared[i] != (u8)(0xA0U + i)) return -9;
    if (syscall2(SYS_MEMOBJ_UNMAP, backing_mem, CLIENT_BACKING_VIRT) != 0)
        return -11;
    if (syscall3(SYS_MEMOBJ_MAP, backing_mem, CLIENT_BACKING_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -12;
    if (((const volatile u8 *)(uintptr_t)CLIENT_BACKING_VIRT)[0] != 0xA0U)
        return -13;
    pstr("virtio-gpu 3D client: shared backing mapping PASS");
    os_gpu_3d_transfer_t transfer;
    for (u32 i = 0U; i < sizeof(transfer); ++i)
        ((u8 *)&transfer)[i] = 0U;
    transfer.size = (u32)sizeof(transfer);
    transfer.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    transfer.w = 32U;
    transfer.h = 32U;
    transfer.d = 1U;
    transfer.stride = 128U;
    transfer.layer_stride = 4096U;
    for (u32 i = 0U; i < 4096U; ++i)
        shared[i] = (u8)((i * 37U + 11U) & 0xFFU);
    if (transfer_call(descriptor_mem, resource_ref, 0, &transfer) != 0)
        return -14;
    for (u32 i = 0U; i < 4096U; ++i) shared[i] = 0U;
    if (transfer_call(descriptor_mem, resource_ref, 1, &transfer) != 0)
        return -15;
    for (u32 i = 0U; i < 4096U; ++i)
        if (shared[i] != (u8)((i * 37U + 11U) & 0xFFU)) return -16;
    pstr("virtio-gpu 3D client: transfer ABI PASS");

    clear_msg(&message);
    message.label = OS_GPU_3D_RESOURCE_INFO_REQUEST_LABEL;
    message.data[0] = resource_ref;
    message.cap_handle = (int32_t)descriptor_mem;
    message.cap_rights = CAP_READ | CAP_WRITE;
    message.cap_flags = IPC_CAP_PRESENT;
    int64_t info_rc = (int64_t)syscall2(
        SYS_EP_CALL, CLIENT_ENDPOINT_CAP, (u64)(uintptr_t)&message);
    pval("virtio-gpu 3D client info call", (u64)info_rc);
    pval("virtio-gpu 3D client info label", message.label);
    pval("virtio-gpu 3D client info status",
         (u64)os_gpu_3d_status_value(message.data[0]));
    pval("virtio-gpu 3D client info bytes", message.data[1]);
    if (info_rc != 0 ||
        message.label != OS_GPU_3D_RESOURCE_INFO_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        message.data[1] != OS_GPU_3D_RESOURCE_INFO_BYTES)
        return -5;
    if (syscall3(SYS_MEMOBJ_MAP, descriptor_mem, CLIENT_BUFFER_VIRT, 0U) == 0U) {
        const os_gpu_3d_resource_info_t *info =
            (const os_gpu_3d_resource_info_t *)(uintptr_t)CLIENT_BUFFER_VIRT;
        if (info->target != 2U || info->format != 1U || info->width != 32U ||
            info->height != 32U || info->size_bytes != 4096U ||
            !info->resource_handle) {
            (void)syscall2(SYS_MEMOBJ_UNMAP, descriptor_mem,
                           CLIENT_BUFFER_VIRT);
            return -6;
        }
        (void)syscall2(SYS_MEMOBJ_UNMAP, descriptor_mem, CLIENT_BUFFER_VIRT);
    } else {
        return -6;
    }
    int exec_rc = execbuffer_call(context_ref, resource_ref);
    if (exec_rc != 0) {
        pval("virtio-gpu 3D client execbuffer stage", (u64)(-exec_rc));
        return -8;
    }
    pstr("virtio-gpu 3D client: execbuffer ABI PASS");

    clear_msg(&message);
    message.label = OS_GPU_3D_RESOURCE_DESTROY_REQUEST_LABEL;
    message.data[0] = resource_ref;
    int64_t destroy_call = (int64_t)syscall2(
        SYS_EP_CALL, CLIENT_ENDPOINT_CAP, (u64)(uintptr_t)&message);
    pval("virtio-gpu 3D client destroy call", (u64)destroy_call);
    pval("virtio-gpu 3D client destroy status",
         (u64)os_gpu_3d_status_value(message.data[0]));
    if (destroy_call != 0 ||
        message.label != OS_GPU_3D_RESOURCE_DESTROY_REPLY_LABEL ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
        message.data[1] != 1U)
        return -7;
    if (syscall2(SYS_MEMOBJ_UNMAP, backing_mem, CLIENT_BACKING_VIRT) != 0)
        return -10;
    /* The driver's DMA mapping is authority-derived from these caps; keep
     * them alive until the context teardown below, then let process exit
     * revoke them. */
    return 0;
}

static int resource_capacity_test(void) {
    u64 descriptor_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                       CLIENT_MEM_BROKER_CAP, 1U);
    if (descriptor_mem == UINT64_MAX || descriptor_mem >= CAP_HANDLE_LIMIT)
        return -1;
    if (syscall3(SYS_MEMOBJ_MAP, descriptor_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -2;
    os_gpu_3d_resource_create_t descriptor;
    for (u32 i = 0U; i < sizeof(descriptor); ++i)
        ((u8 *)&descriptor)[i] = 0U;
    descriptor.size = (u32)sizeof(descriptor);
    descriptor.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    descriptor.target = 2U;
    descriptor.format = 1U;
    descriptor.bind = 2U;
    descriptor.width = 32U;
    descriptor.height = 32U;
    descriptor.depth = 1U;
    descriptor.array_size = 1U;
    descriptor.size_bytes = 4096U;
    descriptor.stride = 128U;
    for (u32 i = 0U; i < sizeof(descriptor); ++i)
        ((u8 *)(uintptr_t)CLIENT_BUFFER_VIRT)[i] =
            ((const u8 *)&descriptor)[i];
    (void)syscall2(SYS_MEMOBJ_UNMAP, descriptor_mem, CLIENT_BUFFER_VIRT);
    u64 transfer_mem = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                     CLIENT_MEM_BROKER_CAP, 1U);
    if (transfer_mem == UINT64_MAX || transfer_mem >= CAP_HANDLE_LIMIT)
        return -6;
    if (syscall3(SYS_MEMOBJ_MAP, transfer_mem, CLIENT_BUFFER_VIRT,
                 MEMOBJ_MAP_WRITE) != 0U)
        return -6;
    os_gpu_3d_transfer_t capacity_transfer;
    for (u32 i = 0U; i < sizeof(capacity_transfer); ++i)
        ((u8 *)&capacity_transfer)[i] = 0U;
    capacity_transfer.size = (u32)sizeof(capacity_transfer);
    capacity_transfer.version = OS_GPU_3D_DESCRIPTOR_VERSION;
    capacity_transfer.w = 32U;
    capacity_transfer.h = 32U;
    capacity_transfer.d = 1U;
    capacity_transfer.stride = 128U;
    capacity_transfer.layer_stride = 4096U;
    for (u32 i = 0U; i < sizeof(capacity_transfer); ++i)
        ((u8 *)(uintptr_t)CLIENT_BUFFER_VIRT)[i] =
            ((const u8 *)&capacity_transfer)[i];
    (void)syscall2(SYS_MEMOBJ_UNMAP, transfer_mem, CLIENT_BUFFER_VIRT);
    u64 first_resource_ref = 0U;
    for (u32 i = 0U; i < 40U; ++i) {
        u64 backing = (u64)syscall2(SYS_MEMOBJ_CREATE,
                                    CLIENT_MEM_BROKER_CAP, 1U);
        if (backing == UINT64_MAX || backing >= CAP_HANDLE_LIMIT)
            return -3;
        ipc_msg_t message;
        clear_msg(&message);
        message.label = OS_GPU_3D_RESOURCE_CREATE_REQUEST_LABEL;
        message.data[0] = ((u64)OS_GPU_3D_DESCRIPTOR_VERSION << 32) |
                          OS_GPU_3D_RESOURCE_CREATE_DESCRIPTOR_BYTES;
        message.cap_handle = (int32_t)descriptor_mem;
        message.cap_rights = CAP_READ;
        message.cap_flags = IPC_CAP_PRESENT;
        if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                              (u64)(uintptr_t)&message) != 0 ||
            message.label != OS_GPU_3D_RESOURCE_CREATE_REPLY_LABEL ||
            os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK ||
            !message.data[1])
            return -4;
        u64 resource_ref = message.data[1];
        if (i == 0U) first_resource_ref = resource_ref;
        clear_msg(&message);
        message.label = OS_GPU_3D_RESOURCE_ATTACH_REQUEST_LABEL;
        message.data[0] = resource_ref;
        message.cap_handle = (int32_t)backing;
        message.cap_rights = CAP_READ | CAP_WRITE;
        message.cap_flags = IPC_CAP_PRESENT;
        if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                              (u64)(uintptr_t)&message) != 0 ||
            message.label != OS_GPU_3D_RESOURCE_ATTACH_REPLY_LABEL ||
            os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
            return -5;
    }
    if (!first_resource_ref ||
        transfer_call(transfer_mem, first_resource_ref, 0,
                      &capacity_transfer) != 0 ||
        transfer_call(transfer_mem, first_resource_ref, 1,
                      &capacity_transfer) != 0)
        return -7;
    pstr("virtio-gpu 3D client: capacity transfer ABI PASS");
    pstr("virtio-gpu 3D client: resource capacity 40 PASS");
    return 0;
}

static int session_close_call(void) {
    ipc_msg_t message;
    clear_msg(&message);
    message.label = OS_GPU_3D_SESSION_CLOSE_REQUEST_LABEL;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&message) != 0)
        return -1;
    if (message.label != OS_GPU_3D_SESSION_CLOSE_REPLY_LABEL ||
        os_gpu_3d_status_version(message.data[0]) != OS_GPU_3D_ABI_VERSION ||
        os_gpu_3d_status_value(message.data[0]) != OS_GPU_3D_STATUS_OK)
        return -2;
    return 0;
}

static void wait_for_driver(void) {
    for (u32 attempt = 0U; attempt < 20000U; ++attempt) {
        ipc_msg_t message;
        clear_msg(&message);
        message.label = OS_GPU_3D_INFO_REQUEST_LABEL;
        message.data[0] = os_gpu_3d_info_request_data();
        if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                              (u64)(uintptr_t)&message) == 0 &&
            message.label == OS_GPU_3D_INFO_REPLY_LABEL &&
            os_gpu_3d_status_version(message.data[0]) ==
                OS_GPU_3D_ABI_VERSION &&
            os_gpu_3d_status_value(message.data[0]) ==
                OS_GPU_3D_STATUS_OK)
            return;
        for (u32 i = 0U; i < 100U; ++i) (void)syscall1(SYS_YIELD, 0U);
    }
    fail(1U);
}

void _start(void) {
    pstr("virtio-gpu 3D client: starting");
    wait_for_driver();

    u64 features = 0U;
    u32 capsets = 0U;
    if (info_call(&features, &capsets) != 0) fail(2U);
    pval("virtio-gpu 3D client feature flags", features);
    pval("virtio-gpu 3D client capset count", capsets);

    u32 capset_id = 0U, capset_version = 0U;
    if (capset_info_call(0U, &capset_id, &capset_version) != 0) fail(3U);
    pval("virtio-gpu 3D client capset id", capset_id);
    pval("virtio-gpu 3D client capset version", capset_version);
    if (capset_blob_call(capset_id, capset_version) != 0) fail(4U);

    u64 context_ref = 0U;
    if (context_create_call(capset_id, capset_version, &context_ref) != 0)
        fail(7U);
    if (execbuffer_nop_call(context_ref) != 0) fail(12U);
    pstr("virtio-gpu 3D client: execbuffer nop PASS");
    int resource_rc = resource_abi_test(context_ref);
    if (resource_rc != 0) {
        pval("virtio-gpu 3D client resource stage", (u64)(-resource_rc));
        fail(11U);
    }
    pstr("virtio-gpu 3D client: resource ABI PASS");
    if (context_destroy_call(context_ref) != 0) fail(8U);
    if (context_create_call(capset_id, capset_version, &context_ref) != 0)
        fail(9U);
    if (session_close_call() != 0) fail(10U);
    pstr("virtio-gpu 3D client: context ABI PASS");

    /* A malformed request must be rejected without poisoning the provider. */
    ipc_msg_t bad;
    clear_msg(&bad);
    bad.label = OS_GPU_3D_INFO_REQUEST_LABEL;
    bad.data[0] = (u64)OS_GPU_3D_ABI_VERSION << 32 | 1U;
    if ((int64_t)syscall2(SYS_EP_CALL, CLIENT_ENDPOINT_CAP,
                          (u64)(uintptr_t)&bad) != 0 ||
        bad.label != OS_GPU_3D_INFO_REPLY_LABEL ||
        os_gpu_3d_status_value(bad.data[0]) != OS_GPU_3D_STATUS_INVALID)
        fail(5U);
    if (info_call(&features, &capsets) != 0) fail(6U);

    pstr("virtio-gpu 3D client: capset blob PASS");
    pstr("virtio-gpu 3D client: query ABI PASS");
    int capacity_rc = resource_capacity_test();
    if (capacity_rc != 0) {
        pval("virtio-gpu 3D client capacity stage", (u64)(-capacity_rc));
        fail(13U);
    }
    (void)syscall1(SYS_THREAD_EXIT_GROUP, 0U);
    for (;;) {
    }
}
