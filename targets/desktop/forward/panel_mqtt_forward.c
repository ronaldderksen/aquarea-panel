#define _POSIX_C_SOURCE 200809L
#include "panel_mqtt_forward.h"
#include "mosquitto.h"

#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <pthread.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define QUEUE_MESSAGES 1024
#define QUEUE_BYTES (4 * 1024 * 1024)

typedef struct message {
    struct message *next;
    size_t bytes;
    int length, qos;
    bool retain;
    char *topic;
    void *payload;
} message_t;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t worker;
static atomic_bool enabled, stopping;
static message_t *head, *tail;
static size_t queued_count, queued_bytes, dropped;
static char destination[INET6_ADDRSTRLEN];
static int destination_port;
/* Only the forwarding worker accesses MQTT client state. */
static atomic_bool connected;
static bool completed;

static uint64_t now_ms(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
}

static bool pause_until(uint64_t deadline)
{
    const struct timespec delay = {.tv_nsec = 50000000};
    while (!atomic_load(&stopping) && now_ms() < deadline) nanosleep(&delay, NULL);
    return !atomic_load(&stopping);
}

static bool wait_for_tcp(struct mosquitto *client, uint64_t deadline)
{
    struct pollfd descriptor = {.fd = mosquitto_socket(client), .events = POLLOUT};
    while (!atomic_load(&stopping) && now_ms() < deadline) {
        int ready = poll(&descriptor, 1, 50);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) return false;
        if (!ready) continue;
        int error = 0;
        socklen_t size = sizeof(error);
        return getsockopt(descriptor.fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
    }
    return false;
}

static message_t *copy_message(const char *topic, const void *payload, int length, int qos, int retain)
{
    size_t topic_size = strlen(topic) + 1;
    size_t bytes = sizeof(message_t) + topic_size + (size_t)length;
    message_t *message = malloc(bytes);
    if (!message) return NULL;
    *message = (message_t){.bytes = bytes, .length = length, .qos = qos,
                           .retain = retain != 0};
    message->topic = (char *)(message + 1);
    message->payload = message->topic + topic_size;
    memcpy(message->topic, topic, topic_size);
    if (length) memcpy(message->payload, payload, (size_t)length);
    return message;
}

/* Queue handoff runs with mutex held, and only while connected. */
static void enqueue(const char *topic, const void *payload, int length, int qos, int retain)
{
    size_t bytes = sizeof(message_t) + strlen(topic) + 1 + (size_t)length;
    message_t *message = NULL;
    if (queued_count < QUEUE_MESSAGES && bytes <= QUEUE_BYTES - queued_bytes)
        message = copy_message(topic, payload, length, qos, retain);
    if (!message) {
        ++dropped;
        if (dropped == 1 || dropped % 100 == 0)
            fprintf(stderr, "MQTT forward queue full or allocation failed; dropped %zu new messages\n", dropped);
        return;
    }
    if (tail) tail->next = message;
    else head = message;
    tail = message;
    ++queued_count;
    queued_bytes += message->bytes;
}

static void on_connect(struct mosquitto *client, void *context, int result)
{
    (void)client; (void)context;
    pthread_mutex_lock(&mutex);
    connected = result == 0;
    pthread_mutex_unlock(&mutex);
    if (connected) fprintf(stderr, "MQTT forward connected to %s:%d\n", destination, destination_port);
    else fprintf(stderr, "MQTT forward connection rejected (%d); retrying\n", result);
}

static void on_publish(struct mosquitto *client, void *context, int mid)
{
    (void)client; (void)context; (void)mid;
    completed = true;
}

static void on_disconnect(struct mosquitto *client, void *context, int result)
{
    (void)client; (void)context; (void)result;
    atomic_store(&connected, false);
}

static void discard_pending(void)
{
    pthread_mutex_lock(&mutex);
    while (head) {
        message_t *next = head->next;
        free(head);
        head = next;
    }
    tail = NULL;
    queued_count = queued_bytes = 0;
    pthread_mutex_unlock(&mutex);
}

static void pop_message(void)
{
    pthread_mutex_lock(&mutex);
    message_t *message = head;
    head = message->next;
    if (!head) tail = NULL;
    --queued_count;
    queued_bytes -= message->bytes;
    pthread_mutex_unlock(&mutex);
    free(message);
}

static void *forward_worker(void *context)
{
    (void)context;
    unsigned backoff = 1;
    while (!atomic_load(&stopping)) {
        /* Start every connection with a new client and discard pending sends
         * on loss. Nothing from a previous connection may be retransmitted. */
        struct mosquitto *client = mosquitto_new(NULL, true, NULL);
        connected = false;
        completed = false;
        bool inflight = false;
        uint64_t deadline = now_ms() + 10000;
        int result = MOSQ_ERR_NOMEM;
        if (client) {
            // Defer writes to loop() until the nonblocking TCP connect is ready.
            mosquitto_threaded_set(client, true);
            mosquitto_connect_callback_set(client, on_connect);
            mosquitto_disconnect_callback_set(client, on_disconnect);
            mosquitto_publish_callback_set(client, on_publish);
            result = mosquitto_connect_async(client, destination, destination_port, 10);
            // macOS may report readable before nonblocking connect completes.
            // Wait for TCP readiness before allowing the MQTT loop to read.
            if (result == MOSQ_ERR_SUCCESS && !wait_for_tcp(client, deadline)) result = MOSQ_ERR_ERRNO;
        }
        while (result == MOSQ_ERR_SUCCESS && !atomic_load(&stopping)) {
            result = mosquitto_loop(client, 50, 1);
            if (completed) {
                pop_message();
                inflight = false;
                completed = false;
            }
            if (result != MOSQ_ERR_SUCCESS) break;
            if (connected) {
                backoff = 1;
                pthread_mutex_lock(&mutex);
                message_t *message = head;
                pthread_mutex_unlock(&mutex);
                if (!inflight && message) {
                    result = mosquitto_publish(client, NULL, message->topic, message->length,
                                               message->payload, message->qos, message->retain);
                    // QoS 0 can complete synchronously inside publish().
                    if (completed) {
                        pop_message();
                        completed = false;
                    } else if (result == MOSQ_ERR_SUCCESS) {
                        inflight = true;
                        deadline = now_ms() + 30000;
                    }
                }
            }
            // Bound TCP/CONNACK and publication-ack waits, including blackholes.
            if ((!connected || inflight) && now_ms() >= deadline) {
                result = MOSQ_ERR_TIMEOUT;
                break;
            }
        }
        atomic_store(&connected, false);
        discard_pending();
        if (client) {
            mosquitto_disconnect(client);
            mosquitto_destroy(client);
        }
        if (atomic_load(&stopping)) break;
        fprintf(stderr, "MQTT forward unavailable (%s); retrying in %u s; publications skipped while offline\n",
                mosquitto_strerror(result), backoff);
        if (!pause_until(now_ms() + backoff * 1000)) break;
        backoff = backoff < 16 ? backoff * 2 : 30;
    }
    return NULL;
}

/* Prevent accidentally forwarding straight back into this application's
 * listener, including its LAN address. Numeric IPs avoid blocking DNS lookup. */
static bool valid_destination(const char *address, int port)
{
    struct in_addr ipv4;
    struct in6_addr ipv6;
    int family = inet_pton(AF_INET, address, &ipv4) == 1 ? AF_INET :
                 inet_pton(AF_INET6, address, &ipv6) == 1 ? AF_INET6 : 0;
    if (!family || port < 1 || port > 65535) return false;
    if (family == AF_INET) {
        uint32_t ip = ntohl(ipv4.s_addr);
        if (ip == 0 || ip >= 0xe0000000U || (port == 1883 && (ip >> 24) == 127)) return false;
    } else if (IN6_IS_ADDR_UNSPECIFIED(&ipv6) || IN6_IS_ADDR_MULTICAST(&ipv6) ||
               IN6_IS_ADDR_V4MAPPED(&ipv6) || (port == 1883 && IN6_IS_ADDR_LOOPBACK(&ipv6))) return false;
    if (port != 1883) return true;
    struct ifaddrs *interfaces;
    if (getifaddrs(&interfaces) != 0) return false;
    bool local = false;
    for (struct ifaddrs *item = interfaces; item; item = item->ifa_next) {
        if (!item->ifa_addr || item->ifa_addr->sa_family != family) continue;
        if (family == AF_INET) local |= ((struct sockaddr_in *)item->ifa_addr)->sin_addr.s_addr == ipv4.s_addr;
        else local |= memcmp(&((struct sockaddr_in6 *)item->ifa_addr)->sin6_addr, &ipv6, sizeof(ipv6)) == 0;
    }
    freeifaddrs(interfaces);
    return !local;
}

int panel_mqtt_forward_start(const char *address, int port)
{
    if (atomic_load(&enabled) || !address || !valid_destination(address, port)) {
        fprintf(stderr, "Invalid MQTT forward destination: use a remote numeric IP and port 1-65535; forwarding to this listener is forbidden\n");
        return -1;
    }
    strcpy(destination, address);
    destination_port = port;
    if (mosquitto_lib_init() != MOSQ_ERR_SUCCESS) return -1;
    atomic_store(&stopping, false);
    if (pthread_create(&worker, NULL, forward_worker, NULL) != 0) {
        mosquitto_lib_cleanup();
        return -1;
    }
    atomic_store(&enabled, true);
    fprintf(stderr, "MQTT forward enabled to %s:%d; no buffering during outages\n",
            destination, destination_port);
    return 0;
}

void panel_mqtt_forward_receive(const char *topic, const void *payload, int length, int qos, int retain)
{
    if (!atomic_load(&enabled) || !atomic_load(&connected) || !topic || length < 0 || (!payload && length) || qos < 0 || qos > 2) return;
    pthread_mutex_lock(&mutex);
    if (atomic_load(&connected)) enqueue(topic, payload, length, qos, retain);
    pthread_mutex_unlock(&mutex);
}

void panel_mqtt_forward_stop(void)
{
    if (!atomic_exchange(&enabled, false)) return;
    atomic_store(&stopping, true);
    pthread_join(worker, NULL);
    pthread_mutex_lock(&mutex);
    fprintf(stderr, "MQTT forward stopped; discarding %zu pending messages; %zu dropped\n", queued_count, dropped);
    while (head) {
        message_t *next = head->next;
        free(head);
        head = next;
    }
    tail = NULL;
    queued_count = queued_bytes = dropped = 0;
    pthread_mutex_unlock(&mutex);
    mosquitto_lib_cleanup();
}
