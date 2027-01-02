#include "network/gcode_bounds.h"
#include <Arduino.h>
#include <FS.h>
#include "network/job_history.h"
#include <algorithm>

bool readGcodeBounds(File &file, GcodeBoundsReader &reader, unsigned &lineNumber,
                     void (*serviceController)()) {
    char line[256];
    uint8_t block[512];
    size_t used = 0;
    size_t remaining = file.size();
    const size_t total = remaining;
    const bool planning = !reader.segment;
    if (planning) {
        JobHistory::previewKey = "";
        JobHistory::plan = {};
    }
    bool planar = true;
    auto consume = [&]() {
        line[used] = 0;
        if (GcodeBoundsReader::hasRotaryWord(line)) {
            reader.rotary = true;
            return false;
        }
        if (planar && !reader.readLine(line)) planar = false;
        return true;
    };
    while (remaining) {
        serviceController();
        const size_t count = file.read(block, std::min(remaining, sizeof(block)));
        if (!count) return false;
        remaining -= count;
        for (size_t i = 0; i < count; ++i) {
            if (block[i] == '\n') {
                if (!consume()) return false;
                if (planning && planar) JobHistory::plan.sample(double(total - remaining - count + i + 1) / total,
                                                       reader.bounds.estimatedSeconds);
                used = 0;
                if (planar) ++lineNumber;
            } else {
                if (!block[i] || used == sizeof(line) - 1) return false;
                line[used++] = static_cast<char>(block[i]);
            }
        }
        yield();
    }
    serviceController();
    line[used] = '\0';
    if ((used && !consume()) || !planar || !reader.bounds.hasPosition) return false;
    if (planning) {
        JobHistory::plan.sample(1, reader.bounds.estimatedSeconds);
        JobHistory::previewKey = JobHistory::recordPath(file.path(), total, file.getLastWrite());
    }
    return true;
}
