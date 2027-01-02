#include "network/panel_actions.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace PanelActions;

int main() {
    float pos[4];
    assert(rotaryPosition("<Idle|MPos:0.000,0.000,1.000,0.000|FS:0,0>",pos));
    assert(rotaryPosition("<Idle|MPos:-2,3,4,-10.125|FS:0,0|WCO:0,0,0,0>",pos));
    assert(pos[3]==-10.125f);
    for(auto line:{"<Idle|MPos:0,0,1|FS:0,0>","<Idle|MPos:0,0,1,nan|FS:0,0>",
                   "<Idle|MPos:0,0,1,0|FS:0,0|Pn:X>","<Idle|MPos:0,0,1,0|FS:0,50>",
                   "<Run|MPos:0,0,1,0|FS:0,0>","<Idle|MPos:0,0,1,0|FS:0,0"})
        assert(!rotaryPosition(line,pos));
    char cmd[64];
    assert(rotaryCommand(cmd,90,1000,1000) && !strcmp(cmd,"$J=G91 G21 A90.000 F1000\n"));
    assert(rotaryCommand(cmd,-.1f,50,1000) && !strcmp(cmd,"$J=G91 G21 A-0.100 F50\n"));
    for(float v:{0.f,0.0001f,90.1f,-91.f,NAN,INFINITY}) assert(!rotaryCommand(cmd,v,100,1000));
    assert(!rotaryCommand(cmd,1,49,1000) && !rotaryCommand(cmd,1,1001,1000));
    assert(!rotaryCommand(cmd,1,50,0) && !rotaryCommand(cmd,1,1000,999));
    assert(rotaryCommand(cmd,45,1200,1200) && !strcmp(cmd,"$J=G91 G21 A45.000 F1200\n"));
    assert(RotaryJog::limit(1000.7)==1000 && RotaryJog::limit(INFINITY)==0);
    assert(RotaryJog::limit(100000)==5000 && RotaryJog::limit(49.9)==0);
    float selected[RotaryJog::count];
    assert(RotaryJog::parse(RotaryJog::effectiveList("50,25,10,1,0.1"),selected)==6);
    assert(!strcmp(RotaryJog::effectiveList("1,20,30"),"1,20,30"));
    const float expected[]={.1f,1,5,10,45,90};
    for(int i=0;i<6;i++)assert(selected[i]==expected[i]);
    for(auto s:{"1,2,3,4,5,6,7","0","90.01","nan","1,,3","45,","-1","1;G1","0.0001"})
        assert(!RotaryJog::parse(s,selected));
    float angle=0;
    int rate=0;
    for(auto s:{"0.1","1","5","10","45","90"}){
        for(auto dir:{"+","-"}){
            assert(RotaryJog::request(s,dir,"1000",RotaryJog::presets,angle,rate));
            assert(angle==static_cast<float>(atof(s))*(*dir=='-'?-1.f:1.f) && rate==1000);
            assert(rotaryCommand(cmd,angle,rate,1000));
        }
    }
    assert(!RotaryJog::request("90","-","1000","1,5,10",angle,rate));
    assert(!RotaryJog::request("45","-X","1000",RotaryJog::presets,angle,rate));
    for(auto s:{"90X1","45,1","NaN","180","-10","10\nG0"})
        assert(!RotaryJog::request(s,"+","1000",RotaryJog::presets,angle,rate));
    for(auto feed:{"1000 Y1","1e3","invalid","49"," 50","+50","99999"})
        assert(!RotaryJog::request("90","+",feed,RotaryJog::presets,angle,rate));
    puts("PASS: rotary commands and stationary four-axis status checks");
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
