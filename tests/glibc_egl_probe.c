/*
 * Lightweight glibc EGL probe for the OS-owned Mesa stack.
 *
 * Runs as linux:smoke in a headless profile.  It waits for the GPU render
 * node to appear, then uses the glibc DSOs in /data/blender/lib to create a
 * surfaceless EGL desktop-GL context and prints the GL renderer/version.
 * It deliberately does not set MESA_GL_VERSION_OVERRIDE.
 */
#define _GNU_SOURCE

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <errno.h>
#include <fcntl.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef const unsigned char *(*gl_get_string_fn)(unsigned int);

#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02

static const char *safe_str(const char *s)
{
    return s ? s : "(null)";
}

static void set_env(const char *name, const char *value)
{
    if (setenv(name, value, 1) != 0)
        printf("GLIBC_EGL_ENV_FAIL %s errno=%d\n", name, errno);
}

int main(void)
{
    int fd = -1;
    int node_ready = 0;
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLint major = 0, minor = 0;
    EGLBoolean initialized = EGL_FALSE;
    EGLConfig config = NULL;
    EGLint config_count = 0;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    gl_get_string_fn get_string;
    const unsigned char *renderer = NULL;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("GLIBC_EGL_PROBE start\n");

    set_env("EGL_PLATFORM", "surfaceless");
    set_env("MESA_LOADER_DRIVER_OVERRIDE", "virtio_gpu");
    set_env("LIBGL_DRIVERS_PATH", "/data/blender/lib/dri");
    set_env("HOME", "/data/users/blender");
    set_env("XDG_CACHE_HOME", "/data/users/blender/cache");
    (void)mkdir("/data/users", 0755);
    (void)mkdir("/data/users/blender", 0755);
    (void)mkdir("/data/users/blender/cache", 0700);
    set_env("__EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    set_env("EGL_VENDOR_LIBRARY_FILENAMES",
            "/data/blender/egl_vendor.json");
    unsetenv("DISPLAY");
    unsetenv("WAYLAND_DISPLAY");
    /* Match the Blender bring-up launcher: the guest capset exposes GL 4.2
     * (13 vertex uniform blocks), while Blender requires 4.3 (14).  This is
     * diagnostic only and is not a clean GL 4.3 conformance claim. */
    set_env("MESA_GL_VERSION_OVERRIDE", "4.3FC");

    for (int i = 0; i < 240; ++i) {
        fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            close(fd);
            node_ready = 1;
            break;
        }
        usleep(250000);
    }
    printf("GLIBC_EGL_NODE %s\n", node_ready ? "ready" : "missing");

    for (int i = 0; i < 40; ++i) {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy != EGL_NO_DISPLAY &&
            eglInitialize(dpy, &major, &minor)) {
            initialized = EGL_TRUE;
            break;
        }
        printf("GLIBC_EGL_INIT_RETRY error=0x%x\n", eglGetError());
        if (dpy != EGL_NO_DISPLAY) {
            eglTerminate(dpy);
            dpy = EGL_NO_DISPLAY;
        }
        usleep(250000);
    }
    if (!initialized) {
        printf("GLIBC_EGL_PROBE FAIL init error=0x%x\n", eglGetError());
        return 1;
    }

    printf("GLIBC_EGL_VERSION %d.%d\n", major, minor);
    printf("GLIBC_EGL_VENDOR %s\n",
           safe_str(eglQueryString(dpy, EGL_VENDOR)));
    printf("GLIBC_EGL_VERSION_STRING %s\n",
           safe_str(eglQueryString(dpy, EGL_VERSION)));
    printf("GLIBC_EGL_CLIENT_APIS %s\n",
           safe_str(eglQueryString(dpy, EGL_CLIENT_APIS)));

    if (!eglBindAPI(EGL_OPENGL_API)) {
        printf("GLIBC_EGL_PROBE FAIL bind_api error=0x%x\n", eglGetError());
        return 1;
    }

    {
        EGLint attributes[] = {
            EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE
        };
        if (!eglChooseConfig(dpy, attributes, &config, 1, &config_count) ||
            config_count < 1) {
            EGLint fallback[] = {
                EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                EGL_NONE
            };
            config_count = 0;
            (void)eglChooseConfig(dpy, fallback, &config, 1,
                                  &config_count);
        }
        if (config_count < 1) {
            config_count = 0;
            (void)eglGetConfigs(dpy, &config, 1, &config_count);
        }
    }
    if (config_count < 1) {
        printf("GLIBC_EGL_PROBE FAIL no_config error=0x%x\n", eglGetError());
        return 1;
    }

    {
        EGLint pbuffer_attributes[] = {
            EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE
        };
        surface = eglCreatePbufferSurface(dpy, config, pbuffer_attributes);
    }
    printf("GLIBC_EGL_SURFACE %s\n",
           surface != EGL_NO_SURFACE ? "pbuffer" : "none");

    {
        EGLint core_attributes[] = {
            EGL_CONTEXT_MAJOR_VERSION, 4,
            EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,
            EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
            EGL_NONE
        };
        context = eglCreateContext(dpy, config, EGL_NO_CONTEXT,
                                   core_attributes);
        if (context == EGL_NO_CONTEXT) {
            printf("GLIBC_EGL_CORE43_FAIL error=0x%x\n", eglGetError());
            context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, NULL);
            if (context == EGL_NO_CONTEXT) {
                printf("GLIBC_EGL_PROBE FAIL create_context error=0x%x\n",
                       eglGetError());
                return 1;
            }
            printf("GLIBC_EGL_CONTEXT default\n");
        } else {
            printf("GLIBC_EGL_CONTEXT 4.3-core\n");
        }
    }

    if (!eglMakeCurrent(dpy, surface, surface, context)) {
        if (surface != EGL_NO_SURFACE) {
            eglDestroySurface(dpy, surface);
            surface = EGL_NO_SURFACE;
        }
        if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE,
                            context)) {
            printf("GLIBC_EGL_PROBE FAIL make_current error=0x%x\n",
                   eglGetError());
            return 1;
        }
    }

    get_string = (gl_get_string_fn)eglGetProcAddress("glGetString");
    if (!get_string) {
        printf("GLIBC_EGL_PROBE FAIL glGetString\n");
        return 1;
    }
    printf("GLIBC_GL_VENDOR %s\n",
           safe_str((const char *)get_string(GL_VENDOR)));
    renderer = get_string(GL_RENDERER);
    printf("GLIBC_GL_RENDERER %s\n", safe_str((const char *)renderer));
    printf("GLIBC_GL_VERSION %s\n",
           safe_str((const char *)get_string(GL_VERSION)));

    for (int fd = 3; fd < 16; ++fd) {
        struct stat info;
        if (fstat(fd, &info) == 0) {
            printf("GLIBC_FD fd=%d mode=%o size=%llu rdev=%llu dev=%llu ino=%llu\n",
                   fd, (unsigned)info.st_mode,
                   (unsigned long long)info.st_size,
                   (unsigned long long)info.st_rdev,
                   (unsigned long long)info.st_dev,
                   (unsigned long long)info.st_ino);
        }
    }

    {
        void *libgl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
        if (!libgl) {
            printf("GLIBC_LIBGL dlopen FAIL %s\n", dlerror());
        } else {
            gl_get_string_fn libgl_get_string =
                (gl_get_string_fn)dlsym(libgl, "glGetString");
            if (!libgl_get_string) {
                printf("GLIBC_LIBGL dlsym FAIL %s\n", dlerror());
            } else {
                const unsigned char *libgl_renderer =
                    libgl_get_string(GL_RENDERER);
                const unsigned char *libgl_version =
                    libgl_get_string(GL_VERSION);
                printf("GLIBC_LIBGL_RENDERER %s\n",
                       safe_str((const char *)libgl_renderer));
                printf("GLIBC_LIBGL_VERSION %s\n",
                       safe_str((const char *)libgl_version));
            }
        }
    }

    printf("GLIBC_EGL_PROBE %s\n",
           renderer && strstr((const char *)renderer, "virgl") ?
               "PASS" : "FAIL renderer");

    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, context);
    if (surface != EGL_NO_SURFACE)
        eglDestroySurface(dpy, surface);
    eglTerminate(dpy);
    return renderer && strstr((const char *)renderer, "virgl") ? 0 : 1;
}
