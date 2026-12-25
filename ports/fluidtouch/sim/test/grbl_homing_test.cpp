#include "network/grbl_homing.h"
#include <cassert>
#include <cstdio>

int main() {
    GrblHoming home;
    const char *idle = "<Idle|MPos:0,0,0|FS:0,0>";
    auto expect = [&](const char *label) { assert(!strcmp(home.label(), label)); };
    expect("Home unknown");
    home.observe(idle, 1);
    home.commandSent("G10 L20 P1 X0 Y0\n", 500);
    home.acknowledge();
    home.idle(idle);
    home.commandSent("$HX\n", 500);
    expect("Home unknown");
    auto confirm = [&] {
        home.commandSent("$H\n", 500);
        home.idle(idle);
        expect("Homing");
        home.observe("<Home|MPos:1,1,1>", 10);
        home.acknowledge();
        expect("Homing");
        home.observe(idle, 20);
        home.idle(idle);
        expect("Homed");
    };
    confirm();
    home.observe("<Run|FS:500,0>", 600);
    home.commandSent("G55\n", 1000);
    home.acknowledge();
    home.idle(idle);
    expect("Homed");
    const char *events[] = {"Grbl 1.1h", "ALARM:1", "<Alarm|MPos:0,0,0>", "<Home|MPos:0,0,0>"};
    for (auto e : events) {
        confirm();
        home.observe(e, 60);
        home.idle(idle);
        expect("Home unknown");
    }
    confirm();
    home.invalidate("Link lost");
    expect("Home unknown");
    home.commandSent("$H\n", 400);
    home.observe("error:9", 110);
    home.acknowledge();
    home.idle(idle);
    expect("Home unknown");
    home.commandSent("$H\n", 2);
    home.tick(UINT32_MAX-10);
    expect("Homing");
    home.acknowledge();
    home.observe(idle, 2);
    home.idle(idle);
    expect("Home unknown");
    home.commandSent("$H\n", 800);
    home.acknowledge();
    home.idle("<Idle|MPos:0");
    expect("Home unknown");
    puts("PASS: unknown, partial axis, zero, homing, acknowledgement then Idle, alarm, reset, loss, rejection, timeout and truncated status");
}
