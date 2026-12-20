/*
 * Minimal no-audio libcanberra compatibility stub for the OS Linux ABI.
 *
 * The OS has no sound server or audio backend yet. This library implements the
 * public libcanberra entry points used by KDE Plasma components so they can
 * build and run without audio; calls are accepted but never play sound.
 */

#include "canberra.h"

#include <stdlib.h>

struct ca_context {
    int unused;
};

struct ca_proplist {
    int unused;
};

int ca_proplist_create(ca_proplist **p)
{
    if (!p)
        return CA_ERROR_INVALID;
    *p = (ca_proplist *)calloc(1, sizeof(ca_proplist));
    return *p ? CA_SUCCESS : CA_ERROR_INVALID;
}

int ca_proplist_destroy(ca_proplist *p)
{
    free(p);
    return CA_SUCCESS;
}

int ca_proplist_sets(ca_proplist *p, const char *key, const char *value)
{
    (void)p;
    (void)key;
    (void)value;
    return CA_SUCCESS;
}

int ca_proplist_setf(ca_proplist *p, const char *key, const char *format, ...)
{
    (void)p;
    (void)key;
    (void)format;
    return CA_SUCCESS;
}

int ca_proplist_set(ca_proplist *p, const char *key, const void *data,
                    size_t nbytes)
{
    (void)p;
    (void)key;
    (void)data;
    (void)nbytes;
    return CA_SUCCESS;
}

int ca_context_create(ca_context **c)
{
    if (!c)
        return CA_ERROR_INVALID;
    *c = (ca_context *)calloc(1, sizeof(ca_context));
    return *c ? CA_SUCCESS : CA_ERROR_INVALID;
}

int ca_context_destroy(ca_context *c)
{
    free(c);
    return CA_SUCCESS;
}

int ca_context_set_driver(ca_context *c, const char *driver)
{
    (void)c;
    (void)driver;
    return CA_SUCCESS;
}

int ca_context_change_device(ca_context *c, const char *device)
{
    (void)c;
    (void)device;
    return CA_SUCCESS;
}

int ca_context_open(ca_context *c)
{
    (void)c;
    return CA_SUCCESS;
}

int ca_context_change_props(ca_context *c, ...)
{
    (void)c;
    return CA_SUCCESS;
}

int ca_context_change_props_full(ca_context *c, ca_proplist *p)
{
    (void)c;
    (void)p;
    return CA_SUCCESS;
}

int ca_context_play_full(ca_context *c, uint32_t id, ca_proplist *p,
                         ca_finish_callback_t cb, void *userdata)
{
    (void)c;
    (void)id;
    (void)p;
    (void)cb;
    (void)userdata;
    return CA_SUCCESS;
}

int ca_context_play(ca_context *c, uint32_t id, ...)
{
    (void)c;
    (void)id;
    return CA_SUCCESS;
}

int ca_context_cache_full(ca_context *c, ca_proplist *p)
{
    (void)c;
    (void)p;
    return CA_SUCCESS;
}

int ca_context_cache(ca_context *c, ...)
{
    (void)c;
    return CA_SUCCESS;
}

int ca_context_cancel(ca_context *c, uint32_t id)
{
    (void)c;
    (void)id;
    return CA_SUCCESS;
}

int ca_context_playing(ca_context *c, uint32_t id, int *playing)
{
    (void)c;
    (void)id;
    if (playing)
        *playing = 0;
    return CA_SUCCESS;
}

const char *ca_strerror(int code)
{
    (void)code;
    return "Audio playback is unavailable (libcanberra compatibility stub)";
}
