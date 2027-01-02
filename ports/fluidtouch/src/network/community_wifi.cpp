#include "network/lan_jobs.h"
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <lvgl.h>
#include <esp_random.h>

namespace {
enum class Choice { Waiting, Change, Offline };
Choice choice = Choice::Waiting;

void button(lv_obj_t *parent, const char *caption, int x, Choice *action) {
    auto b = lv_button_create(parent);
    lv_obj_set_size(b, 280, 64);
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, x, -30);
    auto label = lv_label_create(b);
    lv_label_set_text(label, caption);
    lv_obj_center(label);
    lv_obj_add_event_cb(b, [](lv_event_t *event) {
        choice = *static_cast<Choice *>(lv_event_get_user_data(event));
    }, LV_EVENT_CLICKED, action);
}

void pump() {
    lv_tick_inc(10);
    lv_timer_handler();
    delay(10);
}

String randomText(size_t count) {
    static constexpr char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    String text;
    while (count--) text += alphabet[esp_random() & 31];
    return text;
}

bool joinNetwork(const String &profile) {
    int split = profile.indexOf('\n');
    if (split < 1 || split > 32) return false;
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(profile.substring(0,split).c_str(), profile.substring(split+1).c_str());
    auto start = millis();
    while (WiFi.status() != WL_CONNECTED && millis()-start < 15000) pump();
    return WiFi.status() == WL_CONNECTED;
}
}

#ifdef CROWCNC_OWNER_BUILD
// Read the production profile without writing to its namespace.
namespace {
static bool decode(const String &hex, String &value) {
    if (hex.isEmpty() || hex.length() % 2) return false;
    for (size_t i = 0; i < hex.length(); i += 2) {
        const char pair[] = {hex[i], hex[i + 1], 0};
        if (!isxdigit(pair[0]) || !isxdigit(pair[1])) return false;
        const char decoded = static_cast<char>(strtoul(pair, nullptr, 16));
        if (!decoded) return false;
        value += decoded;
    }
    return true;
}


static String legacyNetwork() {
    Preferences storage;
    if (!storage.begin("pendant-wifi", true)) return String();
    const String encoded = storage.getString("credentials");
    storage.end();
    const int space = encoded.indexOf(' ');
    String ssid;
    String key;
    if (space <= 0 || !decode(encoded.substring(0, space), ssid) ||
        !decode(encoded.substring(space + 1), key) || ssid.length() > 32 || key.length() > 63) return String();
    return ssid + "\n" + key;
}

}

#endif
// Called once before creation of the main UI and before servicing J11.
// Never run the machine dashboard and the setup access point together.
bool LanJobs::connectSavedBenchNetwork() {
    WiFi.persistent(false);
    WiFi.mode(WIFI_OFF);
    Preferences prefs;
    const bool writable = prefs.begin("crowcnc-net", false);
    String profile = writable ? prefs.getString("network", "") : String();
#ifdef CROWCNC_OWNER_BUILD
    if (profile.isEmpty()) profile = legacyNetwork();
#else
    if (!writable) return false;
#endif
    if (!writable && profile.length()) return joinNetwork(profile);
    auto page = lv_obj_create(lv_screen_active());
    lv_obj_set_size(page, 800, 480);
    lv_obj_set_style_text_font(page, &lv_font_montserrat_20, 0);
    auto message = lv_label_create(page);
    lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(message, LV_ALIGN_CENTER, 0, -45);
    Choice change = Choice::Change, offline = Choice::Offline;
    choice = Choice::Waiting;
    if (profile.length()) {
        lv_label_set_text(message, "CrowCNC   /   Starting in 4 seconds");
        button(page, "Wi-Fi setup", -155, &change);
        button(page, "Forget and stay offline", 155, &offline);
        auto start = millis();
        while (choice == Choice::Waiting && millis()-start < 4000) pump();
        lv_obj_clean(page);
        message = lv_label_create(page);
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(message, LV_ALIGN_CENTER, 0, -45);
    }
    if (choice == Choice::Offline) {
        prefs.putString("network", "offline");
        profile = "offline";
    }
    bool provision = profile.isEmpty() || choice == Choice::Change;
    bool connected = false;
    if (provision) {
        choice = Choice::Waiting;
        WiFi.mode(WIFI_AP);
        String name = "CrowCNC-" + randomText(5);
        String pass = randomText(14);
        String token = randomText(26);
        String pending;
        if (WiFi.softAP(name.c_str(), pass.c_str(), 1, false, 1)) {
            lv_label_set_text_fmt(message,
                "CrowCNC   /   Wi-Fi setup   /   5 minutes\n\nJoin %s\nPassword   %s\n\nOpen http://%s/ in a browser\nStay connected even without internet.",
                name.c_str(), pass.c_str(), WiFi.softAPIP().toString().c_str());
            button(page, "Work offline", 0, &offline);
            WebServer setup(80);
            setup.on("/", HTTP_GET, [&] {
                setup.sendHeader("Cache-Control", "no-store");
                setup.send(200, "text/html", String(R"html(<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1">
<title>CrowCNC setup</title><style>body{font:18px system-ui;max-width:25em;margin:8vh auto;padding:1em;background:#102333;color:white}input,button{display:block;font:inherit;padding:.6em;margin:.5em 0 1em;border-radius:.4em;width:100%;box-sizing:border-box}button{background:#50dfc6}</style>
<h1>CrowCNC</h1><p>Use an isolated 2.4 GHz network. Anyone on it could control the CNC. No dashboard login is required.</p>
<form method="post" action="/save"><label>Network name<input name="ssid" required maxlength="32" autocapitalize="none" spellcheck="false"></label>
<label>Wi-Fi passphrase<input name="key" type="password" required minlength="8" maxlength="63"></label>
<input type="hidden" name="token" value=")html") + token +
                    R"html("><button>Connect panel</button></form><p>Check the screen for the result. Rejoin your regular network afterwards.</p>)html");
            });
            setup.on("/save", HTTP_POST, [&] {
                String ssid = setup.arg("ssid"), key = setup.arg("key");
                if (setup.arg("token") != token || ssid.isEmpty() || ssid.length()>32 ||
                    ssid.indexOf('\n')>=0 || key.length()<8 || key.length()>63) {
                    setup.send(400,"text/plain","Check the network details or reload setup.");
                    return;
                }
                pending = ssid + "\n" + key;
                setup.send(200,"text/plain","Setup network closing. Check the panel for the connection result.");
            });
            setup.begin();
            auto start = millis();
            while (pending.isEmpty() && choice == Choice::Waiting && millis()-start < 300000) {
                setup.handleClient();
                pump();
            }
            delay(250);
            setup.stop();
        }
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_OFF);
        lv_obj_clean(page);
        message = lv_label_create(page);
        lv_obj_center(message);
        if (choice == Choice::Offline) prefs.putString("network", "offline");
        else if (pending.length()) {
            lv_label_set_text(message, "Connecting to Wi-Fi...");
            connected = joinNetwork(pending);
            if (connected && !prefs.putString("network", pending)) connected = false;
        }
    } else if (profile != "offline") {
        lv_label_set_text(message, "Connecting to Wi-Fi...");
        connected = joinNetwork(profile);
    }
    prefs.end();
    if (!connected) WiFi.mode(WIFI_OFF);
    if (connected || (choice != Choice::Offline && (provision || profile != "offline"))) {
        if (connected) lv_label_set_text_fmt(message, "Dashboard   http://%s/jobs", WiFi.localIP().toString().c_str());
        else lv_label_set_text(message, "Offline. Restart to retry Wi-Fi setup.");
        auto start = millis();
        while (millis()-start < 4000) pump();
    }
    lv_obj_delete(page);
    return connected;
}
