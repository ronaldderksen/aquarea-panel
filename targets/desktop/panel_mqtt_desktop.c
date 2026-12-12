#define _POSIX_C_SOURCE 200809L
#include "panel_mqtt_desktop.h"
#include "panel_mqtt_broker.h"
#include "panel_mqtt_service.h"

#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static pthread_t worker;
static bool started;
static bool attempted;
static atomic_bool exited;
static atomic_bool stopping;

static void *broker_thread(void *argument)
{
    (void)argument;
    panel_mqtt_service_run();
    if (!atomic_load(&stopping)) {
        fprintf(stderr, "MQTT service stopped\n");
    }
    atomic_store(&exited, true);
    return NULL;
}

int panel_mqtt_desktop_start(void)
{
    if (attempted) return -1;
    signal(SIGPIPE, SIG_IGN);
    int result = pthread_create(&worker, NULL, broker_thread, NULL);
    if (result != 0) {
        fprintf(stderr, "Cannot start MQTT broker thread: %s\n", strerror(result));
        return -1;
    }
    started = true;
    attempted = true;
    return 0;
}

void panel_mqtt_desktop_stop(void)
{
    if (!started) {
        return;
    }
    atomic_store(&stopping, true);
    // Stop can arrive before upstream initialization sets its run flag. Repeat
    // until the worker has exited, then join before SDL/process cleanup ends.
    const struct timespec delay = {.tv_nsec = 10000000};
    while (!atomic_load(&exited)) {
        panel_mqtt_service_stop();
        nanosleep(&delay, NULL);
    }
    pthread_join(worker, NULL);
    started = false;
}
