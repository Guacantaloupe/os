/*
 * Temporary uid shim for the OS's missing user-identity model.
 *
 * VLC's bin/vlc.c refuses to start when geteuid() == 0 unless the build
 * defines ALLOW_RUN_AS_ROOT; Ubuntu's vlc 3.0.20 package does not.  The OS
 * hardcodes getuid()/geteuid() to 0 and has no setuid syscall, so the launcher
 * preloads this DSO for the unmodified VLC binary.  It must be built as
 * x86-64 ET_DYN and staged at /data/vlc/libvlc-nonroot.so.
 *
 * This is not a security boundary and must be removed once the OS has a
 * real uid model or VLC is rebuilt with ALLOW_RUN_AS_ROOT.
 */
#define _GNU_SOURCE
#include <sys/types.h>
#include <unistd.h>

uid_t getuid(void)
{
    return 1000;
}

uid_t geteuid(void)
{
    return 1000;
}

gid_t getgid(void)
{
    return 1000;
}

gid_t getegid(void)
{
    return 1000;
}
