#pragma once
#include <cmath>
#include <stdint.h>
#include <stdio.h>

struct JogVector {
    float x=0, y=0, z=0; // mm/min
    static constexpr unsigned padMaxXY=800;
    bool command(char (&out)[72], bool physicalPad=false) const {
        float speed = sqrtf(x*x+y*y+z*z);
        if (!std::isfinite(speed) || speed < 1 || (z && (x || y))) return false;
        float cap = z ? 120 : (physicalPad ? padMaxXY : 600);
        float feed = speed < cap ? speed : cap;
        // One 50 ms segment at most, never catch up after a UI stall.
        float k = feed / (1200 * speed);
        if (z) snprintf(out,sizeof(out),"$J=G91 G21 Z%.4f F%.0f\n",z*k,feed);
        else snprintf(out,sizeof(out),"$J=G91 G21 X%.4f Y%.4f F%.0f\n",x*k,y*k,feed);
        return true;
    }
};

// One fresh sample per segment. The serial state machine separately requires
// acknowledgment of the last command. Missed periods never accumulate credit.
struct JogPacer {
    uint32_t sentAt=0, nextAt=0;
    bool streaming=false;
    // Physical pad only. Overlap the first pair by 20 ms to absorb loop jitter.
    // Advance on a fixed cadence, never bank missed slots or issue a burst.
    void beginPad() { streaming=false; fresh=false; }
    void sentPad(uint32_t now) {
        const uint32_t late=now-nextAt;
        nextAt=now+(!streaming || late>=20 ? 30 : 50-late);
        streaming=true;
        sent(now);
    }
    bool padDue(uint32_t now) const {
        return streaming && fresh && int32_t(now-nextAt)>=0;
    }
    bool fresh=false;
    void sent(uint32_t now) { sentAt=now; fresh=false; }
    bool due(uint32_t now) const { return fresh && now-sentAt>=50; }
};

// Service from the main loop between blocking stages, independently of LVGL ticks.
struct PadSchedule {
    uint32_t lastPoll=0, lastCheckpoint=0, longest=0;
    const char *stage="startup";
    bool due(uint32_t now, const char *completed) {
        const uint32_t elapsed=now-lastCheckpoint;
        lastCheckpoint=now;
        if (elapsed>longest) { longest=elapsed; stage=completed; }
        if (now-lastPoll<25) return false;
        lastPoll=now;
        return true;
    }
    void finish(uint32_t now) {
        lastCheckpoint=now;
        longest=0;
        stage="loop";
    }
};

struct MiniPad {
    struct Sample { uint8_t x,y,stick,a,yellow,b,blue; };
    enum class Arm { locked, ready, pressing, held, releasing };
    Arm arm=Arm::locked;
    bool armed=false, precision=false, moving=false;
    unsigned speed=0, timeout=20;
    const char *stopReason="Disarmed";
    bool recenter=false;
    // No pending move may survive a jog cancellation. If a new deflection
    // arrives before Idle, require a fresh center after the reply drains.
    bool waitForCenter(bool draining) {
        if (!armed) return false;
        if (draining && moving) recenter=true;
        if (!draining && !moving) recenter=false;
        return recenter;
    }
    uint32_t last=0, lastUse=0, moveStart=0;
    bool centerRequired=false;
    // Ease into XY over 100 ms. Never filter releases or continue an old axis.
    float gain=0;
    uint8_t prevBlue=8, prevStick=8;

    static constexpr unsigned speedCount=4;
    unsigned xyFeed() const { return precision ? 30 : (speed==3 ? JogVector::padMaxXY : (speed+1)*200); }
    unsigned zFeed() const { return precision ? 10 : (speed>=2 ? 120 : (speed+1)*40); }
    const char *mode() const { return speed==0 ? "Slow" : speed==1 ? "Medium" : speed==2 ? "Fast" : "Turbo"; }
    // Prefer the down edge. A delayed single-click must not count twice.
    uint32_t blueDown=0, whiteDown=0;
    bool sawBlue=false;
    void blueEvent(uint8_t code,uint32_t now) {
        if (code==0 && prevBlue!=0) {
            sawBlue=true;
            blueDown=now;
            speed=(speed+1)%speedCount;
        } else if (code==3 && prevBlue!=3) {
            if (!sawBlue || now-blueDown>1000) speed=(speed+1)%speedCount;
            sawBlue=false;
        }
        prevBlue=code;
    }
    void reset(const char *why="Disarmed") {
        if (armed) stopReason=why;
        recenter=false;
        arm=Arm::locked;
        armed=moving=centerRequired=false;
        gain=0;
        prevBlue=prevStick=8;
    }
    unsigned seconds(uint32_t now) const {
        unsigned elapsed=(now-lastUse)/1000;
        return armed && elapsed<timeout ? timeout-elapsed : 0;
    }
    static float axis(int v) {
        int delta=v-128;
        return abs(delta)<=20 ? 0 : (delta > 0 ? delta-20 : delta+20)/108.f;
    }
    static bool valid(uint8_t event) { return event<=6 || event==8; }
    JogVector read(Sample s, uint32_t now) {
        if (now-last>120) reset("Pad data late");
        if (armed && !seconds(now)) reset("Idle timeout");
        last=now;
        float x=axis(s.x), y=axis(s.y);
        bool neutral=!x && !y && s.a==8 && s.yellow==8;
        bool modesIdle=s.blue==8 && s.stick==8;
        if (!valid(s.a) || !valid(s.yellow) || !valid(s.b) || !valid(s.blue) || !valid(s.stick)) {
            reset("Bad pad data"); return {};
        }
        // Require a complete press, hold and release, all at center.
        // Any white-button activity after arming disarms immediately.
        if (s.b!=8) {
            if (armed || !neutral || !modesIdle) reset("White button");
            else if (s.b==0 && (arm==Arm::ready || arm==Arm::pressing)) {
                if (arm==Arm::ready) whiteDown=now;
                arm=Arm::pressing;
            } else if ((s.b==5 || s.b==6) && (arm==Arm::pressing || arm==Arm::held)) arm=Arm::held;
            else if (s.b==1 && (arm==Arm::held || arm==Arm::releasing)) arm=Arm::releasing;
            else reset();
            return {};
        }
        if (neutral) {
            if (moving) lastUse=now;
            gain=0;
            centerRequired=false;
            // No-event samples can separate the initial press from long hold.
            // Never arm from a tap, a held-at-start button or a stale sample.
            if (modesIdle && arm==Arm::pressing && now-whiteDown<1500) return {};
            if (modesIdle && (arm==Arm::held || arm==Arm::releasing)) {
                armed=true;
                lastUse=now;
            }
            blueEvent(s.blue,now);
            if (s.stick==3 && prevStick!=3) precision=!precision;
            prevStick=s.stick;
            moving=false;
            arm=modesIdle ? Arm::ready : Arm::locked;
            return {};
        }
        if (!armed || !modesIdle || arm!=Arm::ready ||
            ((x || y) && (s.a!=8 || s.yellow!=8)) || (s.a!=8 && s.yellow!=8)) {
            reset(!modesIdle || arm!=Arm::ready ? "Mode button" : "Axis conflict");
            return {};
        }
        if (centerRequired) return {};
        float feed=xyFeed();
        float z=zFeed();
        JogVector v{x*feed,y*feed,s.a==6 ? -z : s.yellow==6 ? z : 0};
        if (!v.x && !v.y && !v.z) { moving=false; return {}; }
        // A stuck deflection must not keep renewing the inactivity timer forever.
        if (!moving) moveStart=now;
        if (now-moveStart>=60000) {
            moving=false;
            centerRequired=true;
            gain=0;
            lastUse=now;
            return {};
        }
        if (v.x || v.y) {
            gain=fminf(1.f, .25f+(now-moveStart)/100.f);
            v.x*=gain;
            v.y*=gain;
        }
        // Do not raise the old diagonal ceiling when a lower mode is selected.
        const float magnitude=hypotf(v.x,v.y);
        const float limit=speed==3 ? float(JogVector::padMaxXY) : 600.f;
        if (magnitude>limit) {
            v.x*=limit/magnitude;
            v.y*=limit/magnitude;
        }
        moving=true;
        lastUse=now;
        return v;
    }
};
