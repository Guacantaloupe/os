/* OS SDL video driver. This is a local SDL port and is not upstream. */
#include "SDL_internal.h"

#ifdef SDL_VIDEO_DRIVER_OS

#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../SDL_surface_c.h"
#include "../../events/SDL_events_c.h"
#include "../../events/SDL_keyboard_c.h"
#include "../../events/SDL_mouse_c.h"
#include "../../events/SDL_windowevents_c.h"
#include "../../SDL_properties_c.h"
#include "linux_display.h"
#include <unistd.h>
#include <limits.h>
#include <stdint.h>

#define OS_NAME "os"
#define OS_FB_SURFACE "SDL.internal.os.framebuffer"

static os_linux_display_info_t OS_display;
static SDL_PixelFormat OS_format;
static volatile uint8_t *OS_pixels;
static bool OS_mapped;
static bool OS_mouse_added;
static SDL_Window *OS_active_window;

struct SDL_WindowData {
    SDL_Window *window;
};

static void OS_DeleteDevice(SDL_VideoDevice *device)
{
    SDL_free(device);
}

static bool OS_QueryDisplay(os_linux_display_info_t *info)
{
    SDL_zero(*info);
    if (syscall(OS_LINUX_SYS_DISPLAY_INFO, (long)info) != 0) {
        return false;
    }
    if (info->size < sizeof(*info) || !info->width || !info->height ||
        info->width > INT_MAX || info->height > INT_MAX ||
        info->pitch_bytes < info->width * 4 || info->pitch_bytes > INT_MAX ||
        info->mapping_pages > UINT64_MAX / 4096 ||
        info->mapping_base != OS_LINUX_DISPLAY_MAP_BASE ||
        (info->mapping_pages && info->mapping_offset >= 4096) ||
        (info->mapping_pages &&
         (info->height > (UINT64_MAX - info->mapping_offset) /
                             info->pitch_bytes ||
          info->mapping_offset + info->pitch_bytes * info->height >
              info->mapping_pages * 4096)) ||
        (!info->mapping_pages && info->mapping_offset != 0)) {
        return false;
    }
    return true;
}

static bool OS_Available(const char *drivername)
{
    os_linux_display_info_t info;
    const char *hint = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
    if (hint && SDL_strstr(hint, drivername) == NULL) {
        return false;
    }
    return OS_QueryDisplay(&info);
}

static bool OS_VideoInit(SDL_VideoDevice *_this)
{
    SDL_DisplayMode mode;
    OS_mapped = false;
    OS_pixels = NULL;
    if (!OS_QueryDisplay(&OS_display)) {
        return SDL_SetError("OS framebuffer is not available to this process");
    }
    OS_format = SDL_GetPixelFormatForMasks(
        32, OS_display.red_mask, OS_display.green_mask,
        OS_display.blue_mask, 0);
    if (OS_format == SDL_PIXELFORMAT_UNKNOWN) {
        return SDL_SetError("Unsupported OS framebuffer pixel format");
    }
    if (OS_display.mapping_pages &&
        syscall(OS_LINUX_SYS_DISPLAY_MAP) == 0) {
        OS_mapped = true;
        OS_pixels = (volatile uint8_t *)(uintptr_t)(
            OS_LINUX_DISPLAY_MAP_BASE + OS_display.mapping_offset);
    }

    SDL_zero(mode);
    mode.format = OS_format;
    mode.w = (int)OS_display.width;
    mode.h = (int)OS_display.height;
    if (SDL_AddBasicVideoDisplay(&mode) == 0) {
        if (OS_mapped) {
            (void)syscall(OS_LINUX_SYS_DISPLAY_UNMAP);
            OS_mapped = false;
            OS_pixels = NULL;
        }
        return false;
    }
    return true;
}

static void OS_VideoQuit(SDL_VideoDevice *_this)
{
    if (OS_mouse_added) {
        SDL_RemoveMouse(SDL_DEFAULT_MOUSE_ID);
        OS_mouse_added = false;
    }
    if (OS_mapped) {
        (void)syscall(OS_LINUX_SYS_DISPLAY_UNMAP);
    }
    OS_mapped = false;
    OS_pixels = NULL;
    SDL_zero(OS_display);
}

static bool OS_CreateWindow(SDL_VideoDevice *_this, SDL_Window *window,
                                 SDL_PropertiesID create_props)
{
    /* SDL core enforces VIDEO_DEVICE_CAPS_FULLSCREEN_ONLY and stores the
     * requested fullscreen state in pending_flags until creation completes.
     * SDL_WINDOW_FULLSCREEN is therefore not present in window->flags yet. */
    if (OS_active_window) {
        return SDL_SetError("OS supports one display window at a time");
    }
    SDL_WindowData *data = SDL_calloc(1, sizeof(*data));
    if (!data) {
        return false;
    }
    data->window = window;
    window->internal = data;
    OS_active_window = window;
    window->x = 0;
    window->y = 0;
    window->w = (int)OS_display.width;
    window->h = (int)OS_display.height;
    return true;
}

static void OS_DestroyWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_free(window->internal);
    window->internal = NULL;
    if (OS_active_window == window) OS_active_window = NULL;
}

static bool OS_SetDisplayMode(SDL_VideoDevice *_this,
                                   SDL_VideoDisplay *display,
                                   SDL_DisplayMode *mode)
{
    if (mode->w != (int)OS_display.width ||
        mode->h != (int)OS_display.height ||
        mode->format != OS_format) {
        return SDL_SetError("OS framebuffer mode switching is unavailable");
    }
    return true;
}

static void OS_SetWindowSize(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED,
                        window->pending.w, window->pending.h);
}

static bool OS_CreateWindowFramebuffer(SDL_VideoDevice *_this,
                                             SDL_Window *window,
                                             SDL_PixelFormat *format,
                                             void **pixels, int *pitch)
{
    int w, h;
    SDL_Surface *surface;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    if (w <= 0 || h <= 0 || w > OS_display.width ||
        h > OS_display.height) {
        return SDL_SetError("OS framebuffer window exceeds the display");
    }
    surface = SDL_CreateSurface(w, h, OS_format);
    if (!surface) {
        return false;
    }
    if (!SDL_SetPointerProperty(SDL_GetWindowProperties(window),
                                OS_FB_SURFACE, surface)) {
        SDL_DestroySurface(surface);
        return false;
    }
    *format = OS_format;
    *pixels = surface->pixels;
    *pitch = surface->pitch;
    return true;
}

static bool OS_UpdateWindowFramebuffer(SDL_VideoDevice *_this,
                                             SDL_Window *window,
                                             const SDL_Rect *rects,
                                             int numrects)
{
    SDL_Surface *surface = SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), OS_FB_SURFACE, NULL);
    SDL_Rect full;
    if (!surface) {
        return SDL_SetError("OS window framebuffer is unavailable");
    }
    if (!OS_mapped) {
        if (syscall(OS_LINUX_SYS_DISPLAY_PRESENT,
                    (long)surface->pixels, (long)surface->pitch,
                    (long)surface->w, (long)surface->h) != 0) {
            return SDL_SetError("Could not present OS framebuffer");
        }
        return true;
    }
    if (!OS_pixels) {
        return SDL_SetError("OS framebuffer mapping is unavailable");
    }
    if (!rects || numrects <= 0) {
        full = (SDL_Rect){ 0, 0, surface->w, surface->h };
        rects = &full;
        numrects = 1;
    }
    for (int i = 0; i < numrects; ++i) {
        int64_t left = rects[i].x;
        int64_t top = rects[i].y;
        int64_t right = left + rects[i].w;
        int64_t bottom = top + rects[i].h;
        if (rects[i].w <= 0 || rects[i].h <= 0 ||
            right <= 0 || bottom <= 0 || left >= surface->w ||
            top >= surface->h) {
            continue;
        }
        int x0 = (int)SDL_max(left, 0);
        int y0 = (int)SDL_max(top, 0);
        int x1 = (int)SDL_min(right, surface->w);
        int y1 = (int)SDL_min(bottom, surface->h);
        for (int y = y0; y < y1; ++y) {
            const uint8_t *src = (const uint8_t *)surface->pixels +
                                 (size_t)y * surface->pitch + (size_t)x0 * 4;
            volatile uint8_t *dst = OS_pixels +
                (size_t)y * OS_display.pitch_bytes + (size_t)x0 * 4;
            for (int x = x0; x < x1; ++x) {
                for (int byte = 0; byte < 4; ++byte) {
                    *dst++ = *src++;
                }
            }
        }
    }
    return true;
}

static void OS_DestroyWindowFramebuffer(SDL_VideoDevice *_this,
                                              SDL_Window *window)
{
    SDL_Surface *surface = SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), OS_FB_SURFACE, NULL);
    if (surface) SDL_DestroySurface(surface);
    SDL_ClearProperty(SDL_GetWindowProperties(window), OS_FB_SURFACE);
}

static void OS_PumpEvents(SDL_VideoDevice *_this)
{
    os_linux_input_event_t events[16];
    long count = syscall(OS_LINUX_SYS_INPUT_READ, (long)events,
                         (long)SDL_arraysize(events));
    if (count <= 0) {
        return;
    }
    if ((size_t)count > SDL_arraysize(events)) {
        count = (long)SDL_arraysize(events);
    }
    for (long i = 0; i < count; ++i) {
        if (events[i].type == OS_LINUX_INPUT_EVENT_STATE_RESET) {
            int num_keys = 0;
            const bool *key_state = SDL_GetKeyboardState(&num_keys);
            for (int key = 0; key < num_keys; ++key) {
                if (key_state[key]) {
                    SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0,
                                        (SDL_Scancode)key, false);
                }
            }
            if (OS_mouse_added && OS_active_window) {
                Uint32 buttons = SDL_GetMouseState(NULL, NULL);
                for (Uint8 button = SDL_BUTTON_LEFT;
                     button <= SDL_BUTTON_RIGHT; ++button) {
                    if (buttons & SDL_BUTTON_MASK(button)) {
                        SDL_SendMouseButton(0, OS_active_window,
                                            SDL_DEFAULT_MOUSE_ID, button,
                                            false);
                    }
                }
            }
            continue;
        }
        if (events[i].type != OS_LINUX_INPUT_EVENT_KEY) {
            if (OS_active_window &&
                events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_MOTION) {
                if (!OS_mouse_added) {
                    SDL_AddMouse(SDL_DEFAULT_MOUSE_ID, "i8042 PS/2 mouse");
                    OS_mouse_added = true;
                }
                SDL_SendMouseMotion(0, OS_active_window,
                                    SDL_DEFAULT_MOUSE_ID, true,
                                    (float)events[i].x, (float)events[i].y);
            } else if (OS_active_window &&
                       events[i].type == OS_LINUX_INPUT_EVENT_MOUSE_BUTTON) {
                if (!OS_mouse_added) {
                    SDL_AddMouse(SDL_DEFAULT_MOUSE_ID, "i8042 PS/2 mouse");
                    OS_mouse_added = true;
                }
                SDL_SendMouseButton(0, OS_active_window,
                                    SDL_DEFAULT_MOUSE_ID,
                                    (Uint8)events[i].code,
                                    events[i].value != 0);
            }
            continue;
        }

        const bool extended =
            (events[i].code & OS_LINUX_INPUT_KEY_EXTENDED) != 0;
        const uint32_t code = events[i].code & ~OS_LINUX_INPUT_KEY_EXTENDED;
        SDL_Scancode scancode = SDL_SCANCODE_UNKNOWN;
        if (extended) {
            switch (code) {
            case 0x1C: scancode = SDL_SCANCODE_KP_ENTER; break;
            case 0x1D: scancode = SDL_SCANCODE_RCTRL; break;
            case 0x35: scancode = SDL_SCANCODE_KP_DIVIDE; break;
            case 0x38: scancode = SDL_SCANCODE_RALT; break;
            case 0x47: scancode = SDL_SCANCODE_HOME; break;
            case 0x48: scancode = SDL_SCANCODE_UP; break;
            case 0x49: scancode = SDL_SCANCODE_PAGEUP; break;
            case 0x4B: scancode = SDL_SCANCODE_LEFT; break;
            case 0x4D: scancode = SDL_SCANCODE_RIGHT; break;
            case 0x4F: scancode = SDL_SCANCODE_END; break;
            case 0x50: scancode = SDL_SCANCODE_DOWN; break;
            case 0x51: scancode = SDL_SCANCODE_PAGEDOWN; break;
            case 0x52: scancode = SDL_SCANCODE_INSERT; break;
            case 0x53: scancode = SDL_SCANCODE_DELETE; break;
            case 0x5B: scancode = SDL_SCANCODE_LGUI; break;
            case 0x5C: scancode = SDL_SCANCODE_RGUI; break;
            case 0x5D: scancode = SDL_SCANCODE_APPLICATION; break;
            default: break;
            }
        } else {
            switch (code) {
            case 0x01: scancode = SDL_SCANCODE_ESCAPE; break;
            case 0x02: scancode = SDL_SCANCODE_1; break;
            case 0x03: scancode = SDL_SCANCODE_2; break;
            case 0x04: scancode = SDL_SCANCODE_3; break;
            case 0x05: scancode = SDL_SCANCODE_4; break;
            case 0x06: scancode = SDL_SCANCODE_5; break;
            case 0x07: scancode = SDL_SCANCODE_6; break;
            case 0x08: scancode = SDL_SCANCODE_7; break;
            case 0x09: scancode = SDL_SCANCODE_8; break;
            case 0x0A: scancode = SDL_SCANCODE_9; break;
            case 0x0B: scancode = SDL_SCANCODE_0; break;
            case 0x0C: scancode = SDL_SCANCODE_MINUS; break;
            case 0x0D: scancode = SDL_SCANCODE_EQUALS; break;
            case 0x0E: scancode = SDL_SCANCODE_BACKSPACE; break;
            case 0x0F: scancode = SDL_SCANCODE_TAB; break;
            case 0x10: scancode = SDL_SCANCODE_Q; break;
            case 0x11: scancode = SDL_SCANCODE_W; break;
            case 0x12: scancode = SDL_SCANCODE_E; break;
            case 0x13: scancode = SDL_SCANCODE_R; break;
            case 0x14: scancode = SDL_SCANCODE_T; break;
            case 0x15: scancode = SDL_SCANCODE_Y; break;
            case 0x16: scancode = SDL_SCANCODE_U; break;
            case 0x17: scancode = SDL_SCANCODE_I; break;
            case 0x18: scancode = SDL_SCANCODE_O; break;
            case 0x19: scancode = SDL_SCANCODE_P; break;
            case 0x1A: scancode = SDL_SCANCODE_LEFTBRACKET; break;
            case 0x1B: scancode = SDL_SCANCODE_RIGHTBRACKET; break;
            case 0x1C: scancode = SDL_SCANCODE_RETURN; break;
            case 0x1D: scancode = SDL_SCANCODE_LCTRL; break;
            case 0x1E: scancode = SDL_SCANCODE_A; break;
            case 0x1F: scancode = SDL_SCANCODE_S; break;
            case 0x20: scancode = SDL_SCANCODE_D; break;
            case 0x21: scancode = SDL_SCANCODE_F; break;
            case 0x22: scancode = SDL_SCANCODE_G; break;
            case 0x23: scancode = SDL_SCANCODE_H; break;
            case 0x24: scancode = SDL_SCANCODE_J; break;
            case 0x25: scancode = SDL_SCANCODE_K; break;
            case 0x26: scancode = SDL_SCANCODE_L; break;
            case 0x27: scancode = SDL_SCANCODE_SEMICOLON; break;
            case 0x28: scancode = SDL_SCANCODE_APOSTROPHE; break;
            case 0x29: scancode = SDL_SCANCODE_GRAVE; break;
            case 0x2A: scancode = SDL_SCANCODE_LSHIFT; break;
            case 0x2B: scancode = SDL_SCANCODE_BACKSLASH; break;
            case 0x2C: scancode = SDL_SCANCODE_Z; break;
            case 0x2D: scancode = SDL_SCANCODE_X; break;
            case 0x2E: scancode = SDL_SCANCODE_C; break;
            case 0x2F: scancode = SDL_SCANCODE_V; break;
            case 0x30: scancode = SDL_SCANCODE_B; break;
            case 0x31: scancode = SDL_SCANCODE_N; break;
            case 0x32: scancode = SDL_SCANCODE_M; break;
            case 0x33: scancode = SDL_SCANCODE_COMMA; break;
            case 0x34: scancode = SDL_SCANCODE_PERIOD; break;
            case 0x35: scancode = SDL_SCANCODE_SLASH; break;
            case 0x36: scancode = SDL_SCANCODE_RSHIFT; break;
            case 0x38: scancode = SDL_SCANCODE_LALT; break;
            case 0x39: scancode = SDL_SCANCODE_SPACE; break;
            case 0x3A: scancode = SDL_SCANCODE_CAPSLOCK; break;
            case 0x3B: scancode = SDL_SCANCODE_F1; break;
            case 0x3C: scancode = SDL_SCANCODE_F2; break;
            case 0x3D: scancode = SDL_SCANCODE_F3; break;
            case 0x3E: scancode = SDL_SCANCODE_F4; break;
            case 0x3F: scancode = SDL_SCANCODE_F5; break;
            case 0x40: scancode = SDL_SCANCODE_F6; break;
            case 0x41: scancode = SDL_SCANCODE_F7; break;
            case 0x42: scancode = SDL_SCANCODE_F8; break;
            case 0x43: scancode = SDL_SCANCODE_F9; break;
            case 0x44: scancode = SDL_SCANCODE_F10; break;
            case 0x45: scancode = SDL_SCANCODE_NUMLOCKCLEAR; break;
            case 0x46: scancode = SDL_SCANCODE_SCROLLLOCK; break;
            case 0x47: scancode = SDL_SCANCODE_KP_7; break;
            case 0x48: scancode = SDL_SCANCODE_KP_8; break;
            case 0x49: scancode = SDL_SCANCODE_KP_9; break;
            case 0x4A: scancode = SDL_SCANCODE_KP_MINUS; break;
            case 0x4B: scancode = SDL_SCANCODE_KP_4; break;
            case 0x4C: scancode = SDL_SCANCODE_KP_5; break;
            case 0x4D: scancode = SDL_SCANCODE_KP_6; break;
            case 0x4E: scancode = SDL_SCANCODE_KP_PLUS; break;
            case 0x4F: scancode = SDL_SCANCODE_KP_1; break;
            case 0x50: scancode = SDL_SCANCODE_KP_2; break;
            case 0x51: scancode = SDL_SCANCODE_KP_3; break;
            case 0x52: scancode = SDL_SCANCODE_KP_0; break;
            case 0x53: scancode = SDL_SCANCODE_KP_PERIOD; break;
            case 0x57: scancode = SDL_SCANCODE_F11; break;
            case 0x58: scancode = SDL_SCANCODE_F12; break;
            default: break;
            }
        }
        SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, (int)events[i].code,
                            scancode, events[i].value != 0);
    }
}

static SDL_VideoDevice *OS_CreateDevice(void)
{
    SDL_VideoDevice *device;
    if (!OS_Available(OS_NAME)) return NULL;
    device = SDL_calloc(1, sizeof(*device));
    if (!device) return NULL;
    device->VideoInit = OS_VideoInit;
    device->VideoQuit = OS_VideoQuit;
    device->SetDisplayMode = OS_SetDisplayMode;
    device->PumpEvents = OS_PumpEvents;
    device->CreateWindowFramebuffer = OS_CreateWindowFramebuffer;
    device->UpdateWindowFramebuffer = OS_UpdateWindowFramebuffer;
    device->DestroyWindowFramebuffer = OS_DestroyWindowFramebuffer;
    device->CreateSDLWindow = OS_CreateWindow;
    device->DestroyWindow = OS_DestroyWindow;
    device->SetWindowSize = OS_SetWindowSize;
    device->device_caps = VIDEO_DEVICE_CAPS_FULLSCREEN_ONLY;
    device->free = OS_DeleteDevice;
    return device;
}

VideoBootStrap OS_bootstrap = {
    OS_NAME, "OS boot framebuffer driver",
    OS_CreateDevice, NULL, false
};

#endif /* SDL_VIDEO_DRIVER_OS */
