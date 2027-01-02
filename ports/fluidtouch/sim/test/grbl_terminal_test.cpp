#include "network/grbl_terminal.h"
#include <cassert>
#include <cstring>
#include <cstdio>
#include <string>

int main() {
    GrblTerminal t;
    for (auto line : {"","$0","$I=abc","$G G0","$H","$J=G91 X1","$RST=*","$103=7\n",
         "$103=1\rG0 X1","$103=1!","$103=1?","$103=~","$103=1e4","$-1=1","$103=1.2.3",
         "$103=-1","$103=", "$013=1","$256=1","$0=1;","$103=.9","$3=123456789","$103=1\x18","G1 X1"})
        assert(!t.begin(line,strlen(line)));
    assert(!t.begin("$1=2\0!",6));
    auto start=[&](const char *s) {
        assert(t.begin(s,strlen(s)));
        assert(!t.begin("?",1));
        assert(!t.receive("ok",true));
        assert(!t.receive("[VER:1.1h]",true));
        assert(!t.receive("[OPT:V,15,128]",true));
        assert(!strcmp(t.receive("ok",true),"?"));
    };
    // Synthetic vendor build ID and labels must survive the request barrier.
    start("$I");
    assert(!strcmp(t.receive("<Idle|FS:0,0>",true),"$I\n"));
    for(auto s:{"[VER:ARM32 V0.0.TEST:]","[OPT:ABC,32,256]","ok"})t.receive(s,true);
    assert(!t.busy() && !strcmp(t.output,"[VER:ARM32 V0.0.TEST:]\n[OPT:ABC,32,256]\nok"));
    start("$$");
    assert(!strcmp(t.receive("<Idle|FS:0,0>",true),"$$\n"));
    t.receive("$133=720.000 (A aixs max travel:mm)",true);
    t.receive("ok",true);
    assert(!t.busy() && !strcmp(t.output,"$133=720.000 (A aixs max travel:mm)\nok"));
    start("?");
    t.receive("<Idle|FS:0,0>",true);
    assert(!t.busy()&&!strcmp(t.output,"<Idle|FS:0,0>"));
    start("$103=177.778");
    t.receive("<Run|FS:60,0>",false);
    assert(!t.busy()&&strstr(t.output,"cancelled"));
    start("$103=177.778");
    assert(!strcmp(t.receive("<Idle|FS:0,0>",true),"$103=177.778\n"));
    assert(t.saving());
    assert(!strcmp(t.receive("ok",true),"$$\n"));
    for(auto s:{"$10=1","$103=177.778","$113=1000","<Idle|FS:0,0>","ok"})t.receive(s,true);
    assert(!t.busy()&&!strcmp(t.output,"ok\n$103=177.778\nok"));
    start("$$");
    assert(!strcmp(t.receive("<Idle|FS:0,0>",true),"$$\n"));
    t.receive("ok",true);
    assert(strstr(t.output,"No matching"));
    start("$$");
    t.receive("<Idle|FS:0,0>",true);
    for(auto s:{"$0=10","$103=177.778","<Idle|FS:0,0>","$133=360","ok"})t.receive(s,true);
    assert(!strcmp(t.output,"$0=10\n$103=177.778\n$133=360\nok"));
    for(auto s:{"error:3","ALARM:2","Grbl 1.1h"}){
        start("$10=2");
        t.receive("<Idle|FS:0,0>",true);
        t.receive(s,true);
        assert(!t.busy()&&!strcmp(t.output,s));
    }
    start("$G");
    t.receive("<Idle|FS:0,0>",true);
    t.receive("[GC:G0 G54 G17]",true);
    t.receive("ok",true);
    assert(!strcmp(t.output,"[GC:G0 G54 G17]\nok"));
    start("$I");
    t.receive("<Idle|FS:0,0>",true);
    t.receive("[VER:1.1h]",true);
    for(int i=0;i<800;i++)t.receive("[OPT:ABC,128,15]",true);
    t.receive("ok",true);
    assert(strstr(t.output,"truncated")&&!t.busy());
    start("$3=0");
    t.fail("Disconnected");
    assert(!t.busy()&&!t.receive("<Idle|FS:0,0>",true));
    puts("PASS: terminal grammar, serial isolation, fresh Idle, reports, write/readback, interruption and bounds");
}
