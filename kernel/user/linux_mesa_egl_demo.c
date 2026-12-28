#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <SDL3/SDL.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*gl_clear_color_fn)(float red, float green, float blue,
                                 float alpha);
typedef void (*gl_clear_fn)(unsigned int mask);
typedef void (*gl_read_pixels_fn)(int x, int y, int width, int height,
                                  unsigned int format, unsigned int type,
                                  void *pixels);
typedef void (*gl_finish_fn)(void);
typedef const unsigned char *(*gl_get_string_fn)(unsigned int name);

#define GL_COLOR_BUFFER_BIT 0x00004000u
#define GL_RGBA 0x1908u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_RENDERER 0x1F01u
#define GL_VERSION 0x1F02u
#define GL_SHADING_LANGUAGE_VERSION 0x8B8Cu

static int fail(const char *message)
{
    fprintf(stderr, "Mesa EGL demo: %s\n", message);
    fflush(stderr);
    return 1;
}

int main(void)
{
    fprintf(stderr, "Mesa demo: entered main\n");
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface pbuffer = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    SDL_Window *window = NULL;
    SDL_Surface *surface = NULL;
    unsigned char *pixels = NULL;
    int result = 1;
    EGLint major = 0, minor = 0;

    if (!SDL_Init(SDL_INIT_VIDEO))
        return fail(SDL_GetError());
    fprintf(stderr, "Mesa demo: SDL video initialized\n");

    SDL_DisplayID display_id = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(display_id);
    if (!mode || mode->w <= 0 || mode->h <= 0) {
        fail("no usable framebuffer display mode");
        goto cleanup;
    }

    window = SDL_CreateWindow("OS Mesa softpipe", mode->w, mode->h,
                              SDL_WINDOW_FULLSCREEN);
    if (!window) {
        fail(SDL_GetError());
        goto cleanup;
    }
    surface = SDL_GetWindowSurface(window);
    if (!surface) {
        fail(SDL_GetError());
        goto cleanup;
    }
    fprintf(stderr, "Mesa demo: framebuffer surface ready\n");

    display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,
                                    EGL_DEFAULT_DISPLAY, NULL);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor)) {
        fail("surfaceless EGL initialization failed");
        goto cleanup;
    }
    fprintf(stderr, "Mesa demo: EGL initialized\n");

    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config = NULL;
    EGLint config_count = 0;
    if (!eglChooseConfig(display, config_attributes, &config, 1,
                         &config_count) || config_count != 1 ||
        !eglBindAPI(EGL_OPENGL_API)) {
        fail("no pbuffer OpenGL EGL configuration");
        goto cleanup;
    }
    fprintf(stderr, "Mesa demo: EGL config selected\n");

    const EGLint pbuffer_attributes[] = {
        EGL_WIDTH, surface->w,
        EGL_HEIGHT, surface->h,
        EGL_NONE
    };
    pbuffer = eglCreatePbufferSurface(display, config, pbuffer_attributes);
    fprintf(stderr, "Mesa demo: pbuffer %s\n",
            pbuffer == EGL_NO_SURFACE ? "failed" : "created");
    const EGLint core_context_attributes[] = {
        EGL_CONTEXT_MAJOR_VERSION, 4,
        EGL_CONTEXT_MINOR_VERSION, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
        EGL_NONE
    };
    context = eglCreateContext(display, config, EGL_NO_CONTEXT,
                               core_context_attributes);
    if (context == EGL_NO_CONTEXT) {
        fprintf(stderr, "Mesa demo: OpenGL 4.3 core unavailable (0x%x); "
                        "trying default context\n", (unsigned)eglGetError());
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, NULL);
    }
    fprintf(stderr, "Mesa demo: context %s\n",
            context == EGL_NO_CONTEXT ? "failed" : "created");
    fprintf(stderr, "Mesa demo: making context current\n");
    if (pbuffer == EGL_NO_SURFACE || context == EGL_NO_CONTEXT ||
        !eglMakeCurrent(display, pbuffer, pbuffer, context)) {
        fail("failed to create or activate the Mesa pbuffer context");
        goto cleanup;
    }
    fprintf(stderr, "Mesa demo: EGL context current\n");

    gl_clear_color_fn clear_color =
        (gl_clear_color_fn)eglGetProcAddress("glClearColor");
    gl_clear_fn clear = (gl_clear_fn)eglGetProcAddress("glClear");
    gl_read_pixels_fn read_pixels =
        (gl_read_pixels_fn)eglGetProcAddress("glReadPixels");
    gl_finish_fn finish = (gl_finish_fn)eglGetProcAddress("glFinish");
    gl_get_string_fn get_string =
        (gl_get_string_fn)eglGetProcAddress("glGetString");
    if (!clear_color || !clear || !read_pixels || !finish || !get_string) {
        fail("Mesa did not expose the required OpenGL entry points");
        goto cleanup;
    }
    const unsigned char *renderer = get_string(GL_RENDERER);
    const unsigned char *version = get_string(GL_VERSION);
    const char *renderer_text = renderer ? (const char *)renderer : "(null)";
    fprintf(stderr, "Mesa demo: renderer=%s\n", renderer_text);
    fprintf(stderr, "Mesa demo: version=%s\n",
            version ? (const char *)version : "(null)");
    const unsigned char *glsl = get_string(GL_SHADING_LANGUAGE_VERSION);
    fprintf(stderr, "Mesa demo: glsl=%s\n",
            glsl ? (const char *)glsl : "(null)");
    const char *renderer_tag =
        renderer && strstr(renderer_text, "virgl") ? "virgl" : "softpipe";
    fprintf(stderr, "Mesa demo: GL entry points resolved\n");

    if (surface->w <= 0 || surface->h <= 0 ||
        surface->w > INT_MAX / 4 ||
        (size_t)surface->w > SIZE_MAX / 4u / (size_t)surface->h) {
        fail("framebuffer dimensions overflow the pixel buffer");
        goto cleanup;
    }
    size_t pixel_bytes = (size_t)surface->w * (size_t)surface->h * 4u;
    pixels = (unsigned char *)malloc(pixel_bytes);
    if (!pixels) {
        fail("could not allocate the rendered image buffer");
        goto cleanup;
    }

    clear_color(0.08f, 0.28f, 0.72f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT);
    finish();
    read_pixels(0, 0, surface->w, surface->h, GL_RGBA, GL_UNSIGNED_BYTE,
                pixels);
    fprintf(stderr, "Mesa demo: readback=%u,%u,%u,%u\n",
            pixels[0], pixels[1], pixels[2], pixels[3]);
    if (pixels[0] < 18 || pixels[0] > 22 ||
        pixels[1] < 69 || pixels[1] > 73 ||
        pixels[2] < 181 || pixels[2] > 185 ||
        pixels[3] != 255) {
        fail("unexpected clear-color readback");
        goto cleanup;
    }
    fprintf(stderr, "Mesa demo: %s render complete\n", renderer_tag);

    if (!SDL_LockSurface(surface)) {
        fail(SDL_GetError());
        goto cleanup;
    }
    bool converted = SDL_ConvertPixels(
        surface->w, surface->h, SDL_PIXELFORMAT_RGBA32, pixels,
        surface->w * 4, surface->format, surface->pixels, surface->pitch);
    SDL_UnlockSurface(surface);
    if (!converted || !SDL_UpdateWindowSurface(window)) {
        fail(SDL_GetError());
        goto cleanup;
    }

    printf("Mesa EGL %d.%d %s rendered and presented %d x %d\n",
           major, minor, renderer_tag, surface->w, surface->h);
    fflush(stdout);
    result = 0;

cleanup:
    free(pixels);
    if (display != EGL_NO_DISPLAY) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(display, pbuffer);
        eglTerminate(display);
    }
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
