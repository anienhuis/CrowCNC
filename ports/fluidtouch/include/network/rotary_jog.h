#pragma once
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace RotaryJog {
constexpr char presets[] = "0.1,1,5,10,45,90";
constexpr int count = 6;
constexpr int minFeed = 50;
constexpr int maxFeed = 5000;
constexpr float maxStep = 90.0f;

// Use new defaults for uninitialized or original factory profiles only.
inline const char *effectiveList(const char *list) {
    return !list || !*list || !strcmp(list,"50,25,10,1,0.1") ? presets : list;
}

inline int limit(double rate) {
    if (!std::isfinite(rate) || rate < minFeed) return 0;
    return rate > maxFeed ? maxFeed : static_cast<int>(rate);
}

// Parse the same presets on both screens, including when loading an SD backup.
inline int parse(const char *list, float (&steps)[count]) {
    if (!list) return 0;
    int n = 0;
    while (n < count) {
        while (*list == ' ') ++list;
        if (*list != '.' && (*list < '0' || *list > '9')) return 0;
        char *end;
        const float v = std::strtof(list, &end);
        if (end == list || !std::isfinite(v) || v < .001f || v > maxStep) return 0;
        while (*end == ' ') ++end;
        steps[n++] = v;
        if (!*end) return n;
        if (*end != ',') return 0;
        list = end + 1;
    }
    return 0;
}

inline bool request(const char *step, const char *direction, const char *feed, const char *list,
                    float &degrees, int &rate) {
    if (!step || !direction || !feed || (strcmp(direction,"+") && strcmp(direction,"-"))) return false;
    float choices[count];
    int n = parse(list, choices);
    if (!n) return false;
    float input[count];
    if (strchr(step, ',') || parse(step,input)!=1) return false;
    const float value = input[0];
    bool match=false;
    for (int i=0; i<n; ++i) if (value==choices[i]) match=true;
    if (!match || !*feed || strlen(feed)>4 || strspn(feed,"0123456789")!=strlen(feed)) return false;
    rate=atoi(feed);
    degrees=*direction=='-' ? -value : value;
    return rate>=minFeed && rate<=maxFeed;
}
}
