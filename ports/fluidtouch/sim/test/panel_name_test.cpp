#include "network/panel_name.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
    PanelName panel;
    assert(!strcmp(panel.host, "crowpanel"));
    auto parse = [&](const char *s) { return PanelName::parse(s, strlen(s), panel); };
    assert(parse("Shop CNC") && !strcmp(panel.host, "shop-cnc"));
    assert(!strcmp(panel.display, "Shop CNC"));
    assert(parse("CNC - 4040-PRO") && !strcmp(panel.host, "cnc-4040-pro"));
    assert(parse("A") && !strcmp(panel.host, "a"));
    assert(parse("12345678901234567890123456789012") && strlen(panel.host)==32);
    assert(parse("Garage"));
    const char *invalid[] = {"", "-", "-CNC", "CNC ", " front", "x.local", "foo/bar",
        "<script>", "a_b", "M\xc3\xbcnchen", "abc\n", "123456789012345678901234567890123"};
    for (auto name : invalid) assert(!parse(name));
    assert(!PanelName::parse("foo\0bar", 7, panel));
    assert(!strcmp(panel.host, "garage") && !strcmp(panel.display, "Garage"));
    puts("PASS: default name, normalization, DNS labels, invalid bytes and length limits");
}
