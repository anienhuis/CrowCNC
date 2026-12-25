#pragma once

#include "network/gcode_bounds.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

// Display only. Stock placement never changes the file bounds or work offset.
struct PreviewStock {
    enum Anchor { frontLeft, frontRight, center, backLeft, backRight };
    double xSize = 0, ySize = 0;
    int anchor = frontLeft;

    bool valid() const {
        return xSize >= 0.001 && xSize <= 10000 && ySize >= 0.001 && ySize <= 10000 &&
               anchor >= frontLeft && anchor <= backRight;
    }

    static double dimension(const char *text) {
        char *end = nullptr;
        const double value = std::strtod(text, &end);
        return end != text && !*end ? value : 0;
    }
    double minX() const {
        return anchor == center ? -xSize/2 : (anchor == frontRight || anchor == backRight ? -xSize : 0);
    }
    double minY() const {
        return anchor == center ? -ySize/2 : (anchor == backLeft || anchor == backRight ? -ySize : 0);
    }
};

struct GcodePreview {
    static constexpr int width = 224, height = 96;
    enum Pixel : unsigned char { background, frame, rapid, feed, origin, start, stock };
    unsigned char pixels[width * height] = {};
    double left, top, scale;

    explicit GcodePreview(const GcodeBounds &b, PreviewStock material = {}) {
        if (!material.valid()) material = {};
        const double x0 = material.minX(), x1 = x0 + material.xSize;
        const double y0 = material.minY(), y1 = y0 + material.ySize;
        const double minX = std::min(x0, b.minX), maxX = std::max(x1, b.maxX);
        const double minY = std::min(y0, b.minY), maxY = std::max(y1, b.maxY);
        scale = std::min((width - 10) / std::max(maxX - minX, 0.001),
                         (height - 10) / std::max(maxY - minY, 0.001));
        left = (minX + maxX) / 2 - (width - 1) / (2 * scale);
        top = (minY + maxY) / 2 + (height - 1) / (2 * scale);
        if (material.valid()) {
            line(x0, y0, x1, y0, stock);
            line(x1, y0, x1, y1, stock);
            line(x1, y1, x0, y1, stock);
            line(x0, y1, x0, y0, stock);
        }
        line(b.minX, b.minY, b.maxX, b.minY, frame);
        line(b.maxX, b.minY, b.maxX, b.maxY, frame);
        line(b.maxX, b.maxY, b.minX, b.maxY, frame);
        line(b.minX, b.maxY, b.minX, b.minY, frame);
    }

    void markReferences(const GcodeBounds &b) {
        const int x = column(0), y = row(0);
        for (int delta = -4; delta <= 4; ++delta) {
            set(x + delta, y, origin);
            set(x, y + delta, origin);
        }
        // Outline leaves the origin cross visible for jobs starting at XY0.
        const int sx = column(b.startX), sy = row(b.startY);
        for (int d = -3; d <= 3; ++d) {
            set(sx + d, sy - 3, start);
            set(sx + d, sy + 3, start);
            set(sx - 3, sy + d, start);
            set(sx + 3, sy + d, start);
        }
        // A nearby target outline can cross zero. Keep the origin exact.
        pixels[y * width + x] = origin;
    }

    static void add(void *context, double x, double y, double endX, double endY, bool isRapid) {
        static_cast<GcodePreview *>(context)->line(x, y, endX, endY, isRapid ? rapid : feed);
    }

private:
    int column(double x) const { return std::lround((x - left) * scale); }
    int row(double y) const { return std::lround((top - y) * scale); }

    void set(int x, int y, Pixel value) {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        auto &pixel = pixels[y * width + x];
        if (pixel == stock) pixel = background;
        pixel = std::max(pixel, static_cast<unsigned char>(value));
    }

    void line(double x0, double y0, double x1, double y1, Pixel value) {
        int x = column(x0), y = row(y0);
        const int endX = column(x1), endY = row(y1);
        const int dx = std::abs(endX - x), dy = -std::abs(endY - y);
        const int sx = x < endX ? 1 : -1, sy = y < endY ? 1 : -1;
        int error = dx + dy;
        for (;;) {
            set(x, y, value);
            if (x == endX && y == endY) break;
            const int twice = 2 * error;
            if (twice >= dy) { error += dy; x += sx; }
            if (twice <= dx) { error += dx; y += sy; }
        }
    }
};
