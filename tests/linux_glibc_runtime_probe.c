#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

/* Dynamic glibc runtime probe: dlopen/dlsym of the staged shared libraries and
 * basic pthread TLS isolation. It is linked without -lm so the libm handle is
 * genuinely loaded through dlopen from the /lib boot-module namespace. */

static __thread int runtime_tls_value = 7;
static pthread_t main_thread;
static pid_t main_tid;
static pid_t worker_tid;

static const char start_marker[] = "glibc runtime probe: starting\n";
static const char libm_marker[] = "glibc runtime probe: dlopen libm PASS\n";
static const char sin_marker[] = "glibc runtime probe: dlsym sin PASS\n";
static const char libdl_marker[] = "glibc runtime probe: dlopen libdl PASS\n";
static const char libpthread_marker[] =
    "glibc runtime probe: dlopen libpthread PASS\n";
static const char librt_marker[] = "glibc runtime probe: dlopen librt PASS\n";
static const char libresolv_marker[] =
    "glibc runtime probe: dlopen libresolv PASS\n";
static const char libgcc_marker[] =
    "glibc runtime probe: dlopen libgcc_s PASS\n";
static const char tls_marker[] = "glibc runtime probe: pthread+TLS PASS\n";
static const char final_pass[] = "glibc runtime probe: PASS\n";
static const char fail_marker[] = "glibc runtime probe: FAIL\n";

static void marker(const char *text) {
    ssize_t ignored = write(1, text, strlen(text));
    (void)ignored;
}

static int fail_with(const char *what, int error, const char *detail) {
    char line[320];
    int length = snprintf(line, sizeof(line),
        "glibc runtime probe: FAIL at %s error=%d detail=%s\n",
        what, error, detail ? detail : "");
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    marker(fail_marker);
    return 1;
}

static int open_library(const char *name, const char *marker_text) {
    void *handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char *error = dlerror();
        return fail_with(name, 0, error ? error : "dlopen returned NULL");
    }
    marker(marker_text);
    if (dlclose(handle) != 0) {
        const char *error = dlerror();
        return fail_with(name, 0, error ? error : "dlclose failed");
    }
    return 0;
}

static void *tls_worker(void *opaque) {
    int *result = (int *)opaque;
    *result = 1;
    worker_tid = (pid_t)syscall(SYS_gettid);
    if (pthread_self() == main_thread) return NULL;
    if (worker_tid == main_tid) return NULL;
    runtime_tls_value = 202;
    if (runtime_tls_value != 202) return NULL;
    *result = 0;
    return NULL;
}

int main(void) {
    marker(start_marker);

    void *libm = dlopen("libm.so.6", RTLD_NOW | RTLD_LOCAL);
    if (!libm) {
        const char *error = dlerror();
        return fail_with("dlopen libm", 0, error ? error : "no handle");
    }
    marker(libm_marker);
    double (*sin_function)(double) = (double (*)(double))dlsym(libm, "sin");
    if (!sin_function) {
        const char *error = dlerror();
        dlclose(libm);
        return fail_with("dlsym sin", 0, error ? error : "no symbol");
    }
    volatile double argument = 0.5;
    double value = sin_function(argument);
    if (!(value > 0.479425 && value < 0.479426)) {
        dlclose(libm);
        return fail_with("sin call", (int)(value * 1000000.0), "");
    }
    marker(sin_marker);
    if (dlclose(libm) != 0) {
        const char *error = dlerror();
        return fail_with("dlclose libm", 0, error ? error : "dlclose failed");
    }

    if (open_library("libdl.so.2", libdl_marker) != 0) return 1;
    if (open_library("libpthread.so.0", libpthread_marker) != 0) return 1;
    if (open_library("librt.so.1", librt_marker) != 0) return 1;
    if (open_library("libresolv.so.2", libresolv_marker) != 0) return 1;
    if (open_library("libgcc_s.so.1", libgcc_marker) != 0) return 1;

    main_thread = pthread_self();
    main_tid = (pid_t)syscall(SYS_gettid);
    runtime_tls_value = 101;
    pthread_t thread;
    int worker_result = 1;
    int create_error = pthread_create(&thread, NULL, tls_worker, &worker_result);
    if (create_error != 0) return fail_with("pthread_create", create_error, "");
    int join_error = pthread_join(thread, NULL);
    if (join_error != 0) return fail_with("pthread_join", join_error, "");
    if (worker_result != 0)
        return fail_with("worker TLS/TID", worker_result, "");
    if (runtime_tls_value != 101)
        return fail_with("parent TLS isolation", runtime_tls_value, "");
    if (worker_tid == main_tid)
        return fail_with("worker tid", (int)worker_tid, "same as main");
    marker(tls_marker);

    marker(final_pass);
    return 0;
}
