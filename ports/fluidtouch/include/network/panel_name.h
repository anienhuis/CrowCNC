#pragma once

#include <stddef.h>

// The display label is shared with the HTTP service. Its DNS label is a
// single lowercase component, without the .local suffix.
struct PanelName {
    char display[33] = "CrowPanel";
    char host[33] = "crowpanel";

    static bool parse(const char *input, size_t length, PanelName &out) {
        if (!input || !length || length > 32) return false;
        PanelName next;
        size_t used = 0;
        bool separator = false;
        for (size_t i = 0; i < length; ++i) {
            const char c = input[i];
            next.display[i] = c;
            if (c == ' ' || c == '-') {
                if (!i || i + 1 == length) return false;
                separator = true;
                continue;
            }
            const bool upper = c >= 'A' && c <= 'Z';
            if (!upper && !(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9')) return false;
            if (separator) next.host[used++] = '-';
            separator = false;
            next.host[used++] = upper ? char(c + ('a' - 'A')) : c;
        }
        next.display[length] = next.host[used] = 0;
        out = next;
        return true;
    }
};
