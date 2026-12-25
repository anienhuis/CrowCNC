#include "network/pendant.h"
#include "network/grbl_homing.h"
#include <cassert>
#include <cstring>

int main() {
    HomeSnapshot saved{}, now{};
    assert(saved.read("<Idle|MPos:113.096,307.416,-22.160,0.000|FS:0,0|WCO:150.000,13.400,-47.160,0.000>"));
    assert(now.read("<Idle|MPos:113.096,307.416,-22.160|WCO:150.000,13.400,-47.160>") && saved.matches(now));
    assert(!now.read("<Idle|MPos:1,2,3,4|WCO:0,0,0,0>"));
    assert(!now.read("<Idle|MPos:1,2,3,0|WCO:0,0,0,>"));
    assert(saved.read("<Idle|MPos:1,2,-3|FS:0,0|WCO:10,20,-30>"));
    assert(now.read("<Idle|WCO:10,20,-30|MPos:1,2,-3>") && saved.matches(now));
    assert(!now.read("<Idle|MPos:1,2,-3>"));
    assert(!now.read("<Run|MPos:1,2,-3|WCO:10,20,-30>"));
    assert(!now.read("<Idle|MPos:nan,2,-3|WCO:10,20,-30>"));
    for (auto &v : now.xyz) v=0;
    for (int i=0;i<6;i++) {
        now=saved;
        now.xyz[i]+=0.001f;
        assert(!saved.matches(now));
    }
    GrblHoming h;
    h.previous();
    assert(!strcmp(h.label(),"Previously homed"));
    h.observe("Grbl 1.1h",0);
    assert(!h.known());
    h.previous();
    h.observe("<Alarm|MPos:0,0,0>",1);
    assert(!h.known());

    MiniPad buttons;
    assert(buttons.xyFeed()==200 && buttons.zFeed()==40);
    buttons.blueEvent(0,40);
    buttons.blueEvent(0,80);
    buttons.blueEvent(1,120);
    buttons.blueEvent(8,160);
    buttons.blueEvent(3,440);
    assert(buttons.speed==1 && buttons.xyFeed()==400 && buttons.zFeed()==80);
    buttons.blueEvent(8,480);
    buttons.blueEvent(3,1200);
    assert(buttons.speed==2 && buttons.xyFeed()==600 && buttons.zFeed()==120);
    buttons.blueEvent(0,1300);
    assert(buttons.speed==3 && buttons.xyFeed()==800 && buttons.zFeed()==120);
    assert(!strcmp(buttons.mode(),"Turbo"));
    buttons.blueEvent(3,1450);
    assert(buttons.speed==3);
    buttons.blueEvent(8,1500);
    buttons.blueEvent(0,1600);
    assert(buttons.speed==0);
    buttons.precision=true;
    assert(buttons.xyFeed()==30 && buttons.zFeed()==10);
    MiniPad pad;
    MiniPad::Sample s={128,128,8,8,8,8,8};
    char cmd[72];
    uint32_t t=0;
    auto step=[&](){return pad.read(s,t+=40).command(cmd,true);};
    assert(!step());
    s.b=0; assert(!step());
    s.b=8;
    for(int i=0;i<20;i++) assert(!step() && !pad.armed);
    s.b=6; assert(!step() && pad.arm==MiniPad::Arm::held);
    s.b=8; assert(!step() && pad.armed);
    s.b=0; assert(!step() && !pad.armed);
    pad.reset();
    auto enable=[&](){
        s={128,128,8,8,8,8,8}; assert(!step());
        s.b=0; assert(!step());
        s.b=6; assert(!step() && !pad.armed);
        s.b=1; assert(!step() && !pad.armed);
        s.b=8; assert(!step() && pad.armed);
    };
    s.b=6; s.x=255; assert(!step());
    s.x=128; s.b=8; assert(!step() && !pad.armed);
    s.b=0; assert(!step()); s.b=8; assert(!step() && !pad.armed);
    s.b=0; assert(!step()); s.x=200; s.b=6; assert(!step());
    s.b=8; assert(!step() && !pad.armed);
    enable();
    s.x=255; assert(step() && strstr(cmd,"X0.0413"));
    assert(step() && strstr(cmd,"X0.1073"));
    assert(step() && strstr(cmd,"X0.1651"));
    s.x=128; assert(!step() && pad.armed);
    s.x=225; assert(step() && pad.waitForCenter(true));
    assert(step() && pad.waitForCenter(false));
    s.x=128; assert(!step() && !pad.waitForCenter(false) && pad.armed);
    s.x=225; assert(step() && !pad.waitForCenter(false));
    s.b=0; assert(!step() && !pad.armed);
    assert(!strcmp(pad.stopReason,"White button"));
    s.b=6; assert(!step());
    enable();
    s.blue=3; assert(!step() && pad.speed==1);
    assert(!step() && pad.speed==1);
    s.blue=8; s.stick=3; assert(!step() && pad.precision);
    s.stick=8; assert(!step());
    s.a=6; assert(step() && strstr(cmd,"Z-0.0083"));
    s.a=8; s.yellow=6; assert(step() && strstr(cmd,"Z0.0083"));
    s.a=6; assert(!step() && !pad.armed);
    enable(); s.y=0; assert(step());
    t+=200; assert(!step() && !pad.armed && !strcmp(pad.stopReason,"Pad data late"));
    enable(); s.y=0;
    for (int i=0;i<1500;i++) assert(step() && pad.armed);
    assert(!step() && pad.armed && pad.centerRequired);
    assert(!step() && pad.centerRequired);
    s.y=128; assert(!step() && pad.armed && !pad.centerRequired);
    s.x=255; assert(step());
    pad.reset();
    for (unsigned timeout=20;timeout<=30;timeout+=10) {
        t=UINT32_MAX-1000;
        pad.timeout=timeout;
        enable();
        for (unsigned i=0;i<timeout*25-2;i++) assert(!step() && pad.armed);
        s.x=255; assert(step());
        s.x=128;
        for (unsigned i=0;i<timeout*25;i++) assert(!step() && pad.armed);
        assert(!step() && !pad.armed);
    }
    // A 151 ms gap is unsafe. Shorter phases totalling 151 ms can now be
    // serviced between stages, without relaxing either watchdog.
    enable();
    s.x=200; assert(step());
    PadSchedule sched;
    sched.lastPoll=t;
    sched.finish(t);
    auto stage=[&](uint32_t duration,const char *name) {
        t+=duration;
        if (!sched.due(t,name)) return false;
        bool motion=pad.read(s,t).command(cmd);
        sched.finish(t);
        return motion;
    };
    assert(!stage(10,"web") && stage(35,"status"));
    assert(stage(61,"screen") && stage(45,"web") && pad.armed);
    assert(!stage(151,"screen") && !pad.armed && !strcmp(pad.stopReason,"Pad data late"));
    assert(!stage(25,"web") && !pad.armed);
    assert(!sched.due(t,"status"));
    sched.lastPoll=UINT32_MAX-15;
    sched.finish(sched.lastPoll);
    assert(!sched.due(3,"web") && sched.due(11,"screen"));
    assert(sched.longest==19 && !strcmp(sched.stage,"web"));
    JogPacer pacer;
    pacer.beginPad();
    uint32_t start=UINT32_MAX-15;
    pacer.sentPad(start);
    for(unsigned i=1;i<=1200;i++) {
        uint32_t due=start+i*50-20;
        assert(!pacer.padDue(due));
        pacer.fresh=true;
        assert(!pacer.padDue(due-1) && pacer.padDue(due));
        pacer.sentPad(due+i%12);
    }
    pacer.fresh=true;
    assert(pacer.padDue(start+60100));
    pacer.sentPad(start+60100);
    pacer.fresh=true;
    assert(!pacer.padDue(start+60129) && pacer.padDue(start+60130));
    pacer.beginPad();
    assert(!pacer.padDue(start+60200));
    pacer.sent(0);
    for (unsigned i=0;i<100;i++) {
        pacer.fresh=true;
        assert(!pacer.due(i*50+49));
        assert(pacer.due(i*50+50));
        pacer.sent(i*50+50);
        assert(!pacer.due(i*50+500));
    }
    assert((JogVector{12000,0,0}.command(cmd)) && strstr(cmd,"X0.5000 Y0.0000 F600"));
    assert((JogVector{0,0,-900}.command(cmd)) && strstr(cmd,"Z-0.1000 F120"));
    assert(!(JogVector{1,0,1}.command(cmd)));
    assert(!(JogVector{NAN,0,0}.command(cmd)));
    assert((JogVector{12000,0,0}.command(cmd,true)) && strstr(cmd,"X0.6667 Y0.0000 F800"));
    assert((JogVector{0,0,900}.command(cmd,true)) && strstr(cmd,"Z0.1000 F120"));
    pad.reset();
    pad.precision=false;
    enable();
    pad.speed=2;
    s.x=s.y=0;
    for(int i=0;i<4;++i) assert(step());
    assert(pad.read(s,t+=40).command(cmd,true) && strstr(cmd,"F600"));
    s.x=s.y=128;
    assert(!step());
    s.blue=0; assert(!step() && pad.speed==3);
    s.blue=8; assert(!step() && pad.armed); // release at center before deflecting
    s.x=s.y=0;
    for(int i=0;i<4;++i) assert(step());
    assert(pad.read(s,t+=40).command(cmd,true) && strstr(cmd,"F800"));
    s.x=s.y=128; assert(!step() && pad.armed);
    s.stick=3; assert(!step() && pad.precision && pad.xyFeed()==30 && pad.zFeed()==10);
    puts("Home snapshots, NULLLAB event replay and jog bounds passed");
}
