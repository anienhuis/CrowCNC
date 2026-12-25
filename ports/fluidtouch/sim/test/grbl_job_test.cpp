#include "network/grbl_job.h"
#include "network/grbl_reconnect.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

struct FakeController : GrblJob::IO {
    std::vector<std::string> commands;
    unsigned index = 0;
    bool closed = false;
    bool badRead = false;
    bool badWrite = false;

    GrblJob::Read readLine(char *line, unsigned capacity, uint32_t &position) override {
        if (badRead) return GrblJob::Read::error;
        constexpr const char *lines[] = {"G90", "G1 X1", "M2"};
        constexpr uint32_t positions[] = {4, 10, 13};
        if (index == 3) return GrblJob::Read::end;
        assert(strlen(lines[index]) < capacity);
        strcpy(line, lines[index]);
        position = positions[index++];
        return GrblJob::Read::line;
    }
    bool write(const char *data) override {
        if (badWrite) return false;
        commands.emplace_back(data);
        return true;
    }
    void close() override { closed = true; }
};

static void testReconnect() {
    GrblReconnect gate;
    const char *idle = "<Idle|MPos:108.778,227.178,-10.613,0.000|FS:0,0|Ov:100,100,100>";
    assert(gate.normal() && !gate.accept(idle, 1));
    gate.begin(10);
    assert(gate.accept(idle, 11) && !gate.accept(idle, 12));
    for (const auto *bad : {"<Run|MPos:1,2,3|FS:0,0>", "<Alarm|MPos:1,2,3|FS:0,0>",
                            "<Hold:0|MPos:1,2,3|FS:0,0>", "<Idle|FS:0,0>",
                            "<Idle|MPos:1,2,3|FS:0,18000>", "<Idle|MPos:1,2,3|FS:0,0|Pn:P>",
                            "<Idle|MPos:1,2,3|FS:0,0|A:S>", "<Idle|MPos:1,2,nan|FS:0,0>"}) {
        gate.begin(10);
        assert(!gate.accept(bad, 11) && !gate.accept(idle, 12));
    }
    gate.begin(100);
    gate.cancel();
    assert(!gate.accept(idle, 101));
    gate.begin(10);
    assert(!gate.accept(idle, 4010));
    gate.begin(UINT32_MAX - 10);
    assert(gate.accept("<Idle|MPos:1,2,3|FS:0,0>", 50));
    puts("PASS: web reconnect requires a single fresh stationary Idle response");
}

int main() {
    testReconnect();
    using State = GrblJob::State;
    FakeController success;
    GrblJob job(success);
    assert(job.start(13));
    job.tick(1);
    assert(success.commands.back() == "G90\n");
    job.receive("<Run|MPos:0,0,0>");
    job.tick(2);
    assert(success.commands.size() == 1);
    assert(job.bytesAccepted() == 0);
    assert(job.hold());
    job.receive("ok");
    assert(job.bytesAccepted() == 4);
    job.tick(500000);
    assert(job.status() == State::held && success.commands.size() == 2);
    assert(job.resume(500001));
    job.tick(500002);
    assert(success.commands.back() == "G1 X1\n");
    job.receive("ok");
    job.tick(500003);
    assert(success.commands.back() == "M2\n");
    job.receive("ok");
    job.tick(500004);
    assert(job.status() == State::draining);
    assert(success.commands.back() == "?");
    job.receive("<Run|MPos:1,0,0>");
    job.tick(500254);
    assert(success.commands.back() == "?" && job.status() == State::draining);
    job.receive("<Idle|MPos:1,0,0>");
    assert(job.status() == State::complete && success.closed && job.bytesAccepted() == 13);
    puts("PASS: one line in flight, hold/resume, byte progress, wait for Idle");

    for (bool completes : {true, false}) {
        FakeController frame;
        GrblJob framedJob(frame);
        assert(framedJob.start(13, 270000));
        for (uint32_t now = 1; now <= 3; ++now) {
            framedJob.tick(now);
            framedJob.receive("ok");
        }
        framedJob.tick(10);
        framedJob.receive("<Run|MPos:1,0,0>");
        framedJob.tick(120011);
        assert(framedJob.status() == State::draining);
        if (completes) framedJob.receive("<Idle|MPos:1,0,0>");
        else framedJob.tick(270011);
        assert(framedJob.status() == (completes ? State::complete : State::failed));
        assert(frame.closed);
    }
    puts("PASS: a long frame waits for Idle and fails if its extended deadline expires");

    for (const char *fault : {"error:20", "ALARM:1", "<Alarm|MPos:0,0,0>", "Grbl 1.1h"}) {
        FakeController peer;
        GrblJob failure(peer);
        assert(failure.start(13));
        failure.tick(1);
        failure.receive(fault);
        failure.tick(2);
        assert(failure.status() == State::failed && peer.closed && peer.commands.size() == 1);
    }
    puts("PASS: errors, alarms, and resets stop streaming");

    for (int fault = 0; fault < 5; ++fault) {
        FakeController peer;
        GrblJob failure(peer);
        peer.badRead = fault == 0;
        peer.badWrite = fault == 1;
        assert(failure.start(13));
        failure.tick(UINT32_MAX - 3);
        if (fault == 2) failure.tick(120000); // Deadline survives millis() wraparound.
        if (fault == 3) failure.connectionLost();
        if (fault == 4) assert(failure.cancel() && peer.commands.back() == "\x18");
        assert(failure.status() == (fault == 4 ? State::cancelled : State::failed));
        assert(peer.closed);
    }
    puts("PASS: storage error, write error, missing acknowledgment, disconnect, cancel");
}
