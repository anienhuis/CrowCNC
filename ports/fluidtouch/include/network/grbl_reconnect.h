#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>

// Only the first status after an explicit web reconnect may restore motion.
// A later Idle must not arm a machine that was busy or offline at the time.
class GrblReconnect {
    enum class Phase { normal, waiting, blocked };
    Phase phase = Phase::normal;
    uint32_t requested = 0;
public:
    void begin(uint32_t now) { requested = now; phase = Phase::waiting; }
    void cancel() { if (phase == Phase::waiting) phase = Phase::blocked; }
    bool pending(uint32_t now) {
        if (phase == Phase::waiting && now - requested >= 4000) cancel();
        return phase == Phase::waiting;
    }
    bool normal() const { return phase == Phase::normal; }
    bool accept(const char *report, uint32_t now) {
        if (!pending(now)) return false;
        cancel();
        const char *pos = std::strstr(report, "|MPos:");
        const char *pins = std::strstr(report, "|Pn:");
        const char *accessories = std::strstr(report, "|A:");
        float x, y, z;
        char separator;
        return std::strncmp(report, "<Idle|", 6) == 0 && pos &&
            std::sscanf(pos + 6, "%f,%f,%f%c", &x, &y, &z, &separator) == 4 &&
            (separator == ',' || separator == '|' || separator == '>') &&
            std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
            (std::strstr(report, "|FS:0,0|") || std::strstr(report, "|FS:0,0>")) &&
            (!pins || pins[4] == '|' || pins[4] == '>') &&
            (!accessories || accessories[3] == '|' || accessories[3] == '>');
    }
};
