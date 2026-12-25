#pragma once

#include <SD.h>
#include "job_timing.h"

namespace JobHistory {
inline constexpr char directory[] = "/.crowpanel-runs";
inline constexpr char completed = 'G';
inline constexpr char interrupted = 'Y';
inline unsigned revision = 0;
inline String lastRecord;
inline char lastOutcome = 0;
inline String previewKey, activeKey;
inline JobTiming plan, run;
inline bool saved = true;

inline String recordPath(const char *path, size_t size, time_t modified) {
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&hash](uint8_t byte) { hash = (hash ^ byte) * 1099511628211ULL; };
    for (; *path; ++path) mix(*path >= 'A' && *path <= 'Z' ? *path + ('a' - 'A') : *path);
    for (unsigned shift = 0; shift < 64; shift += 8) {
        mix(static_cast<uint64_t>(size) >> shift);
        mix(static_cast<uint64_t>(modified) >> shift);
    }
    char key[17];
    snprintf(key, sizeof(key), "%016llx", static_cast<unsigned long long>(hash));
    return String(directory) + "/" + key;
}

inline int read(const char *path, size_t size, time_t modified) {
    const String record = recordPath(path, size, modified);
    if (lastRecord == record) return lastOutcome;
    File history = SD.open(record, FILE_READ);
    return history ? history.read() : -1;
}

// Keep the legacy result byte and append the last uninterrupted active duration.
inline uint32_t duration(const String &path) {
    File f = SD.open(path, FILE_READ);
    uint32_t ms = 0;
    if (f && f.size() == 5 && f.seek(1)) f.read(reinterpret_cast<uint8_t *>(&ms), sizeof(ms));
    return ms;
}

inline bool write(const String &path, char outcome, uint32_t ms) {
    if (!SD.exists(directory) && !SD.mkdir(directory)) return false;
    File history = SD.open(path, FILE_WRITE);
    if (!history) return false;
    const bool written = history.write(static_cast<uint8_t>(outcome)) == 1;
    const bool timed = history.write(reinterpret_cast<const uint8_t *>(&ms), sizeof(ms)) == sizeof(ms);
    history.close();
    File check = SD.open(path, FILE_READ);
    return written && timed && check && check.read() == outcome;
}

inline void finish(const String &path, char outcome) {
    // Retry interrupted attempts after the job file closes, too. Surface a
    // failed SD write without losing the latest result on the running panel.
    saved = write(path, outcome, outcome == completed ? run.active : run.prior);
    lastRecord = path;
    lastOutcome = outcome;
    ++revision;
}

inline void forget(const String &record) {
    if (previewKey == record) previewKey = "";
    if (lastRecord == record) {
        lastRecord = "";
        lastOutcome = 0;
        saved = true;
    }
    if (SD.exists(record)) SD.remove(record);
}
}
