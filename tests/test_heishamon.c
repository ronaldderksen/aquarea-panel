#include "panel_heishamon.h"
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static panel_hm_snapshot_t state;
static void reset(void)
{
    assert(panel_heishamon_configure("panasonic_heat_pump", 10000));
}
static void receive(const char *suffix, const char *value, uint64_t time)
{
    char topic[160];
    snprintf(topic, sizeof(topic), "panasonic_heat_pump/%s", suffix);
    assert(panel_heishamon_receive(topic, value, strlen(value), time));
}
static void powers(uint64_t time)
{
    receive("main/Heatpump_State", "1", time);
    receive("main/Compressor_Freq", "38", time);
    receive("main/Defrosting_State", "0", time);
    receive("main/Operating_Mode_State", "4", time);
    receive("main/ThreeWay_Valve_State", "0", time);
    receive("main/Heat_Power_Consumption", "1200", time);
    receive("main/Heat_Power_Production", "4800", time);
}
static void test_validation(void)
{
    reset();
    panel_heishamon_snapshot(0, &state);
    assert(state.status == PANEL_HM_WAITING);
    assert(!panel_heishamon_receive("other/main/Main_Outlet_Temp", "32", 2, 100));
    assert(!panel_heishamon_receive("panasonic_heat_pump2/main/Main_Outlet_Temp", "32", 2, 100));
    assert(!panel_heishamon_receive("panasonic_heat_pump", "32", 2, 100));
    assert(!panel_heishamon_receive("panasonic_heat_pump/commands/SetHeatpump", "1", 1, 100));
    assert(panel_heishamon_receive("panasonic_heat_pump/main/Main_Outlet_Temp", "32junk", 2, 100));
    panel_heishamon_snapshot(100, &state);
    assert(state.fields[PANEL_HM_FLOW_TEMP].known && state.fields[PANEL_HM_FLOW_TEMP].value == 32);
    const char *invalid[] = {"32junk", "NaN", "inf", "0x20", "3e1", "127", "-128", "", "..", "1.2.3"};
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        receive("main/Main_Outlet_Temp", invalid[i], 100);
        panel_heishamon_snapshot(100, &state);
        assert(!state.fields[PANEL_HM_FLOW_TEMP].known);
    }
    char binary[] = {'3', '2', '\0', '1'};
    assert(panel_heishamon_receive("panasonic_heat_pump/main/Main_Outlet_Temp", binary, sizeof(binary), 100));
    panel_heishamon_snapshot(100, &state);
    assert(!state.fields[PANEL_HM_FLOW_TEMP].known);
    char oversized[1000]; memset(oversized, '1', sizeof(oversized));
    assert(panel_heishamon_receive("panasonic_heat_pump/main/Main_Outlet_Temp", oversized, sizeof(oversized), 100));
    receive("main/Main_Outlet_Temp", " 32.25 \n", 100);
    receive("main/Heatpump_State", "0.5", 100);
    receive("main/Heat_Power_Consumption", "-200", 100);
    panel_heishamon_snapshot(100, &state);
    assert(state.fields[PANEL_HM_FLOW_TEMP].known && state.fields[PANEL_HM_FLOW_TEMP].value == 32.25f);
    assert(!state.fields[PANEL_HM_POWER_STATE].known && !state.fields[PANEL_HM_HEAT_IN].known);
    assert(!panel_heishamon_configure("bad/#", 10000));
    assert(!panel_heishamon_configure("/bad", 10000));
    assert(!panel_heishamon_configure("bad/", 10000));
    assert(!panel_heishamon_configure("good", 0));
    assert(panel_heishamon_configure("test/device", 10000));
    assert(!panel_heishamon_receive("panasonic_heat_pump/main/Main_Outlet_Temp", "32", 2, 100));
    assert(panel_heishamon_receive("test/device/main/Main_Outlet_Temp", "32", 2, 100));
}
static void test_freshness(void)
{
    reset();
    receive("main/Main_Outlet_Temp", "32", 100);
    receive("main/DHW_Temp", "46", 10000);
    panel_heishamon_snapshot(10101, &state);
    assert(state.status == PANEL_HM_LIVE);
    assert(!state.fields[PANEL_HM_FLOW_TEMP].known && state.fields[PANEL_HM_TANK_TEMP].known);
    receive("LWT", "Online", 20000);
    panel_heishamon_snapshot(20001, &state);
    assert(state.status == PANEL_HM_STALE); // Online alone cannot refresh measurements.
    receive("main/Main_Outlet_Temp", "33", 20002);
    receive("LWT", "Offline", 20003);
    panel_heishamon_snapshot(20003, &state);
    assert(state.status == PANEL_HM_OFFLINE && !state.fields[PANEL_HM_FLOW_TEMP].known);
    receive("main/Main_Outlet_Temp", "34", 20004);
    receive("LWT", "Online", 20005);
    panel_heishamon_snapshot(20005, &state);
    assert(!state.fields[PANEL_HM_FLOW_TEMP].known); // No cached values revived.
    receive("main/Main_Outlet_Temp", "35", 20006);
    panel_heishamon_snapshot(20006, &state);
    assert(state.fields[PANEL_HM_FLOW_TEMP].known);
    panel_heishamon_transport_lost();
    panel_heishamon_snapshot(20007, &state);
    assert(state.status == PANEL_HM_UNAVAILABLE && !state.fields[PANEL_HM_FLOW_TEMP].known);
    receive("main/Error", "H72", 20008);
    panel_heishamon_snapshot(20008, &state);
    assert(state.error_known && !strcmp(state.error, "H72"));
    receive("main/Error", "invalid", 20009);
    panel_heishamon_snapshot(20009, &state);
    assert(!state.error_known);
}
static void test_cop(void)
{
    reset(); powers(100);
    panel_heishamon_snapshot(100, &state);
    assert(state.cop_known && state.cop == 4);
    receive("extra/Heat_Power_Consumption_Extra", "1000", 100);
    panel_heishamon_snapshot(100, &state);
    assert(!state.cop_known); // Never mix extra and legacy power data.
    receive("extra/Heat_Power_Production_Extra", "4500", 100);
    panel_heishamon_snapshot(100, &state);
    assert(state.cop_known && state.cop == 4.5f);
    receive("extra/Heat_Power_Consumption_Extra", "-200", 100);
    panel_heishamon_snapshot(100, &state);
    assert(!state.cop_known); // Do not fall back to plausible legacy values.
    reset(); powers(100);
    receive("main/ThreeWay_Valve_State", "1", 100);
    receive("main/DHW_Power_Consumption", "1800", 100);
    receive("main/DHW_Power_Production", "4800", 100);
    panel_heishamon_snapshot(100, &state);
    assert(state.cop_known && fabsf(state.cop - 4800.0f/1800.0f) < 0.001f);
    receive("main/Defrosting_State", "1", 100);
    panel_heishamon_snapshot(100, &state); assert(!state.cop_known);
    receive("main/Defrosting_State", "0", 100);
    receive("main/DHW_Power_Consumption", "0", 100);
    panel_heishamon_snapshot(100, &state); assert(!state.cop_known);
    reset(); powers(100);
    receive("main/Heat_Power_Production", "4800", 6100);
    panel_heishamon_snapshot(6100, &state); assert(state.cop_known); // On-change updates need not be simultaneous.
    receive("main/Heat_Power_Consumption", "1200", 6100);
    panel_heishamon_snapshot(6100, &state); assert(state.cop_known);
    receive("main/Compressor_Freq", "0", 6100);
    panel_heishamon_snapshot(6100, &state); assert(!state.cop_known);
}
static void test_counters_and_sensors(void)
{
    reset();
    receive("main/Operations_Hours", "622", 100);
    receive("main/Operations_Counter", "445", 100);
    receive("main/Room_Heater_Operations_Hours", "0", 100);
    receive("main/DHW_Heater_Operations_Hours", "0", 100);
    receive("main/Water_Pressure", "1.66", 100);
    receive("main/Main_Inlet_Temp", "47.25", 100);
    receive("main/Main_Outlet_Temp", "51", 100);
    receive("main/Room_Thermostat_Temp", "20", 100);
    receive("main/Heating_Mode", "0", 100);
    receive("main/Z1_Heat_Request_Temp", "-5", 100);
    // Z1_Temp can be water temperature: never turn it into a room reading.
    assert(!panel_heishamon_receive("panasonic_heat_pump/main/Z1_Temp", "51", 2, 100));
    panel_heishamon_snapshot(100, &state);
    assert(state.counters[PANEL_HM_OPERATING_HOURS].known && state.counters[PANEL_HM_OPERATING_HOURS].value == 622);
    assert(state.counters[PANEL_HM_STARTS].value == 445);
    assert(state.counters[PANEL_HM_CV_HEATER_HOURS].known && state.counters[PANEL_HM_CV_HEATER_HOURS].value == 0);
    assert(state.delta_t.known && state.delta_t.value == 3.75f);
    assert(state.curve_correction.known && state.curve_correction.value == -5);
    assert(state.fields[PANEL_HM_CONTROLLER_TEMP].known && state.fields[PANEL_HM_CONTROLLER_TEMP].value == 20);
    receive("main/Heating_Mode", "1", 100);
    receive("main/Z1_Heat_Request_Temp", "35", 100);
    panel_heishamon_snapshot(100, &state);
    assert(!state.curve_correction.known); // Direct temperature is never a curve shift.
    const char *invalid[] = {"127", "-128", "-78", "NaN", ""};
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        receive("main/Room_Thermostat_Temp", invalid[i], 100);
        receive("main/Main_Outlet_Temp", invalid[i], 100);
        panel_heishamon_snapshot(100, &state);
        assert(!state.fields[PANEL_HM_CONTROLLER_TEMP].known && !state.delta_t.known);
    }
    receive("main/Operations_Counter", "4294967295", 100);
    panel_heishamon_snapshot(100, &state);
    assert(state.counters[PANEL_HM_STARTS].known && state.counters[PANEL_HM_STARTS].value == UINT32_MAX);
    const char *bad_counts[] = {"4294967296", "-1", "1.5", "NaN", "1e3", "", "999999999999999999999999"};
    for (unsigned i = 0; i < sizeof(bad_counts)/sizeof(bad_counts[0]); ++i) {
        receive("main/Operations_Counter", bad_counts[i], 100);
        panel_heishamon_snapshot(100, &state);
        assert(!state.counters[PANEL_HM_STARTS].known);
    }
    receive("main/Operations_Counter", "127", 100); // 127 is a valid counter, not a sensor sentinel.
    receive("main/Operations_Counter", "3", 100); // Accept reported resets; never accumulate or extrapolate.
    panel_heishamon_snapshot(100, &state);
    assert(state.counters[PANEL_HM_STARTS].value == 3);
    panel_heishamon_snapshot(10101, &state);
    assert(!state.counters[PANEL_HM_OPERATING_HOURS].known);
    receive("main/Operations_Hours", "623", 10102);
    receive("LWT", "Offline", 10103);
    receive("LWT", "Online", 10104);
    panel_heishamon_snapshot(10104, &state);
    assert(!state.counters[PANEL_HM_OPERATING_HOURS].known);
}

static void test_real_power_profile(void)
{
    reset(); powers(100);
    receive("main/Cool_Power_Consumption", "-200", 100);
    panel_heishamon_snapshot(100, &state);
    assert(state.cop_known && state.power_source == PANEL_HM_POWER_LEGACY);
    receive("main/ThreeWay_Valve_State", "1", 100);
    receive("main/DHW_Power_Consumption", "-200", 100);
    receive("main/DHW_Power_Production", "-200", 100);
    receive("extra/DHW_Power_Consumption_Extra", "1256", 100);
    receive("extra/DHW_Power_Production_Extra", "2556", 6100);
    panel_heishamon_snapshot(6100, &state);
    assert(state.power_source == PANEL_HM_POWER_EXTRA && state.cop_known);
    assert(fabsf(state.cop - 2556.0f/1256.0f) < 0.001f);
    assert(!state.fields[PANEL_HM_HEAT_IN].known);
    // A real mode change must not reuse old readings from the previous period.
    receive("main/ThreeWay_Valve_State", "0", 7000);
    panel_heishamon_snapshot(7000, &state);
    assert(!state.cop_known && !state.electrical_power.known);
    receive("extra/Heat_Power_Consumption_Extra", "1200", 7100);
    receive("extra/Heat_Power_Production_Extra", "4800", 7100);
    panel_heishamon_snapshot(7100, &state);
    assert(state.cop_known && state.cop == 4);
    // Switching away and back invalidates earlier same-mode powers as well.
    receive("main/ThreeWay_Valve_State", "1", 10000);
    receive("main/ThreeWay_Valve_State", "0", 13000);
    panel_heishamon_snapshot(13000, &state);
    assert(!state.electrical_power.known && !state.cop_known);
}

static void *writer(void *arg)
{
    (void)arg;
    for (int i = 0; i < 10000; ++i) receive("main/Main_Outlet_Temp", i % 2 ? "bad" : "32", 100);
    return NULL;
}
static void test_concurrent(void)
{
    reset(); pthread_t thread; assert(pthread_create(&thread, NULL, writer, NULL) == 0);
    for (int i = 0; i < 10000; ++i) {
        panel_heishamon_snapshot(100, &state);
        assert(!state.fields[PANEL_HM_FLOW_TEMP].known || state.fields[PANEL_HM_FLOW_TEMP].value == 32);
    }
    assert(pthread_join(thread, NULL) == 0);
}
int main(void)
{
    test_validation(); test_freshness(); test_cop(); test_counters_and_sensors(); test_real_power_profile(); test_concurrent();
    puts("HeishaMon parsing, expiry, COP, and concurrent access passed.");
    return 0;
}
