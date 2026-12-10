#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "lvgl.h"
#include "panel_gui.h"

int main(int argc, char **argv)
{
    int size = 720;
    unsigned long duration_ms = 0;
    const char *screenshot = NULL;
    for(int i = 1; i < argc; ++i) {
        if(strcmp(argv[i], "--p4") == 0) size = 720;
        else if(strcmp(argv[i], "--s3") == 0) size = 480;
        else if(strcmp(argv[i], "--smoke-test") == 0) duration_ms = 3000;
        else if(strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            screenshot = argv[++i];
            duration_ms = 100;
        }
        else {
            fprintf(stderr, "Usage: %s [--p4|--s3] [--smoke-test] [--screenshot output.bmp]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    /* Check video availability before LVGL's SDL driver creates its window. */
    if(SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "Cannot initialize SDL video: %s\n", SDL_GetError());
        return EXIT_FAILURE;
    }
    lv_init();
    lv_display_t *display = lv_sdl_window_create(size, size);
    if(display == NULL || lv_sdl_window_get_renderer(display) == NULL) {
        fprintf(stderr, "Cannot create desktop display: %s\n", SDL_GetError());
        lv_deinit();
        SDL_Quit();
        return EXIT_FAILURE;
    }
    lv_sdl_window_set_title(display, "Aquarea Panel — Desktop");
    lv_sdl_window_set_resizeable(display, false);
    lv_sdl_mouse_create();
    panel_gui_start();
    uint32_t started = SDL_GetTicks();
    while(duration_ms == 0 || (uint32_t)(SDL_GetTicks() - started) < duration_ms) {
        uint32_t delay = lv_timer_handler();
        SDL_Delay(delay > 10 ? 10 : (delay == 0 ? 1 : delay));
    }
    if(screenshot != NULL) {
        SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer *renderer = lv_sdl_window_get_renderer(display);
        if(surface == NULL || SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_ARGB8888,
                                                   surface->pixels, surface->pitch) != 0 ||
           SDL_SaveBMP(surface, screenshot) != 0) {
            fprintf(stderr, "Cannot save screenshot: %s\n", SDL_GetError());
            SDL_FreeSurface(surface);
            lv_deinit();
            SDL_Quit();
            return EXIT_FAILURE;
        }
        SDL_FreeSurface(surface);
    }
    lv_deinit();
    SDL_Quit();
    puts("Desktop smoke test completed.");
    return EXIT_SUCCESS;
}
