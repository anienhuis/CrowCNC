#pragma once
#include <stdint.h>
#include <stdio.h>

// GRBL realtime bytes act immediately even inside comments. Never strip or
// rewrite job content. Offsets count original bytes including CR and LF.
struct JobCheck {
    static constexpr unsigned maxLength = 126;
    uint32_t line = 1, offset = 0;
    unsigned length = 0;
    char error[256] = {};

    bool reject(const char *path, const char *reason, int byte = -1) {
        char detail[24] = {};
        if (byte >= 0) snprintf(detail, sizeof(detail), " (0x%02X)", unsigned(byte));
        snprintf(error, sizeof(error), "Line %lu, byte %lu (1-based): %s%s in %s",
                 (unsigned long)line, (unsigned long)offset + 1, reason, detail, path);
        return false;
    }

    bool accept(int byte, const char *path) {
        if (byte < 0) return reject(path, "SD read failed");
        if (byte == '\n') {
            ++line;
            length = 0;
        } else if (byte != '\r') {
            if ((byte < 32 && byte != '\t') || byte > 126)
                return reject(path, "Unsupported character", byte);
            if (byte == '!' || byte == '~' || byte == '?')
                return reject(path, "GRBL realtime character", byte);
            if (length >= maxLength) return reject(path, "Line exceeds 126 characters", byte);
            ++length;
        }
        ++offset;
        return true;
    }

    template<class Input>
    bool scan(Input &file, const char *path, void (*service)()) {
        uint8_t block[1024];
        const size_t size = file.size();
        if (!size) return reject(path, "Empty or unreadable file");
        while (offset < size) {
            service();
            const size_t left = size - offset;
            const size_t n = file.read(block, left < sizeof(block) ? left : sizeof(block));
            if (!n) return reject(path, "SD read failed");
            for (size_t i = 0; i < n; ++i)
                if (!accept(block[i], path)) return false;
        }
        service();
        if (!file.seek(0) || file.position() != 0) return reject(path, "SD rewind failed");
        return true;
    }
};
