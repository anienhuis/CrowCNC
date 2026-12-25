#pragma once

#include <stdint.h>
#include <string.h>

// GRBL receive credit is returned only by an ordered ok. Transport and storage stay with
// the caller so the sender can be exercised with a scripted controller.
class GrblJob {
public:
    enum class State { idle, sending, held, draining, complete, cancelled, failed };
    enum class Read { line, end, error };

    struct IO {
        virtual ~IO() = default;
        virtual Read readLine(char *line, unsigned capacity, uint32_t &filePosition) = 0;
        virtual const char *readError() const { return "Could not read G-code line"; }
        virtual bool write(const char *data) = 0;
        virtual void faultHold() {}
        virtual void close() = 0;
    };

    explicit GrblJob(IO &io) : io(io) {}

    // Leave headroom in the usual 127-byte GRBL receive window. Longer
    // compatible lines still travel alone, as in send/response mode.
    static constexpr unsigned window = 96;
    static constexpr unsigned slots = 8;
    struct Metrics {
        uint32_t sent = 0, acknowledged = 0, peakBytes = 0, peakLines = 0;
        uint32_t maxAckMs = 0, maxTickGapMs = 0, idleReports = 0, runReports = 0;
        uint32_t idleTransitions = 0, emptyTransitions = 0;
        uint32_t errorLine = 0;
    };
    const Metrics &metrics() const { return stats; }
    unsigned outstandingBytes() const { return used; }
    unsigned outstandingLines() const { return count; }
    bool buffered() const { return pipeline; }
    static constexpr uint32_t defaultDrainTimeout = 120000;

    bool start(uint32_t size, uint32_t completionTimeout = defaultDrainTimeout, bool bufferedMotion = false) {
        if (active() || !size) return false;
        state = State::sending;
        total = size;
        accepted = pendingPosition = 0;
        head = count = used = stagedBytes = 0;
        eof = exclusive = sawRun = haveTick = false;
        pipeline = bufferedMotion;
        stats = {};
        drainTimeout = completionTimeout;
        failure = nullptr;
        return true;
    }

    bool active() const {
        return state == State::sending || state == State::held || state == State::draining;
    }

    State status() const { return state; }
    enum class Controls { none, pauseStop, resumeStop };
    Controls controls() const {
        if (state == State::held) return Controls::resumeStop;
        return active() ? Controls::pauseStop : Controls::none;
    }
    uint32_t bytesAccepted() const { return accepted; }
    uint32_t size() const { return total; }
    const char *error() const { return failure; }

    void tick(uint32_t now) {
        if (!active()) return;
        if (state == State::held) return;
        if (haveTick && now - lastTick > stats.maxTickGapMs) stats.maxTickGapMs = now - lastTick;
        lastTick = now;
        haveTick = true;
        if (state == State::draining) {
            if (expired(now)) fail("Controller did not become idle");
            else if (static_cast<int32_t>(now - nextStatus) >= 0) requestStatus(now);
            return;
        }
        if (count && expired(now)) {
            fail("Missing Grbl acknowledgment");
            return;
        }
        while (!exclusive && count < slots && !eof) {
            if (!stagedBytes) {
                const auto read = io.readLine(staged, sizeof(staged) - 1, pendingPosition);
                if (read == Read::error) {
                    stats.errorLine = stats.sent + 1;
                    fail(io.readError());
                    return;
                }
                if (read == Read::end) {
                    eof = true;
                    break;
                }
                stagedMotion = pipeline && simpleMotion(staged);
                stagedBytes = strlen(staged) + 1;
                staged[stagedBytes - 1] = '\n';
                staged[stagedBytes] = '\0';
            }
            if (count && (!stagedMotion || used + stagedBytes > window)) return;
            if (!io.write(staged)) {
                stats.errorLine = stats.sent + 1;
                fail("Could not send G-code line");
                return;
            }
            queue[(head + count) % slots] = {pendingPosition, now, stagedBytes};
            if (!count) deadline = now + replyTimeout;
            ++count;
            ++stats.sent;
            used += stagedBytes;
            if (used > stats.peakBytes) stats.peakBytes = used;
            if (count > stats.peakLines) stats.peakLines = count;
            exclusive = !stagedMotion;
            stagedBytes = 0;
            if (used >= window) return;
        }
        if (eof && !count) {
            accepted = total;
            state = State::draining;
            deadline = now + drainTimeout;
            requestStatus(now);
        }
    }

    void receive(const char *line) { receive(line, lastTick); }
    void receive(const char *line, uint32_t now) {
        if (!active()) return;
        if (strncmp(line, "error:", 6) == 0 || strncmp(line, "ALARM:", 6) == 0 ||
            strncmp(line, "<Alarm", 6) == 0 || strncmp(line, "Grbl ", 5) == 0) {
            if (count && strncmp(line, "error:", 6) == 0) stats.errorLine = stats.acknowledged + 1;
            fail("Grbl reported an error, alarm or reset", strncmp(line, "Grbl ", 5) != 0);
        } else if (strncmp(line, "<Door", 5) == 0) {
            fail("GRBL safety door opened");
        } else if (strncmp(line, "<Hold", 5) == 0 &&
                   state != State::held) {
            heldState = state;
            state = State::held;
        } else if (count && strcmp(line, "ok") == 0) {
            const auto &front = queue[head];
            accepted = front.position;
            used -= front.bytes;
            if (state != State::held && now - front.sentAt > stats.maxAckMs)
                stats.maxAckMs = now - front.sentAt;
            head = (head + 1) % slots;
            --count;
            ++stats.acknowledged;
            exclusive = false;
            if (count) deadline = now + replyTimeout;
        } else if (state == State::sending && strncmp(line, "<Run", 4) == 0) {
            ++stats.runReports;
            sawRun = true;
        } else if (state == State::sending && strncmp(line, "<Idle", 5) == 0) {
            ++stats.idleReports;
            if (sawRun) {
                ++stats.idleTransitions;
                if (!count) ++stats.emptyTransitions;
                sawRun = false;
            }
        } else if (state == State::draining &&
                   (strncmp(line, "<Idle|", 6) == 0 || strcmp(line, "<Idle>") == 0)) {
            state = State::complete;
            io.close();
        }
    }

    bool hold() {
        if (state != State::sending && state != State::draining) return false;
        if (!io.write("!")) {
            fail("Could not send feed hold");
            return false;
        }
        heldState = state;
        state = State::held;
        return true;
    }

    bool resume(uint32_t now) {
        if (state != State::held) return false;
        if (!io.write("~")) {
            fail("Could not send cycle start");
            return false;
        }
        state = heldState;
        haveTick = sawRun = false;
        for (unsigned i = 0; i < count; ++i) queue[(head+i) % slots].sentAt = now;
        deadline = now + (state == State::draining ? drainTimeout : replyTimeout);
        if (state == State::draining) return requestStatus(now);
        return true;
    }

    bool cancel() {
        if (!active()) return false;
        if (!io.write("!")) {
            fail("Could not send feed hold");
            return false;
        }
        // Discard queued motion before SD close/history writes can delay reset.
        if (!io.write("\x18")) {
            fail("Could not send Grbl reset");
            return false;
        }
        state = State::cancelled;
        io.close();
        return true;
    }

    void connectionLost() {
        if (active()) fail("Grbl connection lost");
    }

private:
    static constexpr uint32_t replyTimeout = 120000;
    IO &io;
    State state = State::idle;
    State heldState = State::idle;
    struct Entry { uint32_t position, sentAt; unsigned bytes; };
    Entry queue[slots] = {};
    Metrics stats;
    char staged[128] = {};
    unsigned head = 0, count = 0, used = 0, stagedBytes = 0;
    bool pipeline = false, stagedMotion = false, exclusive = false, eof = false;
    bool sawRun = false, haveTick = false;
    uint32_t lastTick = 0;

    bool expired(uint32_t now) const { return static_cast<int32_t>(now - deadline) >= 0; }

    // Deliberately narrow whitelist. Settings, offsets, dwell, program
    // boundaries, mixed blocks and unrecognized syntax run one at a time.
    static bool simpleMotion(const char *p) {
        if (*p++ != 'G' || *p < '0' || *p > '3') return false;
        ++p;
        bool axis = false;
        unsigned seen = 0;
        while (*p) {
            if (*p == ' ' || *p == '\t') { ++p; continue; }
            if (!strchr("XYZIJKRF", *p)) return false;
            const unsigned bit = 1u << (*p - 'A');
            if (seen & bit) return false;
            seen |= bit;
            if (strchr("XYZ", *p)) axis = true;
            ++p;
            if (*p == '-' || *p == '+') ++p;
            bool digit = false, dot = false;
            while ((*p >= '0' && *p <= '9') || (*p == '.' && !dot)) {
                if (*p == '.') dot = true;
                else digit = true;
                ++p;
            }
            if (!digit) return false;
        }
        return axis;
    }
    uint32_t total = 0;
    uint32_t accepted = 0;
    uint32_t pendingPosition = 0;
    uint32_t deadline = 0;
    uint32_t drainTimeout = defaultDrainTimeout;
    uint32_t nextStatus = 0;
    const char *failure = nullptr;

    bool requestStatus(uint32_t now) {
        nextStatus = now + 250;
        if (io.write("?")) return true;
        fail("Could not request Grbl status");
        return false;
    }

    void fail(const char *reason, bool holdFirst = true) {
        state = State::failed;
        failure = reason;
        // Signal before closing SD or recording history; already forwarded
        // bytes cannot be recalled by the host.
        if (holdFirst) io.faultHold();
        io.close();
    }
};
