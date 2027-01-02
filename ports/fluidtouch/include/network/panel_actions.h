#pragma once
#include "network/grbl_homing.h"
#include "network/rotary_jog.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>

namespace PanelActions {
inline bool macroFile(const char *name) {
    if (!name || strncmp(name,"Macro-",6)) return false;
    const char *dot = strrchr(name,'.');
    if (!dot || dot <= name+6 || strlen(name)>120 ||
        (strcmp(dot,".nc") && strcmp(dot,".tap") && strcmp(dot,".gcode"))) return false;
    for (auto p=name; *p; ++p)
        if (!isalnum((unsigned char)*p) && !strchr(" ._-",*p)) return false;
    return true;
}

inline bool unlockAllowed(const char *report, unsigned age) {
    return age < 600 && !strncmp(report,"<Alarm|",7) &&
        (strstr(report,"|FS:0,0|") || strstr(report,"|FS:0,0>")) &&
        !strstr(report,"|Pn:") && report[strlen(report)-1]=='>';
}

// Independent of XYZ travel: accept only a stationary four-axis report.
inline bool rotaryPosition(const char *line, float (&pos)[4]) {
    if (strncmp(line,"<Idle|",6) || strchr(line,'>')!=line+strlen(line)-1 ||
        strstr(line,"|Pn:") || (!strstr(line,"|FS:0,0|") && !strstr(line,"|FS:0,0>"))) return false;
    const char *m=strstr(line,"|MPos:");
    char end=0;
    if (!m || sscanf(m+6,"%f,%f,%f,%f%c",&pos[0],&pos[1],&pos[2],&pos[3],&end)!=5 ||
        (end!='|' && end!='>')) return false;
    for (float v:pos) if (!std::isfinite(v)) return false;
    return true;
}

inline bool rotaryCommand(char (&cmd)[64], float degrees, int feed, int limit) {
    if (!std::isfinite(degrees) || std::fabs(degrees)<0.001f || std::fabs(degrees)>RotaryJog::maxStep ||
        feed<RotaryJog::minFeed || feed>limit || feed>RotaryJog::maxFeed) return false;
    snprintf(cmd,sizeof(cmd),"$J=G91 G21 A%.3f F%d\n",degrees,feed);
    return true;
}

enum class Check { reject, wait, send };

// Only dispatch from a single complete, stationary sample after the GRBL barrier.
inline Check verifyTarget(const char *line, const float *start, const float *offset) {
    if (strncmp(line,"<Idle|",6) || strstr(line,"|Pn:") ||
        (!strstr(line,"|FS:0,0|") && !strstr(line,"|FS:0,0>"))) return Check::reject;
    if (!strstr(line,"|WCO:")) return Check::wait;
    HomeSnapshot report{};
    if (!report.read(line)) return Check::reject;
    for (unsigned i=0; i<3; ++i)
        if (report.xyz[i]!=start[i] || report.xyz[i+3]!=offset[i]) return Check::reject;
    return Check::send;
}

inline bool zTravel(float from, float to, float limit) {
    return limit>0 && std::fabs(from)<=limit && std::fabs(to)<=limit &&
        ((from>0 && to>=0) || (from<0 && to<=0) || (from==0 && to==0));
}
}
