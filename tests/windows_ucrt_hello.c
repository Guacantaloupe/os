/*
 * Real Windows Universal CRT console test program.
 *
 * Build it with a UCRT-targeting Windows toolchain (for example the
 * MSYS2 clang64 cc driver).  The resulting PE executable imports the
 * api-ms-win-crt-* API set DLLs and kernel32.dll, so running it exercises
 * the guest ucrtbase.dll and the PE API-set forwarder chain.
 */

#include <stdio.h>

int main(int argc, char **argv) {
    printf("hello from ucrt: argc=%d argv0=%s\n", argc,
           argv && argv[0] ? argv[0] : "(null)");
    return 0;
}
