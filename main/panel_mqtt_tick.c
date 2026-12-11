#include "panel_mqtt_tick.h"

static void (*broker_tick)(void);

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

static bool publish(const char *topic, const char *payload, bool retain)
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
    return publish(topic, payload, false);
}

bool panel_mqtt_publish_target(const char *topic, const char *payload)
{
    return publish(topic, payload, true);
}
