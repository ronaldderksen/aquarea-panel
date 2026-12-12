/* Isolate existing single-panel GUI/control tests from network arbitration. */
#include "panel_master.h"
#include "panel_mqtt_tick.h"
#include <string.h>
bool panel_master_test_allowed = true;
uint64_t panel_master_test_generation = 1;
bool panel_master_can_heat(void) { return panel_master_test_allowed; }
void panel_master_snapshot(panel_master_snapshot_t *state)
{
    memset(state, 0, sizeof(*state));
    state->master = panel_master_test_allowed; state->generation = panel_master_test_generation + (panel_master_test_allowed ? 0 : 1);
    strcpy(state->self, "test-panel"); strcpy(state->owner, "test-panel");
}
void panel_master_receive(const char *topic, const void *payload, size_t length)
{ (void)topic; (void)payload; (void)length; }
bool panel_master_queue_cv(const char *topic, const char *payload, uint64_t deadline_ms, uint64_t mqtt_generation)
{
    (void)deadline_ms; (void)mqtt_generation;
#ifdef PANEL_MASTER_STUB_PUBLISH
    return panel_mqtt_publish(topic, payload);
#else
    (void)topic; (void)payload; return false;
#endif
}

void panel_master_cancel_cv(void) {}
