#define _POSIX_C_SOURCE 200809L
#include "panel_mqtt_lease.h"
#include "panel_mqtt_client_private.h"
#include "panel_time.h"
#include "mosquitto.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

static struct mosquitto *lease;
static bool initialized, ready, failed, tcp_ready, claimed, awaiting_ack;
static uint64_t announcement_ms;
static int announcement;
static char master_topic[160], online_payload[48];

bool panel_mqtt_lease_announce(void)
{
    if (!lease || failed) return false;
    if (awaiting_ack) return true;
    announcement_ms = panel_now_ms();
    awaiting_ack = true;
    if (mosquitto_publish(lease, &announcement, master_topic,
        (int)strlen(online_payload), online_payload, 1, true) == MOSQ_ERR_SUCCESS) return true;
    failed = true;
    return false;
}

static void connected(struct mosquitto *client, void *argument, int result)
{
    (void)client; (void)argument;
    if (result) { failed = true; return; }
    claimed = true;
    if (!panel_mqtt_lease_announce()) failed = true;
}

static void published(struct mosquitto *client, void *argument, int mid)
{
    (void)client; (void)argument;
    if (awaiting_ack && mid == announcement) { awaiting_ack = false; ready = true; }
}

static void disconnected(struct mosquitto *client, void *argument, int result)
{
    (void)client; (void)argument; (void)result;
    ready = false; failed = true;
}

bool panel_mqtt_lease_start(const char *host, int port, const char *id,
                           const char *topic, const char *online, const char *offline)
{
    if (lease || strlen(topic) >= sizeof(master_topic) || strlen(online) >= sizeof(online_payload)) return false;
    if (mosquitto_lib_init()) return false;
    initialized = true;
    ready = failed = tcp_ready = claimed = awaiting_ack = false;
    strcpy(master_topic, topic); strcpy(online_payload, online);
    announcement = -1;
    lease = mosquitto_new(id, true, NULL);
    if (!lease) return false;
    mosquitto_threaded_set(lease, true);
    mosquitto_connect_callback_set(lease, connected);
    mosquitto_disconnect_callback_set(lease, disconnected);
    mosquitto_publish_callback_set(lease, published);
    if (mosquitto_will_set(lease, topic, (int)strlen(offline), offline, 1, true)) return false;
    char numeric[NUMERIC_ADDRESS_MAX];
    return panel_mqtt_resolve_host(host, numeric) && mosquitto_connect_async(lease, numeric, port, 10) == MOSQ_ERR_SUCCESS;
}

bool panel_mqtt_lease_poll(void)
{
    if (!lease || failed) return false;
    if (awaiting_ack && panel_now_ms() - announcement_ms >= 5000) {
        ready = false; failed = true;
        return false;
    }
    if (!tcp_ready) {
        struct pollfd descriptor = {.fd = mosquitto_socket(lease), .events = POLLOUT};
        int result = poll(&descriptor, 1, 0);
        if (result < 0 && errno == EINTR) return true;
        if (result < 0) return false;
        if (!result) return true;
        int error = 0; socklen_t size = sizeof(error);
        if (getsockopt(descriptor.fd, SOL_SOCKET, SO_ERROR, &error, &size) || error) return false;
        tcp_ready = true;
    }
    return mosquitto_loop(lease, 0, 1) == MOSQ_ERR_SUCCESS && !failed;
}

bool panel_mqtt_lease_ready(void) { return lease && ready && !failed; }
bool panel_mqtt_lease_claimed(void) { return claimed; }

bool panel_mqtt_lease_cv(const char *topic, const char *payload)
{
    return panel_mqtt_lease_ready() &&
        mosquitto_publish(lease, NULL, topic, (int)strlen(payload), payload, 0, false) == MOSQ_ERR_SUCCESS;
}

void panel_mqtt_lease_stop(void)
{
    ready = false;
    if (lease) {
        /* Closing without DISCONNECT lets the broker publish our offline Will.
         * A taken-over connection can never overwrite its successor's state. */
        mosquitto_destroy(lease); lease = NULL;
    }
    if (initialized) { mosquitto_lib_cleanup(); initialized = false; }
}
