#include "network/gcode_preview.h"
#include "network/job_timing.h"
#include "network/frame_travel.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

static void testBoundsAndArcs() {
    assert(GcodeBoundsReader::hasRotaryWord("G01X16Y0a-30.5"));
    assert(GcodeBoundsReader::hasRotaryWord("G0 A (index) +90"));
    assert(GcodeBoundsReader::hasRotaryWord("A0"));
    assert(!GcodeBoundsReader::hasRotaryWord("(A123) G0X1 ; A90"));
    assert(!GcodeBoundsReader::hasRotaryWord("G1 X2 Y3"));
    GcodeBoundsReader reader;
    assert(reader.readLine("G21G90G17G55 (metric)"));
    assert(reader.readLine("G0X0Y0"));
    assert(reader.readLine("G2X10Y0I5J0"));
    assert(std::abs(reader.bounds.maxY-5)<1e-8);
    assert(reader.readLine("G3X0Y0R5"));
    assert(std::abs(reader.bounds.maxY-5)<1e-8);
    assert(reader.readLine("G91 G1 X-2 Y-1"));
    assert(reader.bounds.minX==-2 && reader.bounds.minY==-1 && reader.bounds.workSystem==55);
    assert(!reader.readLine("G92X0"));
    GcodeBoundsReader full;
    assert(full.readLine("G20 G90 G0 X1 Y0"));
    assert(full.readLine("G2 I-1 J0"));
    assert(std::abs(full.bounds.minX+25.4)<1e-8 && std::abs(full.bounds.maxY-25.4)<1e-8);
    assert(!full.readLine("G53G0X0Y0"));
}

static void testShortClockwiseArcPreview() {
    // Synthetic 1-degree arc. Its circle's bottom (171.306, -20.700)
    // is far outside the swept segment and must not enlarge either box.
    const char *moves[] = {"G21 G90 G17 G54", "G0 X8.972 Y41.473", "G1 X41.5 Y20",
                           "G1 X21.306 Y29.300", "G2 X17.838364 Y31.948322 I150 J200"};
    GcodeBoundsReader scan;
    for (auto move : moves) assert(scan.readLine(move));
    const auto &b = scan.bounds;
    assert(b.minX == 8.972 && b.maxX == 41.5 && b.minY == 20 && b.maxY == 41.473);
    GcodePreview plot(b);
    GcodeBounds expected;
    expected.minX = 8.972; expected.maxX = 41.5;
    expected.minY = 20; expected.maxY = 41.473;
    GcodePreview reference(expected);
    assert(plot.scale == reference.scale && plot.left == reference.left && plot.top == reference.top);
    assert(std::equal(plot.pixels, plot.pixels + sizeof(plot.pixels), reference.pixels));
    GcodeBoundsReader render;
    render.segment = GcodePreview::add;
    render.segmentContext = &plot;
    for (auto move : moves) assert(render.readLine(move));
    assert(render.bounds.maxX == b.maxX && render.bounds.minY == b.minY);
    puts("PASS: short clockwise arc leaves Draw Frame and preview box at the path limits");
}

static void testCardinalCrossings() {
    // Radius 5, endpoints on either side of each axis. Reverse each arc too.
    for (int turn = 0; turn < 4; ++turn) {
        for (int direction : {-1, 1}) {
            int x = 4, y = -3 * direction, u = 4, v = 3 * direction;
            for (int i = 0; i < turn; ++i) {
                std::swap(x, y); x = -x;
                std::swap(u, v); u = -u;
            }
            char line[64];
            GcodeBoundsReader r;
            snprintf(line, sizeof(line), "G21 G90 G17 G0 X%d Y%d", x, y);
            assert(r.readLine(line));
            snprintf(line, sizeof(line), "G%d X%d Y%d I%d J%d", direction > 0 ? 3 : 2, u, v, -x, -y);
            assert(r.readLine(line));
            assert(r.bounds.minX == (turn == 2 ? -5 : std::min(x, u)));
            assert(r.bounds.maxX == (turn == 0 ? 5 : std::max(x, u)));
            assert(r.bounds.minY == (turn == 3 ? -5 : std::min(y, v)));
            assert(r.bounds.maxY == (turn == 1 ? 5 : std::max(y, v)));
        }
    }
    puts("PASS: clockwise and counterclockwise arcs retain all four true extrema");
}

static void testFeedEstimate() {
    GcodeBoundsReader r;
    assert(r.readLine("G21 G90 G17 G55"));
    assert(r.readLine("G0 Z5"));
    assert(r.readLine("G0 X0 Y0"));
    assert(r.readLine("G1 Z0 F60"));
    assert(r.readLine("G1 X10 F120"));
    assert(r.readLine("G2 X0 Y0 I-5 J0"));
    assert(std::abs(r.bounds.minY + 5) < 0.0001);
    assert(r.bounds.workSystem == 55 && r.bounds.hasFeedTime);
    assert(std::abs(r.bounds.feedSeconds - (10 + 5 * 3.141592653589793 / 2)) < 0.0001);
    assert(!r.readLine("G92 X0"));
}

static void testFrameTravel() {
    constexpr FrameTravel travel{0, 400, 0, 400};
    GcodeBounds b;
    b.hasPosition = true;
    b.minX = -10; b.maxX = 20; b.minY = -20; b.maxY = 25;
    assert(travel.containsFrame(b, 20, 30, 100, 100));
    assert(!travel.containsFrame(b, 5, 30, 100, 100));
    assert(!travel.containsFrame(b, 20, 380, 100, 100));
    assert(!travel.containsFrame(b, 20, 30, -1, 100));
    auto offsetRectangle = b;
    offsetRectangle.minX = 10;
    assert(!travel.containsFrame(offsetRectangle, -5, 30, 100, 100));
    assert(!travel.containsFrame(b, std::numeric_limits<double>::quiet_NaN(), 30, 100, 100));
    b.minX = 0; b.maxX = 0.0002;
    assert(!travel.containsFrame(b, 20, 30, 100, 100));
    puts("PASS: translated XY bounds, out-of-travel approach, invalid offsets, and rounded degeneracy");
}

static void testPreview() {
    const char *moves[] = {"G21 G90 G55", "G0 Z5", "G0 X2 Y2", "G0 X5 Y5",
                           "G1 Z-1 F100", "G1 X15 Y5", "G3 X5 Y5 I-5 J0"};
    GcodeBoundsReader first;
    for (const char *move : moves) assert(first.readLine(move));
    assert(first.bounds.hasZ && first.bounds.minZ == -1 && first.bounds.maxZ == 5);
    GcodePreview image(first.bounds);
    GcodeBoundsReader second;
    second.segment = GcodePreview::add;
    second.segmentContext = &image;
    for (const char *move : moves) assert(second.readLine(move));
    constexpr char block[] = "G1 X10 Y3 (production-size preview regression)";
    for (size_t bytes = 0; bytes < 403822; bytes += sizeof(block))
        assert(second.readLine(block));
    assert(first.bounds.startX == 2 && first.bounds.startY == 2);
    image.markReferences(first.bounds);
    for (auto pixel : {GcodePreview::frame, GcodePreview::rapid, GcodePreview::feed, GcodePreview::origin, GcodePreview::start})
        assert(std::find(image.pixels, image.pixels + sizeof(image.pixels), pixel) !=
               image.pixels + sizeof(image.pixels));
    assert(second.bounds.minX == first.bounds.minX && second.bounds.maxX == first.bounds.maxX &&
           second.bounds.minY == first.bounds.minY && second.bounds.maxY == first.bounds.maxY);
    puts("PASS: fixed-size toolpath preview and unchanged frame bounds");
    GcodeBoundsReader zero;
    assert(zero.readLine("G20 G90 G0 X0 Y0") && zero.readLine("G1 X1 Y1"));
    GcodePreview coincident(zero.bounds);
    coincident.markReferences(zero.bounds);
    const int center = std::lround(coincident.top * coincident.scale) * GcodePreview::width +
                       std::lround(-coincident.left * coincident.scale);
    assert(coincident.pixels[center] == GcodePreview::origin);
    assert(coincident.pixels[center + 3] == GcodePreview::start);

    // Recorded G54 Spade pocket. The first destination is inside the
    // pocket, while work zero lies below and to the left of its bounds.
    GcodeBounds spade;
    spade.minX = 8.972; spade.maxX = 41.828;
    spade.minY = 7.985; spade.maxY = 41.473;
    spade.startX = 23.995; spade.startY = 26.470;
    GcodePreview cube(spade);
    cube.markReferences(spade);
    auto pixel = [&](double x, double y) {
        return cube.pixels[std::lround((cube.top-y)*cube.scale)*GcodePreview::width +
                           std::lround((x-cube.left)*cube.scale)];
    };
    assert(pixel(0,0) == GcodePreview::origin);
    assert(pixel(spade.startX,spade.startY) != GcodePreview::origin);
    assert(pixel(spade.startX + 3/cube.scale,spade.startY) == GcodePreview::start);
    puts("PASS: Spade work zero and first programmed XY target are distinct");
}

static void testStockOutline() {
    GcodeBounds b;
    b.minX = 8.972; b.maxX = 41.828;
    b.minY = 7.985; b.maxY = 41.473;
    b.startX = 23.995; b.startY = 26.47;
    b.hasPosition = true;
    GcodePreview original(b);
    assert(std::find(original.pixels, original.pixels + sizeof(original.pixels),
                     GcodePreview::stock) == original.pixels + sizeof(original.pixels));
    const double left[] = {0, -50.8, -25.4, 0, -50.8};
    const double bottom[] = {0, 0, -25.4, -50.8, -50.8};
    for (int anchor = 0; anchor < 5; ++anchor) {
        PreviewStock stock{50.8, 50.8, anchor};
        assert(stock.minX() == left[anchor] && stock.minY() == bottom[anchor]);
        GcodePreview p(b, stock);
        auto pixel = [&](double x, double y) {
            const int col = std::lround((x-p.left)*p.scale);
            const int row = std::lround((p.top-y)*p.scale);
            assert(col >= 0 && col < p.width && row >= 0 && row < p.height);
            return p.pixels[row*p.width+col];
        };
        assert(pixel(left[anchor], bottom[anchor]) == p.stock);
        assert(pixel(left[anchor]+50.8, bottom[anchor]+50.8) == p.stock);
        assert(pixel(b.maxX,b.maxY) == p.frame);
        p.markReferences(b);
        assert(pixel(0,0) == p.origin);
        assert(pixel(b.startX+3/p.scale,b.startY) == p.start);
    }
    GcodePreview small(b, {20, 15, PreviewStock::frontLeft});
    assert(small.scale == original.scale);
    GcodePreview::add(&small, 20, 0, 20, 15, false);
    assert(small.pixels[std::lround((small.top-10)*small.scale)*small.width+
                        std::lround((20-small.left)*small.scale)] == small.feed);
    assert(b.minX == 8.972 && b.maxX == 41.828 && b.minY == 7.985 && b.maxY == 41.473);
    for (auto text : {"", "0", "-1", "1.2.3", "nan", "inf", "10001"}) {
        PreviewStock bad{PreviewStock::dimension(text), 50.8, 0};
        assert(!bad.valid());
    }
    puts("PASS: optional stock, five work origins, outlying paths, marker priority and invalid sizes");
}

int main() {
    GcodeBoundsReader timed;
    assert(timed.readLine("G21 G90 G0 X0 Y0 Z5"));
    assert(timed.readLine("G0 X100"));
    assert(timed.readLine("G4 P5"));
    assert(timed.readLine("G1 Z-5 F60"));
    assert(timed.bounds.estimatedSeconds > 18 && timed.bounds.estimatedSeconds < 19);
    assert(timed.bounds.feedSeconds == 10);
    JobTiming clock;
    assert(clock.fraction(.5f) < 0 && !clock.remaining(-1));
    clock.sample(.5, 20);
    clock.sample(1, 100);
    assert(clock.fraction(.5f) == .2f);
    clock.prior = 120000;
    assert(clock.remaining(0) == 120);
    clock.tick(10000, true);
    clock.tick(40000, false);
    clock.tick(120000, false);
    assert(clock.active == 90000 && clock.paused == 30000);
    assert(clock.remaining(.5) == 90 && clock.remaining(1) == 0);
    puts("PASS: rapid, dwell, plunge, time weighting, repeat pace and holds");
    testStockOutline();
    testShortClockwiseArcPreview();
    testCardinalCrossings();
    testPreview();
    testBoundsAndArcs();
    testFeedEstimate();
    testFrameTravel();
    puts("PASS: G-code bounds, arcs, feed estimate and frame travel");
}
