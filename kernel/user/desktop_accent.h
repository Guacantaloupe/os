#ifndef OS_DESKTOP_ACCENT_H
#define OS_DESKTOP_ACCENT_H

#include <stdint.h>
#include "../include/abi/desktop_session.h"

typedef struct {
    uint32_t border;
    uint32_t caption;
    uint32_t selection;
    uint32_t highlight;
} os_desktop_accent_colors_t;

static inline os_desktop_accent_colors_t os_desktop_accent_colors(uint32_t id) {
    static const os_desktop_accent_colors_t colors[OS_DESKTOP_ACCENT_COUNT] = {
        {0xff4d8eb8U, 0xff29465fU, 0xff355d7cU, 0xff74c7f3U},
        {0xff439d91U, 0xff214b48U, 0xff28645dU, 0xff72dbc9U},
        {0xff947fc8U, 0xff41365dU, 0xff594779U, 0xffc3a8ffU},
        {0xffbd9149U, 0xff554322U, 0xff70572cU, 0xffffcf75U},
    };
    return colors[id < OS_DESKTOP_ACCENT_COUNT ? id : OS_DESKTOP_ACCENT_BLUE];
}

/* Version 10 stores the accent in bits 16 through 17 of shell_preferences.
 * Older records leave these bits clear and consequently select blue. */
#define OS_DESKTOP_ACCENT_PREF_SHIFT 16U
#define OS_DESKTOP_ACCENT_PREF_MASK (3U << OS_DESKTOP_ACCENT_PREF_SHIFT)

static inline uint32_t os_desktop_accent_from_preferences(uint32_t preferences) {
    return (preferences & OS_DESKTOP_ACCENT_PREF_MASK) >>
           OS_DESKTOP_ACCENT_PREF_SHIFT;
}

#endif
