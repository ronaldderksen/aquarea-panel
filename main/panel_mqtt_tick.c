#include "panel_mqtt_tick.h"

static void (*broker_tick)(void);
static bool (*external_publish)(const char *, const char *, bool);

void panel_mqtt_set_publisher(bool (*publish)(const char *, const char *, bool))
{
    external_publish = publish;
}

void panel_mqtt_set_tick(void (*callback)(void))
{
    broker_tick = callback;
}

/* The pinned Espressif port has an empty tick hook. Its replacement keeps all
 * broker publishing on the broker thread without changing upstream sources. */
void __wrap_plugin__handle_tick(void)
{
    if (broker_tick) broker_tick();
}

#include "mosquitto_broker.h"
#include <stdlib.h>
#include <string.h>

bool panel_mqtt_publish_local(const char *topic, const char *payload, bool retain)
{
    size_t length = strlen(payload);
    char *copy = malloc(length + 1);
    if (!copy) return false;
    memcpy(copy, payload, length + 1);
    int result = mosquitto_broker_publish(NULL, topic, (int)length, copy, 0, retain, NULL);
    if (result != 0) free(copy);
    return result == 0;
}

bool panel_mqtt_publish(const char *topic, const char *payload)
{
    return external_publish ? external_publish(topic, payload, false) : panel_mqtt_publish_local(topic, payload, false);
}

bool panel_mqtt_publish_target(const char *topic, const char *payload)
{
    return external_publish ? external_publish(topic, payload, true) : panel_mqtt_publish_local(topic, payload, true);
}
