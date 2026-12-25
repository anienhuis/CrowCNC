#pragma once

#include "network/gcode_bounds.h"
#include <cmath>

struct FrameTravel {
    double minX, maxX, minY, maxY;

    bool contains(double x, double y) const {
        return std::isfinite(x) && std::isfinite(y) &&
               x >= minX && x <= maxX && y >= minY && y <= maxY;
    }

    bool containsFrame(const GcodeBounds &bounds, double offsetX, double offsetY,
                       double startX, double startY) const {
        if (!(std::isfinite(minX) && std::isfinite(maxX) &&
              std::isfinite(minY) && std::isfinite(maxY) && minX < maxX && minY < maxY))
            return false;
        // Check the rounded coordinates that will be sent, including whether
        // rounding collapses a narrow rectangle into a line.
        const double left = std::round(bounds.minX * 1000) / 1000;
        const double right = std::round(bounds.maxX * 1000) / 1000;
        const double bottom = std::round(bounds.minY * 1000) / 1000;
        const double top = std::round(bounds.maxY * 1000) / 1000;
        // The XY envelope is convex, so endpoints cover both approaches:
        // current position to work origin, then work origin to the first corner.
        return bounds.hasPosition && left < right && bottom < top &&
               contains(startX, startY) && contains(offsetX, offsetY) &&
               contains(left + offsetX, bottom + offsetY) &&
               contains(right + offsetX, top + offsetY);
    }
};
