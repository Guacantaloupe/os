#define _GNU_SOURCE
#include <link.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <unistd.h>

/* This probe is linked against glibc's dynamic loader (PT_INTERP), libc.so.6
 * and libm.so.6. Reaching main therefore proves that the kernel read the
 * interpreter through the /lib|/lib64 module VFS and that ld.so mapped the
 * shared libraries and resolved their symbols. */
static const char probe_message[] =
    "glibc x86-64 dynamic Linux runtime probe: main PASS\n";

static int report_loaded_object(struct dl_phdr_info *info, size_t size,
                                void *opaque) {
    (void)size;
    (void)opaque;
    char line[256];
    const char *name = info->dlpi_name && info->dlpi_name[0]
        ? info->dlpi_name : "<main>";
    int length = snprintf(line, sizeof(line),
        "glibc dynamic probe loaded: base=0x%llx %s\n",
        (unsigned long long)info->dlpi_addr, name);
    if (length > 0) {
        ssize_t ignored = write(1, line, (size_t)length);
        (void)ignored;
    }
    return 0;
}

int main(void) {
    char *buffer = malloc(192);
    if (!buffer) return 2;
    volatile double input = 0.5;
    double value = sin(input);
    if (!(value > 0.0 && value < 1.0)) {
        free(buffer);
        return 4;
    }
    unsigned long interpreter_base = getauxval(AT_BASE);
    int length = snprintf(buffer, 192, "%s", probe_message);
    if (length != (int)(sizeof(probe_message) - 1)) {
        free(buffer);
        return 3;
    }
    ssize_t ignored = write(1, buffer, strlen(buffer));
    ignored = write(2, buffer, strlen(buffer));
    int detail = snprintf(buffer, 192,
        "glibc dynamic probe: AT_BASE=0x%lx sin=%.6f\n",
        interpreter_base, value);
    if (detail > 0)
        ignored = write(1, buffer, (size_t)detail);
    dl_iterate_phdr(report_loaded_object, 0);
    (void)ignored;
    free(buffer);
    return 0;
}
