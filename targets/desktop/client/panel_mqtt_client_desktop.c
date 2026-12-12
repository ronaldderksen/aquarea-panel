#define _POSIX_C_SOURCE 200809L
#include "panel_mqtt_client.h"
#include "panel_mqtt_client_private.h"
#include "mosquitto.h"
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#ifdef __APPLE__
#include <dns_sd.h>
#include <strings.h>
#include <time.h>
#endif

static struct mosquitto *client;
static bool connected, failed, initialized, tcp_ready;
static unsigned subscriptions;
static char pump_prefix[97];
static panel_mqtt_receive_fn receiver;
static panel_mqtt_disconnect_fn disconnected;

#ifdef __APPLE__
typedef struct { bool found; char address[NUMERIC_ADDRESS_MAX]; } mdns_answer_t;
static void mdns_address(DNSServiceRef service, DNSServiceFlags flags, uint32_t interface,
                         DNSServiceErrorType error, const char *name, const struct sockaddr *address,
                         uint32_t ttl, void *argument)
{
    (void)service; (void)interface; (void)name; (void)ttl;
    if (error || !(flags & kDNSServiceFlagsAdd) || !address) return;
    mdns_answer_t *answer = argument;
    const void *value = address->sa_family == AF_INET ?
        (const void *)&((const struct sockaddr_in *)address)->sin_addr :
        address->sa_family == AF_INET6 ? (const void *)&((const struct sockaddr_in6 *)address)->sin6_addr : NULL;
    if (value) answer->found = inet_ntop(address->sa_family, value, answer->address, sizeof(answer->address)) != NULL;
    if (answer->found && address->sa_family == AF_INET6) {
        uint32_t scope = ((const struct sockaddr_in6 *)address)->sin6_scope_id;
        if (scope) {
            size_t length = strlen(answer->address);
            snprintf(answer->address + length, sizeof(answer->address) - length, "%%%u", (unsigned)scope);
        }
    }
}
#endif

bool panel_mqtt_resolve_host(const char *host, char numeric[NUMERIC_ADDRESS_MAX])
{
#ifdef __APPLE__
    size_t length = strlen(host);
    if (length > 6 && !strcasecmp(host + length - 6, ".local")) {
        DNSServiceRef service;
        mdns_answer_t answer = {0};
        if (DNSServiceGetAddrInfo(&service, 0, 0, kDNSServiceProtocol_IPv4 | kDNSServiceProtocol_IPv6,
            host, mdns_address, &answer) != kDNSServiceErr_NoError) return false;
        struct timespec time;
        clock_gettime(CLOCK_MONOTONIC, &time);
        time_t deadline = time.tv_sec + 2;
        struct pollfd descriptor = {.fd = DNSServiceRefSockFD(service), .events = POLLIN};
        while (!answer.found && time.tv_sec < deadline) {
            int ready = poll(&descriptor, 1, 50);
            if (ready < 0 && errno != EINTR) break;
            if (ready > 0 && DNSServiceProcessResult(service) != kDNSServiceErr_NoError) break;
            clock_gettime(CLOCK_MONOTONIC, &time);
        }
        DNSServiceRefDeallocate(service);
        if (answer.found) strcpy(numeric, answer.address);
        return answer.found;
    }
#endif
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *addresses = NULL;
    if (getaddrinfo(host, NULL, &hints, &addresses)) return false;
    struct addrinfo *selected = NULL;
    for (struct addrinfo *entry = addresses; entry; entry = entry->ai_next) {
        if (!entry->ai_addr) continue;
        if (entry->ai_family == AF_INET) { selected = entry; break; }
        if (!selected && entry->ai_family == AF_INET6) selected = entry;
    }
    bool resolved = false;
    if (selected) {
        const void *address = selected->ai_family == AF_INET ?
            (const void *)&((struct sockaddr_in *)selected->ai_addr)->sin_addr :
            (const void *)&((struct sockaddr_in6 *)selected->ai_addr)->sin6_addr;
        resolved = inet_ntop(selected->ai_family, address, numeric, NUMERIC_ADDRESS_MAX) != NULL;
    }
    if (addresses) freeaddrinfo(addresses);
    return resolved;
}

static void on_connect(struct mosquitto *connection, void *argument, int result)
{
    (void)argument;
    if (result) { fprintf(stderr, "External MQTT CONNECT rejected (%d)\n", result); failed = true; return; }
    const char *suffixes[] = {"main/#", "extra/#", "LWT"};
    for (unsigned i = 0; i < 3; ++i) {
        char topic[128];
        snprintf(topic, sizeof(topic), "%s/%s", pump_prefix, suffixes[i]);
        if (mosquitto_subscribe(connection, NULL, topic, 0)) failed = true;
    }
    if (mosquitto_subscribe(connection, NULL, "sensors/+/temperature", 0) ||
        mosquitto_subscribe(connection, NULL, "thermostat/+/target_temperature", 0)) failed = true;
    char topic[128];
    snprintf(topic, sizeof(topic), "aquarea_panel/%s/#", pump_prefix);
    if (mosquitto_subscribe(connection, NULL, topic, 0)) failed = true;
}

static void on_subscribe(struct mosquitto *connection, void *argument, int mid, int count, const int *granted)
{
    (void)connection; (void)argument; (void)mid;
    if (count != 1 || granted[0] == 128) failed = true;
    else if (++subscriptions == 6) { connected = true; fprintf(stderr, "External MQTT subscriptions active\n"); }
}

static void on_disconnect(struct mosquitto *connection, void *argument, int result)
{
    (void)connection; (void)argument; (void)result;
    connected = false;
    failed = true;
    disconnected();
}

static void on_message(struct mosquitto *connection, void *argument, const struct mosquitto_message *message)
{
    (void)connection; (void)argument;
    receiver(message->topic, message->payload, message->payloadlen, message->qos, message->retain);
}

bool panel_mqtt_client_start(const char *host, int port, const char *prefix,
                            panel_mqtt_receive_fn receive, panel_mqtt_disconnect_fn disconnect)
{
    if (client || strlen(prefix) >= sizeof(pump_prefix)) return false;
    if (!initialized) {
        if (mosquitto_lib_init()) return false;
        initialized = true;
    }
    connected = failed = false;
    tcp_ready = false;
    subscriptions = 0;
    strcpy(pump_prefix, prefix);
    receiver = receive;
    disconnected = disconnect;
    client = mosquitto_new(NULL, true, NULL);
    if (!client) return false;
    /* Defer CONNECT/PUBLISH writes to poll() until TCP is writable. macOS can
     * otherwise report ENOTCONN while the async socket is still connecting. */
    mosquitto_threaded_set(client, true);
    mosquitto_connect_callback_set(client, on_connect);
    mosquitto_subscribe_callback_set(client, on_subscribe);
    mosquitto_disconnect_callback_set(client, on_disconnect);
    mosquitto_message_callback_set(client, on_message);
    /* A fresh clean-session client is created after every failure; buffered
     * QoS 0 commands are never reused on a new connection. */
    char numeric[NUMERIC_ADDRESS_MAX];
    if (!panel_mqtt_resolve_host(host, numeric)) return false;
    int result = mosquitto_connect_async(client, numeric, port, 30);
    if (result) fprintf(stderr, "External MQTT connect failed (%d): %s\n", result, mosquitto_strerror(result));
    return result == MOSQ_ERR_SUCCESS;
}

bool panel_mqtt_client_poll(void)
{
    if (!client || failed) return false;
    if (!tcp_ready) {
        struct pollfd descriptor = {.fd = mosquitto_socket(client), .events = POLLOUT};
        int ready = poll(&descriptor, 1, 50);
        if (ready < 0 && errno == EINTR) return true;
        if (ready < 0) return false;
        if (!ready) return true;
        int error = 0;
        socklen_t size = sizeof(error);
        if (getsockopt(descriptor.fd, SOL_SOCKET, SO_ERROR, &error, &size) || error) return false;
        tcp_ready = true;
    }
    int result = mosquitto_loop(client, 50, 1);
    if (result) fprintf(stderr, "External MQTT connection ended (%d): %s\n", result, mosquitto_strerror(result));
    return result == MOSQ_ERR_SUCCESS;
}

bool panel_mqtt_client_ready(void) { return client && connected && !failed; }

bool panel_mqtt_client_publish(const char *topic, const char *payload, bool retain)
{
    return panel_mqtt_client_ready() &&
        mosquitto_publish(client, NULL, topic, (int)strlen(payload), payload, 0, retain) == MOSQ_ERR_SUCCESS;
}

void panel_mqtt_client_stop(void)
{
    if (client) {
        connected = false;
        mosquitto_disconnect(client);
        mosquitto_destroy(client);
        client = NULL;
    }
    if (initialized) { mosquitto_lib_cleanup(); initialized = false; }
}
