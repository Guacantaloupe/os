/*
 * Small Windows launcher used by the AArch64 bootstrap's mlibc cross build.
 *
 * clang treats argv[0] as the compiler driver name, so a copy named
 * clang++-aarch64-linux-wrapper.exe is enough to select C++ mode. The launcher
 * adds the AArch64 Linux target and, when present, a repository-local clang
 * resource directory containing the AArch64 compiler-rt builtins archive. The
 * latter replaces a machine-global MSYS clang resource overlay.
 */
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int has_cpp_name(const char *name) {
    for (const char *p = name; p && *p; ++p) {
        if (p[0] == '+' && p[1] == '+') return 1;
    }
    return 0;
}

static int local_resource_dir(char *buffer, size_t capacity) {
    char exe[4096];
    DWORD length = GetModuleFileNameA(NULL, exe, (DWORD)sizeof(exe));
    if (length == 0 || length >= sizeof(exe)) return 0;
    char *slash = strrchr(exe, '\\');
    if (!slash) return 0;
    *slash = '\0';
    int written = _snprintf(buffer, capacity, "%s\\aarch64-clang-resource", exe);
    if (written < 0 || (size_t)written >= capacity) return 0;
    DWORD attributes = GetFileAttributesA(buffer);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

int main(int argc, char **argv) {
    int cpp = argc > 0 && argv[0] && has_cpp_name(argv[0]);
    const char *real = cpp ? "C:\\msys64\\clang64\\bin\\clang++.exe"
                           : "C:\\msys64\\clang64\\bin\\clang.exe";

    char resource_argument[4096];
    int add_resource = 0;
    if (local_resource_dir(resource_argument + 0, sizeof(resource_argument))) {
        /* Rebuild the string with the option prefix. */
        char directory[4096];
        memcpy(directory, resource_argument, sizeof(directory));
        int written = _snprintf(resource_argument, sizeof(resource_argument),
                                "-resource-dir=%s", directory);
        add_resource = written > 0 && (size_t)written < sizeof(resource_argument);
    }

    size_t count = (size_t)argc + 4U;
    char **args = (char **)calloc(count, sizeof(char *));
    if (!args) return 1;
    size_t next = 0;
    args[next++] = (char *)real;
    args[next++] = (char *)"--target=aarch64-unknown-linux-gnu";
    if (add_resource) args[next++] = resource_argument;
    for (int i = 1; i < argc; ++i) args[next++] = argv[i];
    args[next] = NULL;

    intptr_t rc = _spawnv(_P_WAIT, real, (const char *const *)args);
    free(args);
    if (rc < 0) {
        perror("spawn clang");
        return 1;
    }
    return (int)rc;
}
