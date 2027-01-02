#include "network/gcode_bounds.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

// Inspect executable words even if an earlier block defeated planar analysis.
bool GcodeBoundsReader::hasRotaryWord(const char *p) {
    bool comment = false, axis = false;
    for (; *p; ++p) {
        if (*p == '(') { comment = true; continue; }
        if (comment) { if (*p == ')') comment = false; continue; }
        if (*p == ';') break;
        if (*p == ' ' || *p == '\t' || *p == '\r') continue;
        if (axis && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.')) return true;
        axis = *p == 'A' || *p == 'a';
    }
    return false;
}

namespace {
constexpr double pi = 3.14159265358979323846;

// Planning assumptions only, never sent to GRBL. Approximate ramps on
// rapids and changes of motion type, not a full planner simulation.
double moveTime(double distance, int mode, double feed, bool ramp) {
    if (distance <= 0) return 0;
    constexpr double rapid = 2000, acceleration = 100; // mm/min, mm/s²
    const double speed = (mode == 0 ? rapid : std::min(feed, rapid)) / 60;
    if (speed <= 0) return 0;
    if (!ramp && mode != 0) return distance / speed;
    return distance < speed * speed / acceleration ? 2 * std::sqrt(distance / acceleration)
        : distance / speed + speed / acceleration;
}

double positiveAngle(double angle) {
    // Clockwise distances to the 270-degree extremum can be below -2*pi.
    // Reduce first so a negative remainder cannot pass the sweep check.
    const double wrapped = std::fmod(angle, 2 * pi);
    return wrapped < 0 ? wrapped + 2 * pi : wrapped;
}
}

void GcodeBoundsReader::include(double px, double py) {
    if (!bounds.hasPosition) {
        bounds.startX = px;
        bounds.startY = py;
        bounds.minX = bounds.maxX = px;
        bounds.minY = bounds.maxY = py;
        bounds.hasPosition = true;
        return;
    }
    bounds.minX = std::min(bounds.minX, px);
    bounds.maxX = std::max(bounds.maxX, px);
    bounds.minY = std::min(bounds.minY, py);
    bounds.maxY = std::max(bounds.maxY, py);
}

bool GcodeBoundsReader::readLine(const char *line) {
    bool seen[26] = {};
    double values[26] = {};
    const int previousMotion = motion;
    bool endProgram = false;
    bool dwell = false;
    while (*line) {
        if (*line == ';') break;
        if (*line == '(') {
            while (*line && *line != ')') ++line;
            if (!*line) return false;
            ++line;
            continue;
        }
        if (*line == ' ' || *line == '\t' || *line == '\r') {
            ++line;
            continue;
        }
        if (ended) return false;
        char letter = *line++;
        if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
        if (letter < 'A' || letter > 'Z') return false;
        const char *start = line;
        if (*line == '-' || *line == '+') ++line;
        while ((*line >= '0' && *line <= '9') || *line == '.') ++line;
        const size_t length = line - start;
        char number[32] = {};
        if (!length || length >= sizeof(number)) return false;
        std::memcpy(number, start, length);
        char *end = nullptr;
        const double value = std::strtod(number, &end);
        if (end != number + length || !std::isfinite(value) || std::fabs(value) > 1e6) return false;

        if (letter == 'G') {
            if (value == 0 || value == 1 || value == 2 || value == 3 || value == 80) motion = static_cast<int>(value);
            else if (value == 20 || value == 21) units = value == 20 ? 25.4 : 1;
            else if (value == 90 || value == 91) {
                absolute = value == 90;
                distanceModeKnown = true;
            } else if (value == 17 || value == 18 || value == 19) xyPlane = value == 17;
            else if (value >= 54 && value <= 59 && std::floor(value) == value) {
                const int system = static_cast<int>(value);
                if ((bounds.workSystem && bounds.workSystem != system) ||
                    (bounds.hasPosition && !bounds.workSystem)) return false;
                bounds.workSystem = system;
            } else if (value == 4) dwell = true;
            else if (value != 40 && value != 49 && value != 91.1 && value != 94) return false;
        } else if (letter == 'M') {
            if (value == 2 || value == 30) endProgram = true;
            else if (value != 0 && value != 1 && value != 3 && value != 4 && value != 5 &&
                     value != 7 && value != 8 && value != 9) return false;
        } else {
            if (seen[letter - 'A']) return false;
            switch (letter) {
                case 'X': case 'Y': case 'Z': case 'I': case 'J': case 'K': case 'R':
                case 'F': case 'S': case 'N': case 'P': case 'T': break;
                default: return false;
            }
            seen[letter - 'A'] = true;
            values[letter - 'A'] = value;
        }
    }

    ended = endProgram;
    if (dwell && values['P' - 'A'] > 0) bounds.estimatedSeconds += values['P' - 'A'];
    const bool hasX = seen['X' - 'A'], hasY = seen['Y' - 'A'];
    const bool hasZ = seen['Z' - 'A'];
    const bool hasI = seen['I' - 'A'], hasJ = seen['J' - 'A'], hasR = seen['R' - 'A'];
    const bool arc = motion == 2 || motion == 3;
    // FreeCAD's GRBL post emits K0 on XY arcs. It has no in-plane effect.
    if (seen['K' - 'A'] && (!arc || !xyPlane || hasR || !(hasI || hasJ) || values['K' - 'A'] != 0))
        return false;
    if (seen['F' - 'A']) feed = values['F' - 'A'] * units;
    const double dz = hasZ && units && distanceModeKnown && (!absolute || zKnown)
        ? values['Z' - 'A'] * units - (absolute ? z : 0) : 0;
    if (hasZ && units && distanceModeKnown) {
        if (absolute) {
            if (zKnown && motion == 1 && !hasX && !hasY && feed > 0) {
                bounds.feedSeconds += 60 * std::fabs(dz) / feed;
                bounds.hasFeedTime = true;
            }
            z = values['Z' - 'A'] * units;
            zKnown = true;
        } else if (zKnown) {
            z += dz;
        }
    }
    if (hasZ && zKnown && units && distanceModeKnown) {
        bounds.minZ = bounds.hasZ ? std::min(bounds.minZ, z) : z;
        bounds.maxZ = bounds.hasZ ? std::max(bounds.maxZ, z) : z;
        bounds.hasZ = true;
    }
    if (!hasX && !hasY && !hasI && !hasJ && !hasR) {
        if (hasZ && (motion == 0 || motion == 1))
            bounds.estimatedSeconds += moveTime(std::fabs(dz), motion, feed, true);
        if (hasZ && !absolute && motion == 1 && feed > 0) {
            bounds.feedSeconds += 60 * std::fabs(dz) / feed;
            bounds.hasFeedTime = true;
        }
        return !(arc && hasZ);
    }
    if (!units || !distanceModeKnown || motion < 0 || motion > 3 || dwell || seen['P' - 'A']) return false;
    if (!bounds.hasPosition && (!absolute || !hasX || !hasY || arc)) return false;

    const double nextX = hasX ? values['X' - 'A'] * units + (absolute ? 0 : x) : x;
    const double nextY = hasY ? values['Y' - 'A'] * units + (absolute ? 0 : y) : y;
    double travel = bounds.hasPosition ? std::hypot(nextX - x, nextY - y) : 0;
    if (arc) {
        if (!xyPlane || (hasR == (hasI || hasJ))) return false;
        double centerX = x + values['I' - 'A'] * units;
        double centerY = y + values['J' - 'A'] * units;
        if (hasR) {
            const double requested = values['R' - 'A'] * units;
            const double dx = nextX - x, dy = nextY - y;
            const double chord = std::hypot(dx, dy);
            if (chord == 0 || chord > 2 * std::fabs(requested)) return false;
            const double sign = (motion == 2) == (requested > 0) ? -1 : 1;
            const double offset = sign * std::sqrt(std::max(0.0, requested * requested - chord * chord / 4));
            centerX = (x + nextX) / 2 - dy / chord * offset;
            centerY = (y + nextY) / 2 + dx / chord * offset;
        }
        const double radius = std::hypot(x - centerX, y - centerY);
        const double endRadius = std::hypot(nextX - centerX, nextY - centerY);
        if (radius == 0 || std::fabs(radius - endRadius) > 0.005) return false;
        const double startAngle = std::atan2(y - centerY, x - centerX);
        const double endAngle = std::atan2(nextY - centerY, nextX - centerX);
        const double direction = motion == 3 ? 1 : -1;
        const double sweep = (x == nextX && y == nextY) ? 2 * pi :
                             positiveAngle(direction * (endAngle - startAngle));
        travel = radius * sweep;
        if (segment) {
            const int steps = std::max(1, static_cast<int>(std::ceil(sweep * 32)));
            double previousX = x, previousY = y;
            for (int step = 1; step <= steps; ++step) {
                const double angle = startAngle + direction * sweep * step / steps;
                const double px = step == steps ? nextX : centerX + std::cos(angle) * radius;
                const double py = step == steps ? nextY : centerY + std::sin(angle) * radius;
                segment(segmentContext, previousX, previousY, px, py, false);
                previousX = px;
                previousY = py;
            }
        }
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            const double angle = quadrant * pi / 2;
            if (positiveAngle(direction * (angle - startAngle)) <= sweep + 1e-9)
                include(centerX + std::cos(angle) * radius, centerY + std::sin(angle) * radius);
        }
    } else if (hasI || hasJ || hasR) {
        return false;
    }
    if (!arc && segment && bounds.hasPosition)
        segment(segmentContext, x, y, nextX, nextY, motion == 0);
    if (motion != 0 && feed > 0 && bounds.hasPosition) {
        bounds.feedSeconds += 60 * std::hypot(travel, dz) / feed;
        bounds.hasFeedTime = true;
    }
    bounds.estimatedSeconds += moveTime(std::hypot(travel, dz), motion, feed, previousMotion != motion);
    include(nextX, nextY);
    x = nextX;
    y = nextY;
    return true;
}
