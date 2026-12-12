#pragma once
#include <stdbool.h>
#include <arpa/inet.h>
#define NUMERIC_ADDRESS_MAX (INET6_ADDRSTRLEN + 12)
bool panel_mqtt_resolve_host(const char *host, char numeric[NUMERIC_ADDRESS_MAX]);
