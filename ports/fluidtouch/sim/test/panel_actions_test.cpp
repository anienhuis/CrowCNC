#include "network/panel_actions.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace PanelActions;

int main() {
    assert(macroFile("Macro-Fence 1.nc"));
    assert(macroFile("Macro-fixture.tap"));
    assert(macroFile("Macro-tool.gcode"));
    for (auto invalid : {"job.nc", "Macro-.nc", "Macro-../job.nc", "Macro-a.nc.bak", "Macro-a\nb.nc"})
        assert(!macroFile(invalid));

    const char *alarm="<Alarm|MPos:1,2,-3|FS:0,0>";
    assert(unlockAllowed(alarm,500));
    assert(!unlockAllowed(alarm,600));
    assert(!unlockAllowed("<Alarm|FS:0,0|Pn:X>",1));
    assert(!unlockAllowed("<Idle|FS:0,0>",1));
    assert(!unlockAllowed("<Alarm|FS:0,50>",1));
    assert(!unlockAllowed("<Alarm|FS:0,0|",1));
    assert(zTravel(-25,-80,80) && zTravel(30,0,80));
    assert(!zTravel(-25,1,80) && !zTravel(-30,-81,80));
    assert(!zTravel(25,NAN,80) && !zTravel(0,-2,80));
    float start[]={100,50,-20}, offset[]={30,20,-30};
    auto check=[&](const char *report){return verifyTarget(report,start,offset);};
    assert(check("<Idle|MPos:100,50,-20,0|FS:0,0|WCO:30,20,-30,0>")==Check::send);
    assert(check("<Idle|MPos:100,50,-20|FS:0,0>")==Check::wait);
    assert(check("<Idle|MPos:100,50,-20|FS:0,0|WCO:33,20,-30>")==Check::reject);
    assert(check("<Idle|MPos:101,50,-20|FS:0,0|WCO:30,20,-30>")==Check::reject);
    assert(check("<Idle|MPos:100,50,-20|FS:0,0|Pn:P|WCO:30,20,-30>")==Check::reject);
    assert(check("<Run|FS:0,0>")==Check::reject);
    assert(check("<Idle|FS:1,0>")==Check::reject);
    puts("PASS macro paths, alarm freshness, pin and feed checks, Z limits, barrier and coordinate changes");
}
