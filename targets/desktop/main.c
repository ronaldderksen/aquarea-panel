#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <SDL.h>
#include "lvgl.h"
#include "panel_gui.h"
#include "panel_heishamon.h"
#include "panel_mqtt_desktop.h"
#include "panel_mqtt_forward.h"
#include "panel_settings.h"

static volatile sig_atomic_t stop_requested;

static void request_stop(int signal_number)
{
    (void)signal_number;
    stop_requested = 1;
}

int main(int argc, char **argv)
{
    int size = 720;
    const char *prefix = PANEL_HEISHAMON_DEFAULT_PREFIX;
    uint64_t stale_ms = PANEL_HEISHAMON_DEFAULT_STALE_MS;
    unsigned long duration_ms = 0;
    const char *screenshot = NULL;
    const char *forward = NULL;
    int forward_port = 1883;
    bool forward_port_set = false;
    for(int i = 1; i < argc; ++i) {
        if(strcmp(argv[i], "--p4") == 0) size = 720;
        else if(strcmp(argv[i], "--s3") == 0) size = 480;
        else if(strcmp(argv[i], "--forward") == 0 && i + 1 < argc) forward = argv[++i];
        else if(strcmp(argv[i], "--forward-port") == 0 && i + 1 < argc) {
            char *end;
            long port = strtol(argv[++i], &end, 10);
            if (!*argv[i] || *end || port < 1 || port > 65535) {
                fprintf(stderr, "Forward port must be between 1 and 65535\n");
                return EXIT_FAILURE;
            }
            forward_port = (int)port;
            forward_port_set = true;
        }
        else if(strcmp(argv[i], "--prefix") == 0 && i + 1 < argc) prefix = argv[++i];
        else if(strcmp(argv[i], "--stale-seconds") == 0 && i + 1 < argc) {
            char *end;
            unsigned long seconds = strtoul(argv[++i], &end, 10);
            if (*end || seconds < 1 || seconds > 86400) {
                fprintf(stderr, "Expiry must be between 1 and 86400 seconds\n");
                return EXIT_FAILURE;
            }
            stale_ms = (uint64_t)seconds * 1000;
        }
        else if(strcmp(argv[i], "--smoke-test") == 0) duration_ms = 3000;
        else if(strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            screenshot = argv[++i];
            duration_ms = 100;
        }
        else {
            fprintf(stderr, "Usage: %s [--p4|--s3] [--smoke-test] [--screenshot output.bmp] [--prefix topic] [--stale-seconds seconds] [--forward IP [--forward-port PORT]]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (forward_port_set && !forward) {
        fprintf(stderr, "--forward-port requires --forward IP\n");
        return EXIT_FAILURE;
    }
    if (!panel_heishamon_configure(prefix, stale_ms)) {
        fprintf(stderr, "Invalid HeishaMon prefix (1-96 bytes; no wildcards or leading/trailing slash)\n");
        return EXIT_FAILURE;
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
    lv_group_t *input_group = lv_group_create();
    lv_group_set_default(input_group);
    lv_indev_set_group(lv_sdl_keyboard_create(), input_group);
    panel_settings_init();
    panel_gui_start();
    if (atexit(panel_settings_stop) != 0 || !panel_settings_start()) {
        fprintf(stderr, "Cannot start HeishaMon settings worker\n");
        lv_deinit();
        SDL_Quit();
        return EXIT_FAILURE;
    }
    if (atexit(panel_mqtt_desktop_stop) != 0) {
        fprintf(stderr, "Cannot register MQTT shutdown handler\n");
        lv_deinit();
        SDL_Quit();
        return EXIT_FAILURE;
    }
    signal(SIGINT, request_stop);
    signal(SIGTERM, request_stop);
    if (forward && panel_mqtt_forward_start(forward, forward_port) != 0) {
        fprintf(stderr, "Cannot start MQTT forwarding\n");
        lv_deinit();
        SDL_Quit();
        return EXIT_FAILURE;
    }
    (void)panel_mqtt_desktop_start();
    uint32_t started = SDL_GetTicks();
    while(!stop_requested && (duration_ms == 0 || (uint32_t)(SDL_GetTicks() - started) < duration_ms)) {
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
    panel_settings_stop();
    panel_mqtt_desktop_stop();
    puts("Desktop session completed.");
    return EXIT_SUCCESS;
}
