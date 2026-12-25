#include "network/job_check.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

struct Input {
    std::string bytes;
    size_t pos = 0;
    bool readOK = true, seekOK = true;
    size_t size() { return bytes.size(); }
    size_t position() { return pos; }
    bool seek(size_t at) { pos = at; return seekOK; }
    size_t read(uint8_t *out, size_t n) {
        if (!readOK) return 0;
        memcpy(out, bytes.data() + pos, n);
        pos += n;
        return n;
    }
};

static unsigned calls;
static void service() { ++calls; }

int main(int argc, char **argv) {
    Input file{"G21\r\nG90\t\n" + std::string(126, 'X')};
    JobCheck check;
    assert(check.scan(file, "test.nc", service) && file.position() == 0);
    file.bytes += 'X';
    check = {};
    assert(!check.scan(file, "test.nc", service));
    assert(strstr(check.error, "Line 3, byte 137") && strstr(check.error, "126"));
    for (int c : {0, 1, 127, 195, 33, 63, 126}) {
        Input bad{"G0\n(comment " + std::string(1, char(c)) + ")\n"};
        check = {};
        assert(!check.scan(bad, "bad.nc", service));
        assert(check.line == 2 && check.offset == 12 && strstr(check.error, "bad.nc"));
    }
    file = {std::string(4096, '\n') + "G1 X0\n"};
    check = {};
    calls = 0;
    assert(check.scan(file, "large.nc", service) && calls >= 5);
    file.readOK = false;
    check = {};
    assert(!check.scan(file, "test.nc", service) && strstr(check.error, "read failed"));
    file.readOK = true;
    file.seekOK = false;
    check = {};
    assert(!check.scan(file, "test.nc", service) && strstr(check.error, "rewind failed"));
    puts("PASS: line limits, CRLF, realtime bytes, non-ASCII, block boundaries, SD errors and rewind");
    if (argc == 2) {
        std::ifstream input(argv[1], std::ios::binary);
        assert(input);
        file = {std::string(std::istreambuf_iterator<char>(input), {})};
        check = {};
        if (!check.scan(file, argv[1], service)) {
            puts(check.error);
            return 2;
        }
        printf("PASS: %lu bytes\n", (unsigned long)check.offset);
    }
}
