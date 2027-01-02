#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// One outstanding diagnostic or numeric setting. Never pass arbitrary terminal
// text to the machine, including GRBL realtime bytes inside comments.
class GrblTerminal {
public:
    enum class Phase { done, barrier, idle, reply, verify };
    Phase phase = Phase::done;
    uint32_t ticket = 0;
    bool writing = false;
    char line[40] = {};
    char output[3072] = {};

    static bool valid(const char *s, size_t len) {
        if (!s || !len || len > 30 || strlen(s) != len) return false;
        if (!strcmp(s,"?") || !strcmp(s,"$$") || !strcmp(s,"$G") || !strcmp(s,"$I")) return true;
        if (*s++ != '$' || !digit(*s)) return false;
        unsigned id = 0;
        if (s[0]=='0' && digit(s[1])) return false;
        while (digit(*s)) {
            id = 10*id + (*s++-'0');
            if (id>255) return false;
        }
        if (*s++ != '=' || !digit(*s)) return false;
        unsigned whole = 0;
        while (digit(*s)) {
            if (++whole>8) return false;
            ++s;
        }
        if (*s=='.') {
            ++s;
            if (!digit(*s)) return false;
            while (digit(*s)) ++s;
        }
        return !*s;
    }

    bool busy() const { return phase!=Phase::done; }
    bool saving() const { return writing && phase==Phase::reply; }

    bool begin(const char *s, size_t len) {
        if (busy() || !valid(s,len)) return false;
        if (++ticket==0) ++ticket;
        snprintf(line,sizeof(line),"%s%s",s,!strcmp(s,"?")?"":"\n");
        writing = strchr(line,'=')!=nullptr;
        built = echoed = overflow = false;
        used=0;
        output[0]=0;
        phase=Phase::barrier;
        return true;
    }

    void fail(const char *msg) {
        if (!busy()) return;
        append(msg);
        phase=Phase::done;
    }

    // Return a fixed query or an already validated line for the serial owner.
    const char *receive(const char *s, bool stationary) {
        if (!busy()) return nullptr;
        const bool status = *s=='<' && strchr(s,'>');
        const bool ok = !strcmp(s,"ok");
        if (!strncmp(s,"error:",6) || !strncmp(s,"ALARM:",6) || !strncmp(s,"Grbl ",5)) {
            fail(s);
        } else if (phase==Phase::barrier) {
            // Drain older poll acknowledgements through the build-info reply.
            if (!strncmp(s,"[VER:",5)) built=true;
            if (built && ok) { phase=Phase::idle; return "?"; }
        } else if (phase==Phase::idle) {
            if (!status) return nullptr;
            if (!strcmp(line,"?")) { append(s); phase=Phase::done; }
            else if (!stationary || strncmp(s,"<Idle|",6)) fail("Busy or no longer stationary. Command cancelled.");
            else { phase=Phase::reply; return line; }
        } else if (!status && *s) {
            if (ok && saving()) {
                append("ok");
                phase=Phase::verify;
                return "$$\n";
            }
            if (ok) {
                if (phase==Phase::verify && !echoed) fail("Missing setting in readback. Check $$.");
                else if (!echoed) fail("No matching GRBL response.");
                else { append("ok"); phase=Phase::done; }
            } else if (phase==Phase::verify) {
                const size_t n=strchr(line,'=')-line+1;
                if (!strncmp(s,line,n)) { append(s); echoed=true; }
            } else if (!writing && (echoed || (!strcmp(line,"$$\n") && s[0]=='$') ||
                      (!strcmp(line,"$G\n") && !strncmp(s,"[GC:",4)) ||
                      (!strcmp(line,"$I\n") && !strncmp(s,"[VER:",5)))) {
                append(s);
                echoed=true;
            }
        }
        return nullptr;
    }
private:
    static bool digit(char c) {return c>='0' && c<='9';}
    size_t used=0;
    bool built=false,echoed=false,overflow=false;
    void append(const char *s) {
        if (overflow) return;
        const size_t len=strlen(s);
        if (used+len+2>sizeof(output)-25) {s="[Response truncated]";overflow=true;}
        if (used) output[used++]='\n';
        strcpy(output+used,s);
        used+=strlen(s);
    }
};
