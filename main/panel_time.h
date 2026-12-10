#pragma once

#include <stdint.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
static inline uint64_t panel_now_ms(void)
{
    return (uint64_t)esp_timer_get_time() / 1000;
}
#else
#include <time.h>
static inline uint64_t panel_now_ms(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}
#endif
