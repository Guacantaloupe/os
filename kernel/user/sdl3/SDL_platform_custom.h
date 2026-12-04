#ifndef KERNEL_USER_SDL3_PLATFORM_CUSTOM_H
#define KERNEL_USER_SDL3_PLATFORM_CUSTOM_H

/* SDL applications use this OS's Linux/POSIX syscall personality, but SDL's
 * Linux backend assumes kernel interfaces that are not part of the current
 * ABI slice (for example SYS_gettid). Keep POSIX feature detection while
 * selecting the generic custom-OS path for SDL-specific behavior. */
#define SDL_PLATFORM_CUSTOM_OS 1
#include <SDL3/SDL_platform_defines.h>
#undef SDL_PLATFORM_LINUX
#define SDL_PLATFORM_OS 1

#endif
