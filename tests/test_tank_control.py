#!/usr/bin/env python3
"""Independent tank hysteresis and explicit function switches; no real pump writes."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "panel_control.h"
#include "panel_heishamon.h"
#include "panel_mqtt_broker.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
extern bool panel_master_test_allowed;
extern uint64_t panel_master_test_generation;
static uint64_t now_ms = 100;
static struct { char command[64]; int value; } sent[64];
static int sends, publications, confirmed;
int aquarea_test_clock(clockid_t clock, struct timespec *time) {
    (void)clock; time->tv_sec = now_ms / 1000; time->tv_nsec = now_ms % 1000 * 1000000; return 0;
}
bool panel_mqtt_broker_publish_command(const char *topic, const char *payload, uint64_t deadline, uint64_t session) {
    (void)session; assert(deadline > now_ms && sends < 64);
    const char *command = strrchr(topic, '/'); assert(command);
    snprintf(sent[sends].command, sizeof(sent[sends].command), "%s", command + 1);
    sent[sends++].value = atoi(payload); return true;
}
bool panel_mqtt_broker_publish_owned_command(const char *topic, const char *payload, uint64_t deadline, uint64_t session) {
    assert(panel_master_test_allowed); return panel_mqtt_broker_publish_command(topic, payload, deadline, session);
}
bool panel_mqtt_broker_publish_tank_function_command(const char *topic, const char *payload, uint64_t deadline, uint64_t session) {
    return panel_mqtt_broker_publish_command(topic, payload, deadline, session);
}
bool panel_mqtt_broker_publish_target(const char *topic, int tenths) { (void)topic; (void)tenths; return true; }
bool panel_mqtt_broker_publish_tank_goal(int value) { assert(value >= 40 && value <= 75); ++publications; return true; }
static void feedback(const char *name, const char *value) {
    char topic[128]; snprintf(topic, sizeof(topic), "pump/main/%s", name);
    assert(panel_heishamon_receive(topic, value, strlen(value), now_ms));
}
static void tick(void) { panel_control_broker_tick(); }
static void expect(int index, const char *name, int value) {
    if (!(index < sends && !strcmp(sent[index].command, name) && sent[index].value == value)) {
        fprintf(stderr, "Expected %d %s=%d, sends=%d\n", index, name, value, sends);
        for (int i=0; i<sends; ++i) fprintf(stderr, "%d %s=%d\n", i,sent[i].command,sent[i].value);
        abort();
    }
}
static void confirm(void) {
    assert(sends > confirmed); const char *command = sent[confirmed].command;
    const char *field = !strcmp(command, "SetDHWTemp") ? "DHW_Target_Temp" :
        !strcmp(command, "SetHeatpump") ? "Heatpump_State" : !strcmp(command,"SetQuietMode") ? "Quiet_Mode_Level" : "Operating_Mode_State";
    char value[8]; snprintf(value,sizeof(value),"%d",sent[confirmed++].value);
    ++now_ms; feedback(field,value); tick();
}
static panel_cv_command_snapshot_t state(void) {
    panel_cv_command_snapshot_t snapshot; panel_control_snapshot(&snapshot); return snapshot;
}
static void drain_function(void) {
    for (int i=0; i<10 && state().function_busy; ++i) { if (sends>confirmed) confirm(); else tick(); }
    assert(!state().function_busy);
}
static void function_case(const char *name) {
    bool tank = strstr(name,"tank") != NULL, on = strstr(name,"_on_") != NULL || !strcmp(name + strlen(name) - 3,"_on");
    int initial_mode=4, initial_power=1, mode=3, power=1;
    if (!strcmp(name,"func_cv_on")) { initial_mode=3; mode=4; }
    else if (!strcmp(name,"func_cv_off")) { mode=3; }
    else if (!strcmp(name,"func_cv_on_both_off")) { initial_mode=3; initial_power=0; mode=0; }
    else if (!strcmp(name,"func_cv_off_only")) { initial_mode=0; mode=0; power=0; }
    else if (!strcmp(name,"func_tank_off_cv")) { mode=0; }
    else if (!strcmp(name,"func_tank_on_cv")) { initial_mode=0; mode=4; }
    else if (!strcmp(name,"func_tank_off_only")) { initial_mode=3; mode=3; power=0; }
    else if (!strcmp(name,"func_tank_on_both_off")) { initial_mode=0; initial_power=0; mode=3; }
    else if (!strcmp(name,"func_tank_on_cool")) { initial_mode=1; mode=5; }
    else if (!strcmp(name,"func_tank_off_cool")) { initial_mode=5; mode=1; }
    else if (!strcmp(name,"func_tank_on_auto")) { initial_mode=2; mode=6; }
    else if (!strcmp(name,"func_tank_off_auto")) { initial_mode=8; mode=2; }
    else if (!strcmp(name,"func_follower_tank_off")) { tank=true; on=false; mode=0; panel_master_test_allowed=false; }
    else if (!strcmp(name,"func_follower_cv_on")) { panel_master_test_allowed=false; assert(!panel_control_set_function(false,true)); return; }
    char value[8]; snprintf(value,sizeof(value),"%d",initial_mode); feedback("Operating_Mode_State",value);
    snprintf(value,sizeof(value),"%d",initial_power); feedback("Heatpump_State",value);
    assert(panel_control_set_function(tank,on)); tick(); drain_function();
    panel_hm_snapshot_t model; panel_heishamon_snapshot(now_ms,&model);
    assert(model.fields[PANEL_HM_MODE].value == mode && model.fields[PANEL_HM_POWER_STATE].value == power);
    for(int i=0;i<sends;++i) assert(strcmp(sent[i].command,"SetDHWTemp"));
}
int main(int argc, char **argv) {
    assert(argc==2); const char *scenario=argv[1];
    assert(panel_heishamon_configure("pump",360000)); panel_tank_goal_restore(55,true);
    feedback("Z1_Sensor_Settings","0");
    feedback("Operating_Mode_State","3"); feedback("DHW_Temp","54"); feedback("DHW_Target_Temp","55");
    feedback("DHW_Heat_Delta","-8"); feedback("Heatpump_State","1"); feedback("Defrosting_State","0");
    feedback("ThreeWay_Valve_State","0"); feedback("Compressor_Freq","0"); tick(); assert(sends==0);
    if (!strncmp(scenario,"func_",5)) { function_case(scenario); return 0; }
    if (!strcmp(scenario,"manual_tank_off_no_restart")) {
        assert(panel_control_set_function(true,false)); tick(); drain_function();
        expect(0,"SetHeatpump",0);
        panel_target_local(200);
        assert(panel_room_select("sensors/room/temperature"));
        assert(panel_heishamon_receive("sensors/room/temperature","19",2,now_ms));
        tick(); drain_function(); assert(sends==1); return 0;
    }
    if (!strcmp(scenario,"resume_after_disconnect") || !strcmp(scenario,"resume_after_handover")) {
        feedback("Operating_Mode_State","0"); panel_target_local(200);
        assert(panel_room_select("sensors/room/temperature"));
        assert(panel_heishamon_receive("sensors/room/temperature","21",2,now_ms));
        tick(); expect(0,"SetHeatpump",0); drain_function();
        if (!strcmp(scenario,"resume_after_disconnect")) panel_heishamon_transport_lost();
        else panel_master_test_generation += 2;
        feedback("Operating_Mode_State","0"); feedback("Heatpump_State","0"); feedback("Defrosting_State","0");
        assert(panel_heishamon_receive("sensors/room/temperature","19",2,now_ms));
        tick(); drain_function(); assert(sends==1); return 0;
    }
    if (!strcmp(scenario,"guard_goal")) {
        feedback("Defrosting_State","1"); assert(panel_tank_goal_set(57)); tick();
        feedback("Defrosting_State","bad"); tick();
        feedback("Defrosting_State","0"); feedback("Error","H72"); tick(); assert(sends==0);
        feedback("Error","No error"); tick(); expect(0,"SetDHWTemp",57); return 0;
    }
    if (!strcmp(scenario,"guard_restore")) {
        panel_control_set_tank_control(true); tick(); expect(0,"SetDHWTemp",47); confirm();
        feedback("Defrosting_State","1"); panel_control_set_tank_control(false); tick(); assert(sends==1);
        feedback("Defrosting_State","0"); tick(); expect(1,"SetDHWTemp",55); return 0;
    }
    if (!strcmp(scenario,"offline_goal")) {
        const char *topic = "aquarea_panel/pump/tank_target";
        panel_heishamon_transport_lost();
        assert(panel_tank_goal_set(56));
        assert(panel_heishamon_receive_mqtt(topic,"50",2,now_ms,true));
        assert(state().tank_target==56 && publications==0);
        feedback("Heatpump_State","1"); tick(); assert(publications==1);
        assert(panel_heishamon_receive_mqtt(topic,"50",2,now_ms,true));
        assert(state().tank_target==56);
        assert(panel_heishamon_receive(topic,"57",2,now_ms));
        tick(); assert(state().tank_target==57 && publications==1);
        panel_heishamon_transport_lost();
        assert(panel_heishamon_receive_mqtt(topic,"58",2,now_ms,true));
        assert(state().tank_target==58); return 0;
    }
    if (!strcmp(scenario,"auto_cv_without_tank")) {
        feedback("Operating_Mode_State","0"); panel_target_local(200);
        assert(panel_room_select("sensors/room/temperature"));
        assert(panel_heishamon_receive("sensors/room/temperature","21",2,now_ms)); tick();
        expect(0,"SetHeatpump",0); drain_function();
        assert(panel_heishamon_receive("sensors/room/temperature","19",2,now_ms)); tick();
        expect(1,"SetHeatpump",1); drain_function(); assert(sends==2); return 0;
    }
    if (!strcmp(scenario,"manual_cv_pause")) {
        feedback("Operating_Mode_State","4"); panel_target_local(200);
        assert(panel_room_select("sensors/room/temperature"));
        assert(panel_heishamon_receive("sensors/room/temperature","19",2,now_ms)); tick();
        assert(panel_control_set_function(false,false)); tick(); expect(0,"SetOperationMode",3); drain_function();
        tick(); assert(sends==1);
        assert(panel_control_set_function(false,true)); tick(); expect(1,"SetOperationMode",4); drain_function(); return 0;
    }
    panel_control_set_tank_control(true);
    if (!strcmp(scenario,"startup_still_heating")) {
        feedback("DHW_Temp","55"); feedback("Compressor_Freq","bad"); tick();
        assert(sends==0);
        feedback("ThreeWay_Valve_State","1"); feedback("Compressor_Freq","42"); tick();
        assert(sends==0 && state().tank_heating);
        feedback("Compressor_Freq","0"); tick(); expect(0,"SetDHWTemp",47); return 0;
    }
    if (!strcmp(scenario,"missing_delta_cv")) {
        feedback("DHW_Heat_Delta","bad"); assert(panel_control_set_function(false,true)); tick();
        expect(0,"SetOperationMode",4); drain_function(); assert(sends==1); return 0;
    }
    if (!strcmp(scenario,"external_off") || !strcmp(scenario,"external_power_off")) {
        tick(); expect(0,"SetDHWTemp",47);
        feedback(!strcmp(scenario,"external_off") ? "Operating_Mode_State" : "Heatpump_State","0"); tick();
        assert(panel_tank_goal_set(56)); now_ms+=500; tick(); assert(sends==1 && state().tank_target==56); return 0;
    }
    if (!strcmp(scenario,"follower")) {
        panel_master_test_allowed=false; tick(); assert(sends==0);
        assert(panel_tank_goal_set(56)); tick(); assert(publications==1 && sends==0);
        assert(panel_heishamon_receive("aquarea_panel/pump/tank_target","57",2,now_ms)); tick();
        assert(state().tank_target==57 && publications==1 && sends==0); return 0;
    }
    if (!strcmp(scenario,"minimum")) {
        assert(panel_tank_goal_set(40)); tick(); expect(0,"SetDHWTemp",40); return 0;
    }
    if (!strcmp(scenario,"cv_independent")) {
        tick(); expect(0,"SetDHWTemp",47); confirm();
        assert(panel_control_set_function(false,true)); tick(); expect(1,"SetOperationMode",4); drain_function();
        assert(panel_control_set_function(false,false)); tick(); expect(2,"SetOperationMode",3); drain_function();
        assert(sends==3); return 0;
    }
    if (!strcmp(scenario,"cv_preempts_pending")) {
        tick(); expect(0,"SetDHWTemp",47);
        assert(panel_control_set_function(false,true)); tick(); expect(1,"SetOperationMode",4); return 0;
    }
    if (!strcmp(scenario,"rapid_goals")) {
        feedback("DHW_Temp","47"); feedback("DHW_Target_Temp","46"); tick(); expect(0,"SetDHWTemp",55);
        assert(panel_tank_goal_set(56)); tick(); assert(panel_tank_goal_set(57)); tick(); assert(sends==1);
        now_ms+=399; tick(); assert(sends==1); now_ms++; tick(); expect(1,"SetDHWTemp",57); return 0;
    }
    tick(); expect(0,"SetDHWTemp",47);
    if (!strcmp(scenario,"timeout")) { now_ms+=15001; tick(); tick(); assert(sends==1); return 0; }
    if (!strcmp(scenario,"handover")) { panel_master_test_allowed=false; panel_master_test_generation+=2; tick(); assert(sends==1); return 0; }
    if (!strcmp(scenario,"offline")) { panel_heishamon_transport_lost(); tick(); assert(sends==1); return 0; }
    confirm(); tick(); assert(sends==1);
    if (!strcmp(scenario,"idle")) { feedback("DHW_Temp","52"); tick(); assert(sends==1); return 0; }
    if (!strcmp(scenario,"disable")) { panel_control_set_tank_control(false); tick(); expect(1,"SetDHWTemp",55); return 0; }
    feedback("DHW_Temp","47"); tick(); expect(1,"SetDHWTemp",55); confirm();
    feedback("DHW_Temp","50"); tick(); assert(state().tank_heating && sends==2);
    if (!strcmp(scenario,"stop_at_goal") || !strcmp(scenario,"switch_to_cv") ||
        !strcmp(scenario,"dip_before_stop") || !strcmp(scenario,"unknown_activity") ||
        !strcmp(scenario,"defrost_at_goal") || !strcmp(scenario,"stale_activity")) {
        feedback("ThreeWay_Valve_State","1"); feedback("Compressor_Freq","38"); tick();
        feedback("DHW_Temp","55"); tick();
        assert(state().tank_heating && sends==2);
        if (!strcmp(scenario,"switch_to_cv")) {
            feedback("Operating_Mode_State","4"); tick();
            assert(state().tank_heating && sends==2);
            feedback("ThreeWay_Valve_State","0");
        } else if (!strcmp(scenario,"dip_before_stop")) {
            feedback("DHW_Temp","54.5"); feedback("Compressor_Freq","0"); tick();
            assert(state().tank_heating && sends==2);
            feedback("DHW_Temp","55");
        } else if (!strcmp(scenario,"unknown_activity")) {
            feedback("Compressor_Freq","bad"); tick(); assert(state().tank_heating && sends==2);
            feedback("ThreeWay_Valve_State","bad"); feedback("Compressor_Freq","0"); tick();
            assert(state().tank_heating && sends==2);
            feedback("ThreeWay_Valve_State","1");
        } else if (!strcmp(scenario,"stale_activity")) {
            now_ms+=360001;
            feedback("Operating_Mode_State","3"); feedback("Heatpump_State","1");
            feedback("DHW_Temp","56"); feedback("DHW_Target_Temp","55");
            feedback("DHW_Heat_Delta","-8"); feedback("Defrosting_State","0");
            feedback("Compressor_Freq","0"); tick(); assert(state().tank_heating && sends==2);
            feedback("ThreeWay_Valve_State","1");
        } else if (!strcmp(scenario,"defrost_at_goal")) {
            feedback("Defrosting_State","1"); feedback("Compressor_Freq","0"); tick();
            assert(state().tank_heating && sends==2);
            feedback("Defrosting_State","0");
        } else {
            feedback("DHW_Temp","56"); tick(); assert(state().tank_heating && sends==2);
            feedback("Compressor_Freq","0");
        }
        tick(); assert(!state().tank_heating); expect(2,"SetDHWTemp",47);
        confirm(); tick(); assert(sends==3); return 0;
    }
    if (!strcmp(scenario,"peak_while_busy")) {
        feedback("Quiet_Mode_Level","0"); assert(panel_control_request(PANEL_CV_QUIET,1)); tick(); expect(2,"SetQuietMode",1);
        feedback("DHW_Temp","55"); tick(); assert(!state().tank_heating);
        feedback("DHW_Temp","54"); tick(); confirm(); tick(); expect(3,"SetDHWTemp",47); return 0;
    }
    if (!strcmp(scenario,"cycle_ui_follows")) {
        assert(panel_tank_goal_set(56)); tick(); expect(2,"SetDHWTemp",56); confirm();
        assert(panel_tank_goal_set(55)); tick(); expect(3,"SetDHWTemp",55); confirm();
        feedback("DHW_Temp","55"); tick(); expect(4,"SetDHWTemp",47); confirm();
        feedback("DHW_Temp","54"); tick(); assert(!state().tank_heating && sends==5); return 0;
    }
    if (!strcmp(scenario,"follower_observes_peak")) {
        panel_master_test_allowed=false; tick(); feedback("DHW_Temp","55"); tick();
        feedback("DHW_Temp","54"); tick(); assert(!state().tank_heating);
        panel_master_test_allowed=true; panel_master_test_generation+=2; tick(); expect(2,"SetDHWTemp",47); return 0;
    }
    abort();
}
'''
SCENARIOS = ("manual_tank_off_no_restart", "resume_after_disconnect", "resume_after_handover",
             "startup_still_heating", "stop_at_goal", "switch_to_cv", "dip_before_stop",
             "unknown_activity", "defrost_at_goal", "stale_activity",
             "guard_goal", "guard_restore", "offline_goal",
             "idle", "cycle_ui_follows", "peak_while_busy", "follower_observes_peak", "cv_independent", "cv_preempts_pending",
             "missing_delta_cv", "external_off", "external_power_off", "follower", "minimum", "rapid_goals", "timeout", "handover", "offline", "disable",
             "func_cv_on", "func_cv_off", "func_cv_on_both_off", "func_cv_off_only", "func_tank_off_cv", "func_tank_on_cv",
             "func_tank_off_only", "func_tank_on_both_off", "func_tank_on_cool", "func_tank_off_cool", "func_tank_on_auto", "func_tank_off_auto",
             "func_follower_tank_off", "func_follower_cv_on", "auto_cv_without_tank", "manual_cv_pause")
with tempfile.TemporaryDirectory(prefix="aquarea-tank-control-") as temporary:
    directory = Path(temporary)
    source = directory / "test.c"
    source.write_text(HARNESS)
    binary = directory / "probe"
    subprocess.run([*shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c11", "-D_POSIX_C_SOURCE=200809L",
                    "-Dclock_gettime=aquarea_test_clock", "-Wall", "-Wextra", "-Werror", "-pthread",
                    "-fsanitize=address,undefined", "-I", str(ROOT / "main"), str(source),
                    *(str(ROOT / "main" / name) for name in ("panel_control.c", "panel_heishamon.c")),
                    str(ROOT / "tests/panel_master_stub.c"), "-lm", "-o", str(binary)], check=True)
    for scenario in SCENARIOS:
        subprocess.run([str(binary), scenario], check=True, timeout=5)
    print(f"Tank regulation and manual functions: {len(SCENARIOS)} clock-controlled scenarios passed.")
