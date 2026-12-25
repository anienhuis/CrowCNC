#pragma once

#include <stdint.h>
#include <string.h>

// Evidence for this serial session only. Never used to authorize motion.
class GrblHoming {
    enum class Phase { unknown, sent, acknowledged, confirmed, previous };
    void (*forget)() = nullptr;
    Phase phase = Phase::unknown;
    const char *reason = "Home All has not been confirmed on this connection.";
    uint32_t deadline = 0;

public:
    void onForget(void (*fn)()) { forget = fn; }
    bool known() const { return phase == Phase::confirmed || phase == Phase::previous; }
    void previous() {
        if (phase != Phase::unknown) return;
        phase = Phase::previous;
        reason = "Saved machine position and offsets match. Controller uptime is unverified.";
    }
    bool pending() const { return phase == Phase::sent || phase == Phase::acknowledged; }
    const char *label() const {
        return pending() ? "Homing" : phase == Phase::confirmed ? "Homed" :
               phase == Phase::previous ? "Previously homed" : "Home unknown";
    }
    const char *detail() const { return reason; }
    void invalidate(const char *why) {
        if (forget) forget();
        phase = Phase::unknown;
        reason = why;
    }
    void commandSent(const char *command, uint32_t expires) {
        if (strcmp(command, "$H\n") != 0) return;
        if (forget) forget();
        deadline = expires;
        phase = Phase::sent;
        reason = "Waiting for Home All to finish.";
    }
    void tick(uint32_t now) {
        if (pending() && static_cast<int32_t>(now - deadline) >= 0)
            invalidate("Home All timed out.");
    }
    void observe(const char *line, uint32_t now) {
        tick(now);
        if (!strncmp(line, "Grbl ", 5)) invalidate("Controller restarted. Verify homing before relying on machine coordinates.");
        else if (!strncmp(line, "ALARM:", 6) || !strncmp(line, "<Alarm", 6))
            invalidate("Controller alarm. Machine position is unconfirmed.");
        else if (!strncmp(line, "<Home", 5) && !pending())
            invalidate("Homing was not initiated by this panel.");
        else if (pending() && !strncmp(line, "error:", 6))
            invalidate("Home All was rejected.");
    }
    // Called only from the setup handler that owns this command's reply.
    void acknowledge() {
        if (phase == Phase::sent) phase = Phase::acknowledged;
    }
    void idle(const char *line) {
        if (phase != Phase::acknowledged) return;
        if (strcmp(line, "<Idle>") && (strncmp(line, "<Idle|", 6) || line[strlen(line)-1] != '>')) {
            invalidate("Incomplete status after Home All.");
            return;
        }
        phase = Phase::confirmed;
        reason = "Home All acknowledged and Idle observed on this connection.";
    }
};

#include <stdio.h>
#include <cmath>

// Require fresh, simultaneous machine and offset triples on an Idle report.
struct HomeSnapshot {
    float xyz[6];
    bool read(const char *line) {
        if (strncmp(line, "<Idle|", 6) || line[strlen(line)-1] != '>') return false;
        for (int i = 0; i <= 3; i += 3) {
            const char *p = strstr(line, i ? "|WCO:" : "|MPos:");
            char end;
            if (!p) return false;
            p += i ? 5 : 6;
            if (sscanf(p, "%f,%f,%f%c", xyz+i, xyz+i+1, xyz+i+2, &end) != 4) return false;
            // The 4040-PRO appends an unused fourth axis to both fields.
            if (end == ',') {
                float extra;
                if (sscanf(p, "%*f,%*f,%*f,%f%c", &extra, &end) != 2 || extra != 0) return false;
            }
            if (end != '|' && end != '>') return false;
        }
        for (float v : xyz) if (!std::isfinite(v)) return false;
        return true;
    }
    bool matches(const HomeSnapshot &other) const {
        for (int i=0; i<6; ++i) if (xyz[i] != other.xyz[i]) return false;
        return true;
    }
};
