#pragma once

namespace fs { class File; }

struct GcodeBounds {
    double minX = 0, maxX = 0, minY = 0, maxY = 0;
    int workSystem = 0;
    bool hasPosition = false;
    double startX = 0, startY = 0; // First programmed XY destination, including rapids.
    double feedSeconds = 0, estimatedSeconds = 0;
    bool hasFeedTime = false;
    double minZ = 0, maxZ = 0;
    bool hasZ = false;
};

class GcodeBoundsReader {
public:
    bool rotary = false;
    static bool hasRotaryWord(const char *line);
    bool readLine(const char *line);
    GcodeBounds bounds;
    using Segment = void (*)(void *, double, double, double, double, bool);
    Segment segment = nullptr;
    void *segmentContext = nullptr;

private:
    void include(double x, double y);
    double units = 0;
    bool absolute = false;
    bool distanceModeKnown = false;
    bool xyPlane = true;
    bool ended = false;
    int motion = -1;
    double x = 0, y = 0;
    double feed = 0, z = 0;
    bool zKnown = false;
};

// Service the serial controller between SD blocks when called from the UI or HTTP server.
bool readGcodeBounds(fs::File &file, GcodeBoundsReader &reader, unsigned &lineNumber,
                     void (*serviceController)());
