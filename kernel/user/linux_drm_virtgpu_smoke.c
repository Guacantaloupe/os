#include <sys/ioctl.h>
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

    (void)close(fd);
    say("DRM virtgpu smoke: PASS\n");
    return 0;
}
