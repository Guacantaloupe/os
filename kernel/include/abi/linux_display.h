#ifndef KERNEL_ABI_LINUX_DISPLAY_H
#define KERNEL_ABI_LINUX_DISPLAY_H

#include <stdint.h>

/* OS Linux extension syscalls, outside the upstream Linux syscall table. */
#define OS_LINUX_SYS_DISPLAY_INFO 0x7fff0001UL
#define OS_LINUX_SYS_DISPLAY_MAP  0x7fff0002UL
#define OS_LINUX_SYS_DISPLAY_UNMAP 0x7fff0003UL
#define OS_LINUX_SYS_DISPLAY_PRESENT 0x7fff0004UL
#define OS_LINUX_SYS_INPUT_READ 0x7fff0005UL
#define OS_LINUX_DISPLAY_MAP_BASE 0x0000004000000000ULL

#define OS_LINUX_INPUT_EVENT_KEY 1U
#define OS_LINUX_INPUT_EVENT_MOUSE_MOTION 2U
#define OS_LINUX_INPUT_EVENT_MOUSE_BUTTON 3U
#define OS_LINUX_INPUT_EVENT_STATE_RESET 4U
#define OS_LINUX_INPUT_EVENT_MOUSE_AXIS 5U
#define OS_LINUX_INPUT_EVENT_TOUCH 6U
#define OS_LINUX_TOUCH_PHASE_UP 0U
#define OS_LINUX_TOUCH_PHASE_DOWN 1U
#define OS_LINUX_TOUCH_PHASE_MOTION 2U
#define OS_LINUX_TOUCH_MAX_CONTACTS 16U
#define OS_LINUX_TOUCH_COORD_MAX 65535U
#define OS_LINUX_INPUT_KEY_EXTENDED 0x80U
#define OS_LINUX_MOUSE_AXIS_VERTICAL 0U
#define OS_LINUX_MOUSE_AXIS_HORIZONTAL 1U
#define OS_LINUX_MOUSE_BUTTON_LEFT 1U
#define OS_LINUX_MOUSE_BUTTON_MIDDLE 2U
#define OS_LINUX_MOUSE_BUTTON_RIGHT 3U
#define OS_LINUX_MOUSE_BUTTON_SIDE 4U
#define OS_LINUX_MOUSE_BUTTON_EXTRA 5U

typedef struct {
    uint32_t type;
    uint32_t code;  /* Key scan code, mouse button/axis, or touch contact ID. */
    int32_t value;  /* Button state, wheel detents, or touch phase. */
    uint32_t reserved;
    int32_t x;      /* Relative mouse delta; normalized 0..65535 for touch. */
    int32_t y;
} os_linux_input_event_t;

_Static_assert(sizeof(os_linux_input_event_t) == 24,
               "OS input event ABI layout changed");

typedef struct {
    uint32_t size;
    uint32_t reserved;
    uint64_t width;
    uint64_t height;
    uint64_t pitch_bytes;
    uint64_t mapping_pages;
    uint64_t mapping_offset;
    uint64_t mapping_base;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
} os_linux_display_info_t;

#endif
