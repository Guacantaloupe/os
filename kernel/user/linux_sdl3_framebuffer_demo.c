#include <SDL3/SDL.h>
#include <stdio.h>

int main(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printf("SDL3 video init failed: %s\n", SDL_GetError());
        fflush(stdout);
        return 1;
    }

    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(display);
    if (!mode) {
        printf("SDL3 display mode failed: %s\n", SDL_GetError());
        fflush(stdout);
        SDL_Quit();
        return 2;
    }

    SDL_Window *window = SDL_CreateWindow(
        "OS SDL3 framebuffer", mode->w, mode->h,
        SDL_WINDOW_FULLSCREEN);
    if (!window) {
        printf("SDL3 window creation failed: %s\n", SDL_GetError());
        fflush(stdout);
        SDL_Quit();
        return 3;
    }

    SDL_Surface *surface = SDL_GetWindowSurface(window);
    if (!surface) {
        printf("SDL3 window surface failed: %s\n", SDL_GetError());
        fflush(stdout);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 4;
    }

    bool ok = SDL_FillSurfaceRect(
        surface, NULL, SDL_MapSurfaceRGB(surface, 12, 20, 36));
    const int bars = 8;
    for (int i = 0; ok && i < bars; ++i) {
        SDL_Rect rect = {
            .x = (surface->w * i) / bars,
            .y = surface->h / 3,
            .w = surface->w / bars,
            .h = surface->h / 3,
        };
        Uint8 red = (Uint8)(35 + i * 24);
        Uint8 green = (Uint8)(90 + i * 14);
        Uint8 blue = (Uint8)(180 - i * 12);
        ok = SDL_FillSurfaceRect(
            surface, &rect, SDL_MapSurfaceRGB(surface, red, green, blue));
    }
    if (ok) ok = SDL_UpdateWindowSurface(window);
    if (ok)
        printf("SDL3 framebuffer drawing and presentation PASS (%d x %d)\n",
               surface->w, surface->h);
    else
        printf("SDL3 framebuffer presentation failed: %s\n", SDL_GetError());
    fflush(stdout);

    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? 0 : 5;
}
