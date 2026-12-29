#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include "../include/abi/drm_virtgpu.h"

static void say(const char *text) {
    size_t length = 0;
    while (text[length]) ++length;
    (void)write(1, text, length);
}

static void say_errno(const char *stage) {
    char message[128];
    int length = snprintf(message, sizeof(message),
                          "DRM virtgpu smoke: FAIL %s errno=%d\n",
                          stage, errno);
    if (length > 0) (void)write(1, message, (size_t)length);
}

int main(void) {
    int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        say("DRM virtgpu smoke: FAIL open\n");
        return 1;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode) ||
        ((st.st_rdev >> 8) & 0xfffU) != 226U ||
        (st.st_rdev & 0xffU) != 128U) {
        say_errno("fstat");
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: fstat PASS\n");

    os_drm_version_t version;
    for (size_t i = 0; i < sizeof(version); ++i)
        ((unsigned char *)&version)[i] = 0;
    if (ioctl(fd, OS_DRM_IOCTL_VERSION, &version) != 0 ||
        version.name_len == 0 || version.date_len == 0 ||
        version.desc_len == 0) {
        say("DRM virtgpu smoke: FAIL version query\n");
        (void)close(fd);
        return 1;
    }
    char name[64], date[64], desc[96];
    version.name = name;
    version.name_len = sizeof(name);
    version.date = date;
    version.date_len = sizeof(date);
    version.desc = desc;
    version.desc_len = sizeof(desc);
    if (ioctl(fd, OS_DRM_IOCTL_VERSION, &version) != 0 ||
        version.version_major != 0 || version.version_minor != 0 ||
        version.name_len != 10 || name[0] != 'o' || name[1] != 's') {
        say("DRM virtgpu smoke: FAIL version copy\n");
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: version PASS\n");

    uint64_t features = 0;
    os_drm_virtgpu_getparam_t param;
    param.param = OS_DRM_VIRTGPU_PARAM_3D_FEATURES;
    param.value = (uint64_t)(uintptr_t)&features;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_GETPARAM, &param) != 0 ||
        features == 0) {
        say("DRM virtgpu smoke: FAIL getparam 3d features\n");
        (void)close(fd);
        return 1;
    }
    uint64_t capsets = 0;
    param.param = OS_DRM_VIRTGPU_PARAM_SUPPORTED_CAPSET_IDS;
    param.value = (uint64_t)(uintptr_t)&capsets;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_GETPARAM, &param) != 0 ||
        (capsets & ((1ULL << OS_DRM_VIRTGPU_CAPSET_VIRGL) |
                    (1ULL << OS_DRM_VIRTGPU_CAPSET_VIRGL2))) == 0) {
        say("DRM virtgpu smoke: FAIL getparam capset ids\n");
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: getparam PASS\n");

    unsigned char caps[2048];
    for (size_t i = 0; i < sizeof(caps); ++i) caps[i] = 0;
    os_drm_virtgpu_get_caps_t get_caps;
    get_caps.cap_set_id = OS_DRM_VIRTGPU_CAPSET_VIRGL2;
    get_caps.cap_set_ver = 0;
    get_caps.addr = (uint64_t)(uintptr_t)caps;
    get_caps.size = sizeof(caps);
    get_caps.pad = 0;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_GET_CAPS, &get_caps) != 0) {
        say_errno("getcaps");
        (void)close(fd);
        return 1;
    }
    int nonzero = 0;
    for (size_t i = 0; i < sizeof(caps); ++i)
        if (caps[i]) { nonzero = 1; break; }
    if (!nonzero) {
        say("DRM virtgpu smoke: FAIL getcaps empty\n");
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: getcaps PASS\n");

    os_drm_virtgpu_context_set_param_t context_param;
    context_param.param = OS_DRM_VIRTGPU_CONTEXT_PARAM_CAPSET_ID;
    context_param.value = OS_DRM_VIRTGPU_CAPSET_VIRGL2;
    os_drm_virtgpu_context_init_t context_init;
    context_init.num_params = 1;
    context_init.pad = 0;
    context_init.ctx_set_params = (uint64_t)(uintptr_t)&context_param;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_CONTEXT_INIT, &context_init) != 0) {
        say_errno("context init");
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: context init PASS\n");

    os_drm_virtgpu_resource_create_t create;
    for (size_t i = 0; i < sizeof(create); ++i)
        ((unsigned char *)&create)[i] = 0;
    create.target = 2;
    create.format = 1;
    create.bind = 2;
    create.width = 32;
    create.height = 32;
    create.depth = 1;
    create.array_size = 1;
    create.last_level = 0;
    create.nr_samples = 0;
    create.size = 4096;
    create.stride = 128;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_RESOURCE_CREATE, &create) != 0 ||
        !create.bo_handle || !create.res_handle) {
        say_errno("resource create");
        (void)close(fd);
        return 1;
    }
    os_drm_virtgpu_resource_info_t resource_info;
    resource_info.bo_handle = create.bo_handle;
    resource_info.res_handle = 0;
    resource_info.size = 0;
    resource_info.blob_mem = 0;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_RESOURCE_INFO, &resource_info) != 0 ||
        resource_info.res_handle != create.res_handle ||
        resource_info.size != 4096) {
        say_errno("resource info");
        (void)close(fd);
        return 1;
    }
    os_drm_virtgpu_map_t map;
    map.offset = 0;
    map.handle = create.bo_handle;
    map.pad = 0;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_MAP, &map) != 0 ||
        !map.offset || (map.offset & 4095U)) {
        say_errno("resource map");
        (void)close(fd);
        return 1;
    }
    void *mapping = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED,
                         fd, map.offset);
    if (mapping == MAP_FAILED) {
        say_errno("resource mmap");
        (void)close(fd);
        return 1;
    }
    volatile unsigned int *words = (volatile unsigned int *)mapping;
    words[0] = 0x12345678U;
    words[1023] = 0x9ABCDEF0U;
    if (words[0] != 0x12345678U || words[1023] != 0x9ABCDEF0U) {
        say("DRM virtgpu smoke: FAIL resource mmap readback\n");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: resource mmap PASS\n");

    os_drm_prime_handle_t prime;
    prime.handle = create.bo_handle;
    prime.flags = OS_DRM_PRIME_RDWR | OS_DRM_PRIME_CLOEXEC;
    prime.fd = -1;
    if (ioctl(fd, OS_DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime) != 0 ||
        prime.fd < 0) {
        say_errno("prime handle to fd");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    struct stat dmabuf_stat;
    if (fstat(prime.fd, &dmabuf_stat) != 0 ||
        dmabuf_stat.st_size != 4096) {
        say_errno("prime fstat");
        (void)close(prime.fd);
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    void *dmabuf_mapping = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED,
                                prime.fd, 0);
    if (dmabuf_mapping == MAP_FAILED) {
        say_errno("prime mmap");
        (void)close(prime.fd);
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    volatile unsigned int *dmabuf_words =
        (volatile unsigned int *)dmabuf_mapping;
    if (dmabuf_words[0] != 0x12345678U) {
        say("DRM virtgpu smoke: FAIL prime shared readback\n");
        (void)munmap(dmabuf_mapping, 4096);
        (void)close(prime.fd);
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    dmabuf_words[0] = 0x55AA55AAU;
    if (words[0] != 0x55AA55AAU) {
        say("DRM virtgpu smoke: FAIL prime shared writeback\n");
        (void)munmap(dmabuf_mapping, 4096);
        (void)close(prime.fd);
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    words[0] = 0x12345678U;
    if (munmap(dmabuf_mapping, 4096) != 0 || close(prime.fd) != 0) {
        say_errno("prime cleanup");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: PRIME export PASS\n");

    os_drm_virtgpu_3d_transfer_to_host_t to_host;
    for (size_t i = 0; i < sizeof(to_host); ++i)
        ((unsigned char *)&to_host)[i] = 0;
    to_host.bo_handle = create.bo_handle;
    to_host.box.w = 32;
    to_host.box.h = 32;
    to_host.box.d = 1;
    to_host.stride = 128;
    to_host.layer_stride = 4096;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_TRANSFER_TO_HOST, &to_host) != 0) {
        say_errno("transfer to host");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    for (size_t i = 0; i < 4096; ++i)
        ((volatile unsigned char *)mapping)[i] = 0;
    os_drm_virtgpu_3d_transfer_from_host_t from_host;
    for (size_t i = 0; i < sizeof(from_host); ++i)
        ((unsigned char *)&from_host)[i] = 0;
    from_host.bo_handle = create.bo_handle;
    from_host.box.w = 32;
    from_host.box.h = 32;
    from_host.box.d = 1;
    from_host.stride = 128;
    from_host.layer_stride = 4096;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_TRANSFER_FROM_HOST,
              &from_host) != 0) {
        say_errno("transfer from host");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    if (words[0] != 0x12345678U || words[1023] != 0x9ABCDEF0U) {
        say("DRM virtgpu smoke: FAIL transfer readback\n");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: transfer PASS\n");

    unsigned int command[2] = {0U, 0U};
    unsigned int bo_handle = create.bo_handle;
    os_drm_virtgpu_execbuffer_t exec;
    for (size_t i = 0; i < sizeof(exec); ++i)
        ((unsigned char *)&exec)[i] = 0;
    exec.size = sizeof(command);
    exec.command = (uint64_t)(uintptr_t)command;
    exec.bo_handles = (uint64_t)(uintptr_t)&bo_handle;
    exec.num_bo_handles = 1;
    exec.fence_fd = -1;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_EXECBUFFER, &exec) != 0) {
        say_errno("execbuffer");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: execbuffer PASS\n");
    os_drm_virtgpu_3d_wait_t waitcmd;
    waitcmd.handle = create.bo_handle;
    waitcmd.flags = 0;
    if (ioctl(fd, OS_DRM_IOCTL_VIRTGPU_WAIT, &waitcmd) != 0) {
        say_errno("wait");
        (void)munmap(mapping, 4096);
        (void)close(fd);
        return 1;
    }
    say("DRM virtgpu smoke: wait PASS\n");
    if (munmap(mapping, 4096) != 0) {
        say_errno("resource munmap");
        (void)close(fd);
        return 1;
    }
    os_drm_gem_close_t gem_close;
    gem_close.handle = create.bo_handle;
    gem_close.pad = 0;
    if (ioctl(fd, OS_DRM_IOCTL_GEM_CLOSE, &gem_close) != 0) {
        say_errno("gem close");
        (void)close(fd);
        return 1;
    }

    (void)close(fd);
    say("DRM virtgpu smoke: PASS\n");
    return 0;
}
