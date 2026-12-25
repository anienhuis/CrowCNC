// Offline GRBL serial/queue simulator. No serial port or network access.
#include "network/grbl_job.h"
#include <cassert>
#include <cstdio>
#include <deque>
#include <fstream>
#include <string>
#include <vector>

using State = GrblJob::State;
using Buttons = GrblJob::Controls;

struct Simulator : GrblJob::IO {
    std::vector<std::string> program, wire;
    std::deque<unsigned> rx;
    uint32_t offset = 0;
    unsigned cursor = 0, occupied = 0, faults = 0, closes = 0;
    int badRead = -1, badWrite = -1;
    bool failRealtime = false, failReset = false;
    GrblJob job{*this};

    uint32_t size() const {
        uint32_t n = 0;
        for (auto &s : program) n += s.size() + 1;
        return n;
    }
    GrblJob::Read readLine(char *line, unsigned cap, uint32_t &position) override {
        if (int(cursor) == badRead) return GrblJob::Read::error;
        if (cursor == program.size()) return GrblJob::Read::end;
        const auto &s = program[cursor++];
        assert(s.size() < cap);
        strcpy(line, s.c_str());
        position = offset += s.size() + 1;
        return GrblJob::Read::line;
    }
    bool write(const char *data) override {
        const std::string line(data);
        if (line == "?" || line == "~" || line == "!" || line == "\x18") {
            if (line == "\x18") {
                assert(!closes && wire.back()=="!");
                if (failReset) return false;
            }
            if (failRealtime) return false;
        } else {
            if (int(job.metrics().sent) == badWrite) return false;
            assert(line == program.at(job.metrics().sent) + "\n");
            assert(line.size() + occupied <= 127);
            if (!rx.empty()) assert(line.size() + occupied <= GrblJob::window);
            assert(job.status() == State::sending);
            rx.push_back(line.size());
            occupied += line.size();
        }
        wire.push_back(line);
        return true;
    }
    void faultHold() override { assert(!closes); ++faults; wire.emplace_back("!"); }
    void close() override { ++closes; }
    void tick(uint32_t now) {
        job.tick(now);
        assert(occupied == job.outstandingBytes() && rx.size() == job.outstandingLines());
    }
    void ok(uint32_t now) {
        assert(!rx.empty());
        occupied -= rx.front();
        rx.pop_front();
        job.receive("ok", now);
        assert(occupied == job.outstandingBytes());
    }
    void start(bool buffered=true) {
        assert(job.start(size(), GrblJob::defaultDrainTimeout, buffered));
        tick(0);
    }
};

static void controlTest() {
    Simulator s;
    s.program = {"G1 X1", "G1 X2", "G1 X3", "M2"};
    s.start();
    assert(s.rx.size()==3 && !s.job.bytesAccepted());
    for (auto reply : {"<Run|FS:100,0>", "<Idle|FS:0,0>", "[MSG:ok]", "ok extra"}) {
        s.job.receive(reply, 1);
        assert(s.job.controls()==Buttons::pauseStop && !s.job.bytesAccepted());
    }
    assert(s.job.metrics().idleTransitions==1);
    assert(s.job.hold() && s.wire.back()=="!");
    s.ok(2);
    assert(s.job.bytesAccepted()==6);
    s.job.receive("<Hold:0|FS:0,0>", 3);
    s.job.receive("<Idle|FS:0,0>", 4);
    s.tick(500000);
    assert(s.job.controls()==Buttons::resumeStop && s.wire.size()==4);
    assert(s.job.resume(500001) && s.wire.back()=="~");
    s.ok(500002);
    s.tick(500003);
    assert(s.rx.size()==1 && s.job.bytesAccepted()==12);
    s.ok(500004);
    s.tick(500005);
    assert(s.wire.back()=="M2\n");
    s.ok(500006);
    s.tick(500007);
    assert(s.job.status()==State::draining && s.job.controls()==Buttons::pauseStop);
    assert(s.job.hold() && s.job.resume(500008));
    assert(s.wire.back()=="?");
    s.job.receive("<Idle|FS:0,0>", 500009);
    assert(s.job.controls()==Buttons::none && s.job.status()==State::complete && s.closes==1);
    assert(s.job.metrics().maxAckMs==3 && s.job.metrics().acknowledged==4);
    puts("PASS: Run/Idle controls, FIFO credit, partial ACK during hold, resume, drain, final Idle");
}

static void boundaries() {
    for (const char *barrier : {"G10 L2 P1 X0", "G28.1", "$100=80", "G1 X2 M3", "G4 P1", "M2", "(note)", "", "G90", "G01 X5"}) {
        Simulator s;
        s.program={"G0 X1", "G1 X4", barrier, "G2 X0 Y0 I2 J3", "G3 X1 Y2 I1 J2"};
        s.start();
        assert(s.rx.size()==2);
        s.ok(1); s.tick(2); assert(s.rx.size()==1);
        s.ok(3); s.tick(4); assert(s.rx.size()==1 && s.wire.back()==std::string(barrier)+"\n");
        s.ok(5); s.tick(6); assert(s.rx.size()==2);
    }
    Simulator s;
    s.program={"G1 X"+std::string(43,'1'),"G1 X"+std::string(43,'2'),"G1 X0",std::string(126,' '),"G1 X1"};
    s.start();
    assert(s.occupied==96 && s.rx.size()==2);
    s.ok(1); s.tick(2); assert(s.rx.size()==2);
    s.ok(3); s.ok(4); s.tick(5);
    assert(s.occupied==127 && s.rx.size()==1);
    s.ok(6); s.tick(7); assert(s.wire.back()=="G1 X1\n");
    puts("PASS: byte limit including LF, maximum single line, EEPROM and non-motion barriers");
}

static void faults() {
    for (int i=0;i<14;++i) {
        Simulator s;
        s.program.assign(30,"G1 X0");
        s.start();
        assert(s.rx.size()==GrblJob::slots);
        s.ok(1);
        switch(i) {
            case 0: s.job.receive("error:20"); assert(s.job.metrics().errorLine==2); break;
            case 1: s.job.receive("ALARM:1"); break;
            case 2: s.job.receive("Grbl 1.1h"); break;
            case 3: s.job.connectionLost(); break;
            case 4: s.tick(120001); break;
            case 5: s.badRead=8; s.tick(2); break;
            case 6: s.badWrite=8; s.tick(2); break;
            case 7: assert(s.job.cancel()); break;
            case 8: assert(s.job.hold() && s.job.cancel()); break;
            case 9: s.job.receive("<Alarm|FS:0,0>"); break;
            case 10: s.job.receive("<Door:1|FS:0,0>"); break;
            case 11: s.failRealtime=true; assert(!s.job.hold()); break;
            case 12: assert(s.job.hold()); s.failRealtime=true; assert(!s.job.resume(10)); break;
            case 13: s.failReset=true; assert(!s.job.cancel()); break;
        }
        const auto written=s.wire.size();
        for (int n=0;n<10;n++) { s.job.receive("ok"); s.tick(130000+n); }
        assert(!s.job.resume(140000) && s.closes==1 && s.wire.size()==written && s.job.bytesAccepted()==6);
        if (i==7 || i==8) assert(s.job.status()==State::cancelled && s.wire.back()=="\x18");
        else assert(s.job.status()==State::failed && s.faults==(i==2?0u:1u));
    }
    puts("PASS: hold/reset before close and 12 faults with queued moves, late OKs ignored, no restart");
}

// Discrete-time model: 115200 baud (10 bits/byte), 16 planner slots,
// fixed 20 ms per block. Stress the transport, without modeling a machine ETA.
static uint32_t replay(bool buffered, const std::vector<std::string> &program, unsigned period=50) {
    Simulator s;
    s.program=program;
    s.start(buffered);
    uint32_t plannerEnd=0, serialCredit=0, executed=0;
    const auto total=s.size();
    for (uint32_t now=1;now<10000000;now++) {
        if (!s.rx.empty()) serialCredit+=11520;
        while (!s.rx.empty() && serialCredit>=s.rx.front()*1000 && plannerEnd<now+300) {
            serialCredit-=s.rx.front()*1000;
            if (plannerEnd<now) plannerEnd=now;
            plannerEnd+=20;
            executed+=s.rx.front();
            s.ok(now);
            assert(s.job.bytesAccepted()==executed);
        }
        if (s.rx.empty()) serialCredit=0;
        if (now%10==0) s.job.receive(now>=plannerEnd?"<Idle|FS:0,0>":"<Run|FS:600,0>",now);
        if (now%period==0) s.tick(now);
        if (!s.job.active()) {
            const auto &m=s.job.metrics();
            assert(s.job.status()==State::complete && executed==total && m.acknowledged==program.size());
            assert(m.maxTickGapMs==period && m.peakLines<=(buffered?GrblJob::slots:1));
            printf("%s at %u ms: %u lines, %u ms, %u Run->Idle, peak %u bytes/%u lines, max ack %u ms\n",
                   buffered?"buffered":"single",period,m.sent,now,m.idleTransitions,m.peakBytes,m.peakLines,m.maxAckMs);
            return now;
        }
    }
    assert(false);
    return 0;
}
int main(int argc, char **argv) {
    controlTest();
    boundaries();
    faults();
    std::vector<std::string> segments;
    for (unsigned i=1; i<=1000; ++i) {
        char block[64];
        snprintf(block,sizeof(block),"G1 X%.4f Y2.0000 Z-0.4000 F600.0000",i*.2);
        segments.emplace_back(block);
    }
    const auto normal=replay(false,segments,5);
    const auto normalBuffered=replay(true,segments,5);
    assert(normalBuffered<=normal+5);
    auto slow=replay(false,segments);
    auto fast=replay(true,segments);
    assert(fast<slow);
    if (argc>1) {
        std::ifstream input(argv[1]);
        assert(input);
        segments.clear();
        std::string line;
        while (std::getline(input,line)) {
            if (!line.empty() && line.back()=='\r') line.pop_back();
            segments.push_back(line);
        }
        replay(false,segments);
        replay(true,segments);
    }
}
