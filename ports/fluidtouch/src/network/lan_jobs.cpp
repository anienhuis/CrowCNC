#include "network/lan_jobs.h"
#include "network/panel_name.h"
#include <ESPmDNS.h>
#include "core/power_manager.h"
#include "network/gcode_bounds.h"
#include "network/gcode_preview.h"
#include "network/job_history.h"
#include "network/job_check.h"
#include <memory>
#include <new>
#include "network/fluidnc_client.h"
#include "ui/machine_config.h"
#include "ui/ui_common.h"
#include "ui/tabs/settings/ui_tab_settings_jog.h"
#include "network/rotary_jog.h"
#include "ui/tabs/settings/ui_tab_settings_probe.h"
#include "ui/wcs_config.h"
#include "ui/tabs/ui_tab_files.h"
#include "ui/upload_manager.h"
#include <Preferences.h>
#include <SD.h>
#include <WebServer.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_system.h>
#include <utime.h>

namespace {
constexpr char localActionHeader[] = "X-CrowPanel-Action";
PanelName panel;
bool advertised = false;

// The GRBL build has its own Wi-Fi startup, separate from FluidNC's
// Wi-Fi profile. Renaming changes only the responder, never the radio.
void advertisePanel() {
    if (advertised) MDNS.end();
    advertised = false;
    if (MDNS.begin(panel.host)) {
        MDNS.setInstanceName(panel.display);
        advertised = MDNS.addService("http", "tcp", 80);
        if (advertised) MDNS.addServiceTxt("http", "tcp", "path", "/jobs");
    }
    if (!advertised) MDNS.end();
}

void panelFields(JsonDocument &doc) {
#ifdef CROWCNC_OWNER_BUILD
    doc["firmwareVersion"] = "CrowCNC 0.1.0-preview.1 (OTA)";
    doc["ownerUpdates"] = true;
#else
    doc["firmwareVersion"] = "CrowCNC 0.1.0-preview.1";
#endif
    doc["panelName"] = panel.display;
    doc["panelHost"] = panel.host;
    doc["mdnsActive"] = advertised;
    doc["panelIP"] = WiFi.localIP().toString();
}

bool allowMotionRequest(WebServer &server) {
    if (!FluidNCClient::isGrblCommissioning() || server.header(localActionHeader) == "1") return true;
    server.send(403, "text/plain", "Use the local CrowPanel dashboard for motion commands.");
    return false;
}

constexpr const char *staging = "/.pendant-upload.tmp";
constexpr size_t maxBytes = 16 * 1024 * 1024;
File incoming;
String target;
size_t written = 0;
int result = 400;
bool receivedPart = false;

bool validName(const String &name) {
    if (name.isEmpty() || name.length() > 120 || name[0] == '.') return false;
    for (const char c : name) {
        if (!isalnum(static_cast<unsigned char>(c)) && c != ' ' && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    String lower = name;
    lower.toLowerCase();
    return lower.endsWith(".nc") || lower.endsWith(".gcode") || lower.endsWith(".tap");
}

}

void LanJobs::finishClient() {
    if (!receivedPart) return;
    incoming.close();
    SD.remove(staging);
    receivedPart = false;
    target = "";
    result = 400;
    written = 0;
}

void registerPanelOptions(WebServer &server);

void LanJobs::registerRoutes(WebServer &server) {
    registerPanelOptions(server);
    Preferences identity;
    if (identity.begin("panel-id", true)) {
        const String saved = identity.getString("name", "");
        identity.end();
        PanelName::parse(saved.c_str(), saved.length(), panel);
    }
    advertisePanel();
    const char *headers[] = {localActionHeader};
    server.collectHeaders(headers, 1);
    server.on("/jobs/identity", HTTP_POST, [&server] {
        if (server.header(localActionHeader) != "1") {
            server.send(403, "text/plain", "Use the panel settings page.");
            return;
        }
        const auto &status = FluidNCClient::getStatus();
        if (status.is_sd_printing || FluidNCClient::benchSetupBusy() ||
            !strcmp(FluidNCClient::localGrblJobState(), "starting") ||
            (status.is_connected && !status.isIdle())) {
            server.send(409, "text/plain", "Wait for the machine and job to finish.");
            return;
        }
        PanelName next;
        const String name = server.arg("name");
        if (!PanelName::parse(name.c_str(), name.length(), next)) {
            server.send(422, "text/plain", "Use 1 to 32 letters or numbers with spaces or hyphens between them.");
            return;
        }
        const bool changed = strcmp(panel.display, next.display) != 0;
        if (changed) {
            Preferences store;
            if (!store.begin("panel-id", false) || store.putString("name", next.display) != name.length()) {
                server.send(500, "text/plain", "Could not save the panel name.");
                return;
            }
            store.end();
            panel = next;
        }
        if (changed || !advertised) advertisePanel();
        JsonDocument reply;
        panelFields(reply);
        String body;
        serializeJson(reply, body);
        server.send(200, "application/json", body);
    });
    if (SD.cardType() != CARD_NONE || UploadManager::init()) SD.remove(staging);
    server.on("/jobs/terminal", HTTP_POST, [&server] {
        server.sendHeader("Cache-Control","no-store");
        if (server.header(localActionHeader)!="1") {
            server.send(403,"text/plain","Use the local panel dashboard.");
            return;
        }
        if (server.args()!=1 || !server.hasArg("command")) {
            server.send(400,"text/plain","Expected one GRBL command.");
            return;
        }
        uint32_t token=0;
        const char *reason=FluidNCClient::startTerminal(server.arg("command"),token);
        if (reason) server.send(409,"text/plain",reason);
        else server.send(202,"text/plain",String(token));
    });
    server.on("/jobs/terminal", HTTP_GET, [&server] {
        server.sendHeader("Cache-Control","no-store");
        const auto token=static_cast<uint32_t>(strtoul(server.arg("ticket").c_str(),nullptr,10));
        const char *reply=FluidNCClient::terminalReply(token);
        if (!reply) server.send(202,"text/plain","");
        else server.send(200,"text/plain; charset=utf-8",reply);
    });
    server.on("/jobs/diagnostics", HTTP_GET, [&server] {
        JsonDocument doc;
        deserializeJson(doc, FluidNCClient::grblDiagnostics());
        doc["sdMounted"] = SD.cardType() != CARD_NONE;
        doc["wifiRssiDbm"] = WiFi.RSSI();
        doc["uptimeSeconds"] = millis() / 1000;
        doc["resetReason"] = static_cast<int>(esp_reset_reason());
        doc["deepSleepSeconds"] = PowerManager::getDeepSleepTimeout();
        switch (PowerManager::getCurrentState()) {
            case PowerManager::FULL_BRIGHTNESS: doc["displayPower"] = "on"; break;
            case PowerManager::DIMMED: doc["displayPower"] = "dimmed"; break;
            case PowerManager::SCREEN_OFF: doc["displayPower"] = "off"; break;
        }
        String body;
        serializeJson(doc, body);
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "application/json", body);
    });
    auto serveJob = [&server](bool download) {
        const String name = server.arg("name");
        if (!validName(name)) {
            server.send(422, "text/plain", "Select a G-code file.");
            return;
        }
        if (FluidNCClient::getStatus().is_sd_printing || FluidNCClient::benchSetupBusy() ||
            strcmp(FluidNCClient::localGrblJobState(), "starting") == 0) {
            server.send(409, "text/plain", "Wait until the current operation finishes.");
            return;
        }
        File file = SD.open("/" + name, FILE_READ);
        if (!file || file.isDirectory()) {
            server.send(404, "text/plain", "File unavailable.");
            return;
        }
        server.sendHeader("Cache-Control", "no-store");
        if (!download) {
            JobCheck check;
            if (!check.scan(file, name.c_str(), FluidNCClient::loop))
                server.send(422, "text/plain", check.error);
            else server.send(200, "text/plain", "Sender format passed. Travel and clearance are not checked.");
            return;
        }
        server.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
        server.sendHeader("X-Content-Type-Options", "nosniff");
        size_t remaining = file.size();
        server.setContentLength(remaining);
        server.send(200, "application/octet-stream", "");
        uint8_t block[1024];
        while (remaining && server.client().connected()) {
            FluidNCClient::loop();
            const size_t n = file.read(block, remaining < sizeof(block) ? remaining : sizeof(block));
            if (!n) { server.client().stop(); return; }
            server.sendContent(reinterpret_cast<const char *>(block), n);
            remaining -= n;
            yield();
        }
    };
    server.on("/jobs/download", HTTP_GET, [serveJob] { serveJob(true); });
    server.on("/jobs/preflight", HTTP_GET, [serveJob] { serveJob(false); });
    server.on("/jobs/bounds", HTTP_GET, [&server] {
        const String name = server.arg("name");
        if (!validName(name)) {
            server.send(422, "text/plain", "Select a G-code file.");
            return;
        }
        if (FluidNCClient::getStatus().is_sd_printing || FluidNCClient::benchSetupBusy() ||
            strcmp(FluidNCClient::localGrblJobState(), "starting") == 0) {
            server.send(409, "text/plain", "Wait until the current operation finishes.");
            return;
        }
        File file = SD.open("/" + name, FILE_READ);
        if (!file || file.isDirectory()) {
            server.send(404, "text/plain", "File unavailable.");
            return;
        }
        GcodeBoundsReader reader;
        unsigned line = 1;
        if (!readGcodeBounds(file, reader, line, FluidNCClient::loop)) {
            if (reader.rotary) {
                server.send(200, "application/json", "{\"rotary\":true}");
                return;
            }
            server.send(422, "text/plain", "No verified XY bounds. Check G-code near line " + String(line) + ".");
            return;
        }
        const auto &b = reader.bounds;
        String response = String("{\"minX\":") + String(b.minX, 3) +
                    ",\"maxX\":" + String(b.maxX, 3) + ",\"minY\":" + String(b.minY, 3) +
                    ",\"maxY\":" + String(b.maxY, 3) + ",\"workSystem\":" + String(b.workSystem) +
                    ",\"feedSeconds\":" + (b.hasFeedTime ? String(b.feedSeconds, 1) : String("null"));
        response += ",\"estimatedSeconds\":" + String(b.estimatedSeconds, 1) +
            ",\"priorMs\":" + String(JobHistory::duration(JobHistory::recordPath(file.path(), file.size(), file.getLastWrite())));
        if (b.hasZ) response += ",\"minZ\":" + String(b.minZ, 3) + ",\"maxZ\":" + String(b.maxZ, 3);
        if (server.hasArg("preview")) {
            response += ",\"startX\":" + String(b.startX, 3) + ",\"startY\":" + String(b.startY, 3);
            PreviewStock stock;
            if (server.hasArg("stockX") || server.hasArg("stockY") || server.hasArg("stockZero")) {
                stock.xSize = PreviewStock::dimension(server.arg("stockX").c_str());
                stock.ySize = PreviewStock::dimension(server.arg("stockY").c_str());
                const String zero = server.arg("stockZero");
                stock.anchor = zero.length() == 1 ? zero[0] - '0' : -1;
                if (!stock.valid()) {
                    server.send(422, "text/plain", "Invalid preview stock dimensions or work zero.");
                    return;
                }
            }
            std::unique_ptr<GcodePreview> plot(new (std::nothrow) GcodePreview(b, stock));
            GcodeBoundsReader plotReader;
            plotReader.segment = GcodePreview::add;
            plotReader.segmentContext = plot.get();
            if (plot && file.seek(0) && readGcodeBounds(file, plotReader, line, FluidNCClient::loop) &&
                response.reserve(response.length() + sizeof(plot->pixels) + 200)) {
                plot->markReferences(b);
                response += ",\"plot\":{\"width\":" + String(GcodePreview::width) +
                    ",\"height\":" + String(GcodePreview::height) +
                    ",\"left\":" + String(plot->left, 8) + ",\"top\":" + String(plot->top, 8) +
                    ",\"scale\":" + String(plot->scale, 12) + ",\"pixels\":\"";
                for (auto pixel : plot->pixels) response += static_cast<char>('0' + pixel);
                response += "\"}";
            }
        }
        response += "}";
        server.send(200, "application/json", response);
    });
    server.on("/jobs/frame", HTTP_POST, [&server] {
        if (!allowMotionRequest(server)) return;
        const String name = server.arg("name");
        if (!validName(name)) {
            server.send(422, "text/plain", "Select a G-code file.");
            return;
        }
        const char *error = FluidNCClient::startLocalGrblFrame(("/" + name).c_str(),
                                                             server.arg("clearance") == "confirmed");
        server.send(error ? 409 : 202, "text/plain", error ? error : "Frame queued.");
    });
    server.on("/jobs/state", HTTP_GET, [&server] {
        const auto &status = FluidNCClient::getStatus();
        JsonDocument extra;
        extra["activeFile"] = status.is_sd_printing ? status.sd_filename : "";
        panelFields(extra);
        extra["homing"] = FluidNCClient::homingStatus();
        extra["homingDetail"] = FluidNCClient::homingDetail();
        extra["fileError"] = FluidNCClient::jobFileError();
        if (FluidNCClient::isGrblCommissioning() && UICommon::isAAxisEnabled()) {
            auto rotary = extra["aJog"].to<JsonObject>();
            rotary["list"] = UITabSettingsJog::getASteps();
            rotary["step"] = UITabSettingsJog::getDefaultAStep();
            rotary["feed"] = UITabSettingsJog::getDefaultAFeed();
            rotary["limit"] = FluidNCClient::rotaryFeedLimit();
            rotary["ready"] = FluidNCClient::canJogRotary();
            rotary["position"] = status.mpos_a;
        }
        extra["activeKey"] = JobHistory::activeKey;
        extra["activeMs"] = status.sd_elapsed_ms;
        extra["pausedMs"] = status.paused_ms;
        extra["remaining"] = status.remaining_seconds;
        extra["planned"] = status.planned_percent;
        extra["repeat"] = status.repeat_timing;
        extra["feedOverride"] = status.feed_override;
        extra["canReconnect"] = FluidNCClient::canReconnectGrbl();
        extra["historyKey"] = JobHistory::lastRecord;
        extra["historyResult"] = JobHistory::lastOutcome == JobHistory::completed ? "G" :
            JobHistory::lastOutcome == JobHistory::interrupted ? "Y" : "";
        extra["historySaved"] = JobHistory::saved;
        String fields;
        serializeJson(extra, fields);
        if (!fields.endsWith("}")) {
            server.send(503, "text/plain", "Status unavailable");
            return;
        }
        fields.remove(fields.length() - 1);
        server.send(200, "application/json", fields + ",\"connected\":" +
                    (status.is_connected ? "true" : "false") + ",\"readOnly\":" +
                    (FluidNCClient::isGrblCommissioning() ? "true" : "false") + ",\"motionEnabled\":" +
                    (FluidNCClient::commissioningMotionEnabled() ? "true" : "false") + ",\"serialRxBytes\":" +
                    String(FluidNCClient::getUartBytesReceived()) + ",\"running\":" +
                    (status.is_sd_printing ? "true" : "false") + ",\"percent\":" +
                    String(status.sd_percent, 1) + ",\"historyRevision\":" + String(JobHistory::revision) +
                    ",\"state\":\"" +
                    FluidNCClient::localGrblJobState() + "\",\"setupBusy\":" +
                    (FluidNCClient::benchSetupBusy() ? "true" : "false") + ",\"idle\":" +
                    (status.isIdle() ? "true" : "false") + ",\"wcs\":\"" +
                    status.modal_wcs + "\",\"work\":[" + String(status.wpos_x, 3) + "," +
                    String(status.wpos_y, 3) + "," + String(status.wpos_z, 3) + "],\"machine\":[" +
                    String(status.mpos_x, 3) + "," + String(status.mpos_y, 3) + "," + String(status.mpos_z, 3) +
                    "],\"probeTriggered\":" + (status.pin_probe ? "true" : "false") +
                    ",\"machineState\":" + String(static_cast<int>(status.state)) +
                    ",\"feed\":" + String(status.feed_rate, 1) + ",\"spindle\":" + String(status.spindle_speed, 0) +
                    ",\"distanceMode\":\"" + status.modal_distance + "\",\"units\":\"" + status.modal_units +
                    "\",\"motionMode\":\"" + status.modal_motion + "\",\"coolant\":\"" + status.modal_coolant +
                    "\",\"limits\":[" + (status.pin_limit_x ? "true" : "false") + "," +
                    (status.pin_limit_y ? "true" : "false") + "," + (status.pin_limit_z ? "true" : "false") +
                    "],\"probeResult\":\"" + FluidNCClient::benchProbeResult() + "\"}");
    });
    server.on("/jobs/probe", HTTP_GET, [&server] {
        MachineConfig config;
        MachineConfigManager::getSelectedMachine(config);
        server.send(200, "application/json", String("{\"feed\":") + config.probe_feed_rate +
                    ",\"travel\":" + config.probe_max_distance + ",\"retract\":" + config.probe_retract +
                    ",\"plate\":" + String(config.probe_thickness, 3) + "}");
    });
    server.on("/jobs/probe", HTTP_POST, [&server] {
        if (!allowMotionRequest(server)) return;
        const auto read = [&server](const char *name) {
            const String value = server.arg(name);
            char *end = nullptr;
            const float parsed = strtof(value.c_str(), &end);
            return (end == value.c_str() || *end) ? -1.0f : parsed;
        };
        const float feed = read("feed"), travel = read("travel"), retract = read("retract"), plate = read("plate");
        if (!(feed >= 1 && feed <= 1000 && travel >= 1 && travel <= 100 &&
              retract >= 0 && retract <= 25 && plate > 0 && plate <= 50 &&
              feed == int(feed) && travel == int(travel) && retract == int(retract))) {
            server.send(422, "text/plain", "Enter valid probe settings.");
            return;
        }
        const String action = server.arg("action");
        if (action == "save") {
            MachineConfig config;
            const int index = MachineConfigManager::getSelectedMachineIndex();
            if (!MachineConfigManager::getMachine(index, config)) {
                server.send(409, "text/plain", "Select a machine first.");
                return;
            }
            config.probe_feed_rate = feed;
            config.probe_max_distance = travel;
            config.probe_retract = retract;
            config.probe_thickness = plate;
            MachineConfig stored;
            const bool saved = MachineConfigManager::saveMachine(index,config) &&
                MachineConfigManager::getMachine(index,stored) && stored.probe_thickness==plate &&
                stored.probe_feed_rate==feed && stored.probe_max_distance==travel && stored.probe_retract==retract;
            if (saved) UITabSettingsProbe::setDefaultThickness(plate);
            server.send(saved ? 200 : 500, "text/plain", saved ? "Probe defaults saved." : "Could not save defaults.");
        } else if (action == "start" && !WCSConfig::isCurrentWCSLocked() &&
                   FluidNCClient::startBenchZProbe(feed, travel, retract, plate)) {
            server.send(202, "text/plain", "Probe queued.");
        } else {
            server.send(409, "text/plain", "Check GRBL is idle, the plate is released, and the WCS is unlocked.");
        }
    });
    server.on("/jobs/setup", HTTP_POST, [&server] {
        if (!allowMotionRequest(server)) return;
        const String action = server.arg("action");
        if (action == "reconnect") {
            if (!FluidNCClient::isGrblCommissioning() || server.arg("confirm") != "reconnect") {
                server.send(403, "text/plain", "Confirm the J11 reconnect on the dashboard.");
                return;
            }
            const bool started = FluidNCClient::reconnectGrbl();
            server.send(started ? 202 : 409, "text/plain", started ?
                "Waiting for a fresh GRBL Idle report." : "Reconnect unavailable. Check the machine and link status.");
            return;
        }
        if (action == "stop") {
            const bool stopped = FluidNCClient::stopCommissioningMotion();
            server.send(stopped ? 200 : 409, "text/plain", stopped ? "GRBL reset sent. Motion disabled." :
                        "No commissioning operation to stop.");
            return;
        }
        if (action == "work-origin") {
            using WorkOrigin = FluidNCClient::WorkOrigin;
            const String axis = server.arg("axis");
            if (axis != "X" && axis != "Y" && axis != "XY" && axis != "Z") {
                server.send(422, "text/plain", "Choose X, Y, XY, or Z.");
                return;
            }
            const auto target = axis == "X" ? WorkOrigin::x : axis == "Y" ? WorkOrigin::y :
                                axis == "XY" ? WorkOrigin::xy : WorkOrigin::z;
            MachineConfig config;
            MachineConfigManager::getSelectedMachine(config);
            const int feed = target == WorkOrigin::z ? config.jog_z_feed : config.jog_xy_feed;
            const char *error = FluidNCClient::jogToWorkOrigin(target, feed, server.arg("clearance") == "confirmed");
            server.send(error ? 409 : 202, "text/plain", error ? error : "Work zero move queued.");
            return;
        }
        char line[64] = {};
        if (action == "home") {
            strcpy(line, "$H\n");
        } else if (action == "wcs") {
            const String coordinate = server.arg("coordinate");
            if (coordinate.length() == 3 && coordinate.startsWith("G5") &&
                coordinate[2] >= '4' && coordinate[2] <= '9') {
                snprintf(line, sizeof(line), "%s\n", coordinate.c_str());
            }
        } else if (action == "jog") {
            const String axis = server.arg("axis");
            const String direction = server.arg("direction");
            const String directionY = server.arg("directionY");
            const String step = server.arg("step");
            if (axis == "A") {
                const String feed = server.arg("feed");
                float degrees = 0;
                int rate = 0;
                if (directionY.length() || !FluidNCClient::isGrblCommissioning() ||
                    !RotaryJog::request(step.c_str(),direction.c_str(),feed.c_str(),
                                        UITabSettingsJog::getASteps(),degrees,rate)) {
                    server.send(422,"text/plain","Select one A preset, direction and integer feed.");
                    return;
                }
                const char *error = FluidNCClient::jogRotary(degrees,rate);
                server.send(error ? 409 : 202,"text/plain",error ? error : "A jog requested. Wait for Idle.");
                return;
            }
            const bool diagonal = axis == "XY" && (directionY == "-" || directionY == "+");
            const bool single = axis.length() == 1 && axis[0] >= 'X' && axis[0] <= 'Z';
            const bool validStep = step == "0.1" || step == "1" || step == "5" || step == "10" ||
                                   (axis == "Z" ? step == "20" : step == "50" || step == "100");
            if ((single || diagonal) && (direction == "-" || direction == "+") && validStep) {
                MachineConfig config;
                MachineConfigManager::getSelectedMachine(config);
                const int feed = axis[0] == 'Z' ? config.jog_z_feed : config.jog_xy_feed;
                if (diagonal)
                    snprintf(line, sizeof(line), "$J=G91 G21 X%s%s Y%s%s F%d\n",
                             direction == "-" ? "-" : "", step.c_str(),
                             directionY == "-" ? "-" : "", step.c_str(), feed);
                else
                    snprintf(line, sizeof(line), "$J=G91 G21 %c%s%s F%d\n", axis[0],
                             direction == "-" ? "-" : "", step.c_str(), feed);
            }
        }
        if (!line[0]) {
            server.send(422, "text/plain", "Invalid setup action.");
            return;
        }
        if (!FluidNCClient::startBenchSetup(line, action == "wcs")) {
            server.send(409, "text/plain", "Check that GRBL is ready. Use Reconnect after a reset or link loss.");
            return;
        }
        server.send(202, "text/plain", "Setup command queued.");
    });
    server.on("/jobs/control", HTTP_POST, [&server] {
        if (!allowMotionRequest(server)) return;
        if (!FluidNCClient::controlLocalGrblJob(server.arg("action").c_str())) {
            server.send(409, "text/plain", "Action unavailable for this job state.");
            return;
        }
        server.send(204);
    });
    server.on("/jobs/run", HTTP_POST, [&server] {
        if (!allowMotionRequest(server)) return;
        const String name = server.arg("name");
        if (!validName(name) || !FluidNCClient::startLocalGrblJob(("/" + name).c_str())) {
            if (validName(name) && *FluidNCClient::jobFileError()) {
                server.send(422, "text/plain", FluidNCClient::jobFileError());
                return;
            }
            server.send(409, "text/plain", "Check that GRBL is connected and Idle, setup is finished, the probe input is released, and the SD file is readable.");
            return;
        }
        server.send(202, "text/plain", "Job start queued.");
    });
    server.on("/jobs/delete", HTTP_POST, [&server] {
        if (server.header(localActionHeader) != "1") {
            server.send(403, "text/plain", "Use the local CrowPanel dashboard to delete files.");
            return;
        }
        const String name = server.arg("name");
        if (!validName(name)) {
            server.send(422, "text/plain", "Select a valid G-code file.");
            return;
        }
        const auto &status = FluidNCClient::getStatus();
        if (status.is_sd_printing || FluidNCClient::benchSetupBusy() ||
            strcmp(FluidNCClient::localGrblJobState(), "starting") == 0 ||
            (status.is_connected && !status.isIdle())) {
            server.send(409, "text/plain", "Wait until the current operation finishes.");
            return;
        }
        const String path = "/" + name;
        File file = SD.open(path, FILE_READ);
        if (!file || file.isDirectory()) {
            server.send(404, "text/plain", "File unavailable.");
            return;
        }
        const String history = JobHistory::recordPath(path.c_str(), file.size(), file.getLastWrite());
        file.close();
        if (!SD.remove(path)) {
            server.send(507, "text/plain", "Could not delete the file from the SD card.");
            return;
        }
        JobHistory::forget(history);
        UITabFiles::requestRefresh();
        server.send(204);
    });
    server.on("/jobs", HTTP_GET, [&server] {
        server.setContentLength(CONTENT_LENGTH_UNKNOWN);
        server.send(200, "text/html; charset=utf-8", "");
        server.sendContent(R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>CrowPanel · Jobs</title><link rel="icon" type="image/svg+xml" href="/panel.svg"><style>
.job-name{color:#fff}[data-result="G"]{color:#83e66e}[data-result="Y"]{color:#ffdb63}
:root{color-scheme:dark;--bg:#1a1a1a;--panel:#2a2a2a;--button:#333;--line:#444;--accent:#0078d7;--focus:#00bfff;--muted:#ccc}
*{box-sizing:border-box}[hidden]{display:none!important}
body{margin:0;background:var(--bg);color:#fff;font:1rem system-ui,sans-serif}
main{width:min(64rem,100%);margin:auto;min-height:100svh;background:var(--panel)}
header{background:#0a0a0a;border-bottom:1px solid var(--line);padding:.65rem .85rem;display:flex;align-items:center;justify-content:space-between;gap:.75rem}
h1,h2,p{margin:0}h1,h2{font-size:1.1rem;font-weight:650}
h1{display:flex;align-items:center;gap:.55rem;overflow-wrap:anywhere;min-width:0}
h1 img{flex:none}
#machine-state{flex:none}
.machine-summary{display:grid;justify-items:end;flex:none;gap:.1rem}
#home-status{font-size:.85rem;font-weight:600;color:#ffcc69}
#home-status[data-home="Homing"]{color:#36cfff}
#home-status[data-home="Homed"]{color:#83e66e}
#home-detail{font-size:.9rem;color:var(--muted);margin:.35rem 0}
#identity{margin:.85rem 0;border:1px solid var(--line);border-radius:.5rem;max-width:100%}
#identity label{font-weight:650}
#identity input{width:100%;min-width:0;min-height:44px;border-radius:.35rem;padding:.6rem;background:#101418;border:1px solid #666;color:white;font:inherit}
#identity small{color:var(--muted)}
#identity a{color:#60e5cf;overflow-wrap:anywhere}
#identity p{overflow-wrap:anywhere}
#identity-row{display:flex;flex-wrap:wrap;gap:.55rem}
#identity-row input{flex:1 1 14rem}
a{color:var(--focus)}
.panel-nav{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:1px;background:#555}
.panel-nav a{display:grid;place-items:center;min-height:48px;padding:.4rem;background:var(--button);color:var(--muted);text-align:center;text-decoration:none;font-weight:650}
.panel-nav a[aria-current]{background:var(--accent);color:#fff}
.layout{display:grid;gap:.75rem;padding:clamp(.65rem,2vw,1.2rem)}
.card{background:var(--bg);border:1px solid var(--line);border-radius:.35rem;padding:clamp(.65rem,2vw,1rem);min-width:0}
section.card{display:grid;align-content:start;gap:.85rem}
.actions,.settings,.jog{display:flex;gap:.5rem;flex-wrap:wrap;align-items:center}
.job-monitor{background:#0a0a0a;display:grid;gap:.45rem;padding:.65rem .85rem;border-bottom:1px solid var(--line)}
.job-monitor .actions{flex-wrap:nowrap}
.job-monitor button{flex:1}
#machine-state{color:var(--muted);font-weight:700;overflow-wrap:anywhere}
#machine-state[data-tone=idle]{color:#00ff00}
#machine-state[data-tone=run]{color:#00bfff}
#machine-state[data-tone=hold]{color:#fbc02d}
#machine-state[data-tone=alarm]{color:#ff6666}
.settings label{display:grid;gap:.35rem;flex:1;color:var(--muted)}
.coordinates{width:100%;border-collapse:collapse;text-align:right;font-variant-numeric:tabular-nums}
.coordinates th,.coordinates td{padding:.45rem;border-bottom:1px solid var(--line)}
.coordinates tbody th{text-align:left}
.coordinates tbody tr:nth-child(1) th{color:#54b9ef}
.coordinates tbody tr:nth-child(2) th{color:#67d967}
.coordinates tbody tr:nth-child(3) th{color:#c990e0}
.coordinates th:nth-child(2){color:#00bfff}.coordinates th:nth-child(3){color:#ff8c00}
.coordinates td{font-family:ui-monospace,monospace}
.telemetry{display:grid;grid-template-columns:repeat(auto-fit,minmax(7rem,1fr));gap:.5rem;margin:0}
.telemetry div{padding:.55rem;background:var(--panel);border:1px solid var(--line);border-radius:.35rem}
.telemetry dt{color:var(--muted);font-size:.8rem}.telemetry dd{margin:.1rem 0 0;font-variant-numeric:tabular-nums}
.probe-fields{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:.65rem}
.probe-fields label{display:grid;gap:.25rem;color:var(--muted)}
.probe-fields input{min-height:40px;width:100%;padding:.4rem}
.diagnostics{background:var(--panel);padding:.65rem}.diagnostics summary{cursor:pointer}
#diagnostic-report{white-space:pre-wrap;overflow-wrap:anywhere;color:var(--muted);margin:0}
.jog{display:grid;grid-template-columns:repeat(3,minmax(0,1fr)) minmax(0,1fr)}
#a-jog{border-top:1px solid var(--line);padding-top:.7rem}
#a-jog h3{font-size:1rem;margin:0 0 .5rem}
#a-position,#a-limit{color:var(--muted);font-weight:400}
#a-jog .settings{align-items:end;margin-bottom:.4rem}
#a-jog .settings label{flex:1 1 7rem}
#feed-a{width:100%;min-height:44px;padding:.45rem;background:var(--bg);color:white;border:1px solid #777;border-radius:.35rem}
#a-jog button{flex:1 1 5rem;background:#a4490b;font-size:1.12rem}
.jog button{font-size:1.05rem;padding-inline:.25rem}
.jog button[data-axis=XY]{background:#006451}.jog button[data-axis=X]{background:#006faa}
.jog button[data-axis=Y]{background:#216721}.jog .z-jog{background:#77438d;margin-left:.35rem}
button,input,select{font:inherit;min-width:0}button,select,input::file-selector-button{background:var(--button);color:#fff;border:1px solid #555;border-radius:.35rem;padding:.5rem .65rem;min-height:44px}
button:not(:disabled){cursor:pointer}button:hover:not(:disabled){border-color:var(--focus)}button:disabled,select:disabled{opacity:.48}
button:focus-visible,select:focus-visible,input:focus-visible{outline:2px solid var(--focus);outline-offset:2px}
a:focus-visible{outline:2px solid var(--focus);outline-offset:-3px}
[data-action=cancel],[data-setup=stop]{background:#b71c1c}
#run-selected,#probe-start{background:#286b32}
#delete-selected{background:#702e36}
form{display:grid;gap:.55rem;border:1px dashed #777;border-radius:.35rem;padding:.75rem}
form.dragging{border-color:var(--focus);background:#123447}
form input{max-width:100%}form button{justify-self:start;background:var(--accent);font-weight:650}
output,#setup-result{color:var(--muted)}output:empty,#setup-result:empty{display:none}
progress{width:100%;accent-color:var(--accent)}ul{list-style:none;padding:0;margin:0}
li{border-top:1px solid var(--line);overflow-wrap:anywhere}
small{display:block;color:var(--muted)}li label{display:flex;gap:.65rem;align-items:center;cursor:pointer;min-height:48px;padding:.55rem}
li input{accent-color:var(--accent)}li:has(input:checked){background:#173c58}
main:has(#files:not([hidden])){width:min(90rem,100%)}
#files{display:grid;grid-template-columns:minmax(19rem,2fr) minmax(0,3fr);gap:.8rem;align-items:start}
.library,.selection{min-width:0;display:grid;gap:.65rem;align-content:start}
.library{grid-column:1;grid-row:1}
.selection{grid-column:2;grid-row:1;overflow-wrap:anywhere}
.file-heading,.file-tools{display:flex;align-items:center;justify-content:space-between;gap:.5rem}
#macro-editor{background:#191f26;color:inherit;border:1px solid #667380;border-radius:.8rem;width:min(32rem,85vw)}
#macro-editor::backdrop{background:#000a}
#macro-editor input,#macro-editor textarea{display:block;box-sizing:border-box;width:100%;padding:.65rem;background:#101418;color:white;border:1px solid #667380;margin:.5rem 0;font-size:1rem}
#macro-editor textarea{font-family:monospace;resize:vertical}
.file-tools input{width:100%;padding:.55rem;background:#101418;color:white;border:1px solid #555;border-radius:.35rem;min-height:44px}
.file-tools select{flex:none;width:min(48%,10rem)}
#file-list{height:clamp(14rem,calc(100dvh - 26rem),42rem);overflow-y:auto;overscroll-behavior:contain;scrollbar-gutter:stable;background:#111619;border-radius:.35rem}
#file-list li{border-left:4px solid transparent}
#file-list li:hover{background:#25323a}
#file-list li:has(:checked){background:#173c58;border-left-color:var(--focus)}
#file-list li:has(:checked) .job-name{font-weight:800}
#file-list label>span{min-width:0}
#file-list input{flex:none}
#file-list small,figcaption,#file-meta,#frame-note,#file-count{font-size:.85rem;color:#c3cdd3}
#file-list small{margin-top:.25rem}
#file-list .job-name:not([data-result=""])::after{content:attr(title);display:block;font-size:.78rem;font-weight:500;margin-top:.1rem}
#monitor{grid-column:1/-1;border-top:1px solid var(--line);padding-top:.7rem;font-variant-numeric:tabular-nums}
#monitor:not([hidden]){display:flex;gap:1rem;align-items:center;flex-wrap:wrap}
#run-map{width:min(100%,20rem);image-rendering:pixelated;margin:auto}
#metrics{flex:1 1 28rem;min-width:0}
#times{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,8rem),1fr));gap:.7rem}
#times span{color:#adc2cb;font-size:.84rem}
#times strong{display:block;color:#eefaff;font-size:clamp(1.15rem,2vw,1.6rem)}
#times #run-percent{color:#60e5cf}
#run-detail,#run-position{margin:.55rem 0 0;overflow-wrap:anywhere}
#run-detail{color:#adc2cb;font-size:.88rem}
.job-monitor:has(#monitor:not([hidden])) progress{height:1.2rem}
.job-monitor:has(#monitor:not([hidden])) button[data-action=cancel]{border-color:#ff7878;color:#ffabab}
#job-state{overflow-wrap:anywhere}
.link-status{display:flex;gap:.6rem;align-items:center;justify-content:space-between;min-width:0}
#reconnect{background:#07577a;flex:none}
#reconnect-result{color:var(--muted);grid-column:1/-1}
#reconnect-result:empty{display:none}
#loaded-file{font-size:1.1rem;font-weight:700}
.file-context,#toolpath{background:#101418;border:1px solid #42515a;border-radius:.45rem;padding:.75rem}
.file-context{display:grid;gap:.45rem}
#toolpath canvas{margin:auto;max-height:29dvh;object-fit:contain}
#toolpath figcaption{display:flex;gap:.45rem .9rem;flex-wrap:wrap;margin-top:.4rem}
#start-point{color:#ff92cf;font-weight:600}
#stock-editor{border:1px solid var(--line);border-radius:.35rem;padding:.25rem .6rem}
#stock-editor summary{color:#60e5cf}
#stock-form{border:none;padding:.4rem 0;display:flex;flex-wrap:wrap;align-items:end}
#stock-form label{display:grid;gap:.2rem;font-size:.85rem;flex:1 1 7rem;min-width:0}
#stock-form input{padding:.5rem;min-height:44px;width:100%}
#stock-form select{width:100%}
#stock-form small{flex-basis:100%}
#stock-form button[type=button]{background:var(--button)}
#history-warning{color:#ffdb63}
#delete-result:empty,#history-warning:empty,#bounds:empty,#file-meta:empty,#start-point:empty{display:none}
#files summary{cursor:pointer;color:var(--focus);padding:.25rem}
#files .actions button{flex:1}
@media(min-width:48.01rem){
  main:has(#files:not([hidden])) .job-monitor{grid-template-columns:minmax(0,1fr) minmax(18rem,35%);align-items:center}
  main:has(#files:not([hidden])) .job-monitor .actions{grid-column:2;grid-row:1/3}
  main:has(#files:not([hidden])) .job-monitor output{grid-column:1/-1}
  main:has(#files:not([hidden])) .layout{padding:.65rem}
  #files{padding:.75rem}
  #file-list{height:clamp(14rem,calc(100dvh - 22rem),44rem)}
  .selection{gap:.45rem}
  .file-context{gap:.35rem}
}
@media(max-width:48rem){
  #files{grid-template-columns:minmax(0,1fr)}
  .selection{grid-column:1;grid-row:2}
  #file-list{height:clamp(8rem,23dvh,14rem)}
  .file-tools select{font-size:.88rem}
  #files .actions button{padding:.45rem;font-size:.92rem}
}
@media(max-width:26rem){.panel-nav a{font-size:.9rem}.settings label{flex-basis:7rem}}
#terminal{gap:.65rem}
#terminal header{background:transparent;border:0;padding:0;gap:.5rem;flex-wrap:wrap}
#terminal-log{background:#0d1218;border:1px solid var(--line);border-radius:.4rem;min-height:11rem;height:clamp(12rem,39vh,29rem);margin:0;padding:.75rem;overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere;color:#bdecd5;font: .95rem/1.5 ui-monospace,Consolas,monospace}
#terminal-form{grid-template-columns:minmax(0,1fr) auto;border:0;padding:0}
#terminal-line{min-height:44px;border-radius:.35rem;padding:.5rem .7rem;border:1px solid #777;background:#101418;color:#fff;font:1rem monospace;width:100%}
#terminal small,#terminal-state{color:var(--muted)}
#terminal .actions button{flex:1 1 7.8rem;font-size:.94rem}
#terminal .actions b{color:var(--focus);font-family:monospace}
#terminal header button{min-height:36px;font-size:.9rem}
@media(max-width:29rem){.panel-nav a{font-size:.8rem;padding:.25rem .08rem}}
</style><main><header><h1><img src="/panel.svg" width="32" height="32" alt=""><span id="panel-title">CrowPanel</span></h1>
<div class="machine-summary"><span id="machine-state" aria-live="polite">Offline</span>
<span id="home-status" role="status">Home unknown</span></div></header>
<nav class="panel-nav" aria-label="Pendant views">
<a href="#status">Status</a><a href="#control">Control</a><a href="#files">Files</a><a href="#terminal">Terminal</a><a href="#settings">Settings</a>
</nav>
<section class="job-monitor" aria-label="Job control">
<div class="link-status"><p id="job-state" role="status">Connecting&hellip;</p>
<button id="reconnect" type="button" disabled hidden>Reconnect</button></div>
<progress id="job-progress" aria-label="Job progress" value="0" max="100"></progress>
<div class="actions"><button data-action="hold" disabled>Hold</button><button data-action="resume" disabled>Resume</button>
<button data-action="cancel" disabled>Cancel</button></div>
<div id="monitor" hidden>
<div id="metrics"><div id="times">
<span id="run-basis">Progress<strong id="run-percent"></strong></span>
<span>Active time<strong id="run-clock"></strong></span>
<span>Time left<strong id="run-left"></strong></span>
<span>Finish around<strong id="run-end"></strong></span>
</div><p id="run-position"></p><p id="run-detail"></p></div>
<canvas id="run-map" aria-label="Active job toolpath and live position" hidden></canvas></div>
<p id="reconnect-result" role="status"></p><output role="status"></output></section>
<div class="layout"><section class="card" id="status"><h2>Machine status</h2>
<p id="home-detail"></p>
<table class="coordinates"><thead><tr><th scope="col">Axis (mm)</th><th scope="col">Machine</th><th scope="col">Work</th></tr></thead>
<tbody><tr><th scope="row">X</th><td data-pos="machine">—</td><td data-pos="work">—</td></tr>
<tr><th scope="row">Y</th><td data-pos="machine">—</td><td data-pos="work">—</td></tr>
<tr><th scope="row">Z</th><td data-pos="machine">—</td><td data-pos="work">—</td></tr></tbody></table>
<dl class="telemetry"><div><dt>WCS</dt><dd id="status-wcs">—</dd></div>
<div><dt>Feed</dt><dd id="status-feed">—</dd></div><div><dt>Spindle</dt><dd id="status-spindle">—</dd></div>
<div><dt>Modes</dt><dd id="status-modes">—</dd></div><div><dt>Coolant</dt><dd id="status-coolant">—</dd></div>
<div><dt>Active inputs</dt><dd id="status-inputs">—</dd></div></dl></section>
<section class="card" id="control"><h2>Machine setup</h2>
<div class="settings"><label>Work coordinates
<select id="wcs" data-setup="wcs" disabled>
<option>G54</option><option>G55</option><option>G56</option><option>G57</option><option>G58</option><option>G59</option></select></label>
<label>XY jog (mm)<select id="step"><option>0.1</option><option>1</option><option>5</option><option selected>10</option><option>50</option><option>100</option></select></label>
<label>Z jog (mm)<select id="step-z"><option selected>0.1</option><option>1</option><option>5</option><option>10</option><option>20</option></select></label></div>
<div class="actions"><button data-setup="home" disabled>Home all</button><button data-setup="stop" hidden disabled>Stop / reset</button></div>
<div class="jog">
<button data-setup="jog" data-axis="XY" data-direction="-" data-direction-y="+" aria-label="Jog X minus, Y plus" disabled>↖</button>
<button data-setup="jog" data-axis="Y" data-direction="+" disabled>↑ Y+</button>
<button data-setup="jog" data-axis="XY" data-direction="+" data-direction-y="+" aria-label="Jog X plus, Y plus" disabled>↗</button>
<button class="z-jog" data-setup="jog" data-axis="Z" data-direction="+" disabled>↑ Z+</button>
<button data-setup="jog" data-axis="X" data-direction="-" disabled>← X−</button>
<button data-setup="work-origin" data-axis="XY" aria-label="Move to work X zero and Y zero" disabled>Work XY0</button>
<button data-setup="jog" data-axis="X" data-direction="+" disabled>X+ →</button>
<button class="z-jog" data-setup="work-origin" data-axis="Z" aria-label="Move to work Z zero" disabled>Work Z0</button>
<button data-setup="jog" data-axis="XY" data-direction="-" data-direction-y="-" aria-label="Jog X minus, Y minus" disabled>↙</button>
<button data-setup="jog" data-axis="Y" data-direction="-" disabled>↓ Y−</button>
<button data-setup="jog" data-axis="XY" data-direction="+" data-direction-y="-" aria-label="Jog X plus, Y minus" disabled>↘</button>
<button class="z-jog" data-setup="jog" data-axis="Z" data-direction="-" disabled>↓ Z−</button></div>
<div id="a-jog" hidden>
<h3>Rotary A <span id="a-position"></span></h3>
<div class="settings">
<label>Step (°)<select id="step-a" aria-label="A step in degrees"></select></label>
<label>Feed (°/min)<input id="feed-a" type="number" inputmode="numeric" min="50" step="1" required></label>
<button data-setup="jog" data-axis="A" data-direction="-" disabled>A−</button>
<button data-setup="jog" data-axis="A" data-direction="+" disabled>A+</button>
</div>
<small id="a-limit"></small></div>
<div class="actions">
<button data-setup="work-origin" data-axis="X" disabled>Work X0</button>
<button data-setup="work-origin" data-axis="Y" disabled>Work Y0</button>
</div>
<p id="setup-result" role="status"></p>
<details><summary>Z touch plate</summary>
<div class="probe-fields">
<label>Feed (mm/min)<input id="probe-feed" type="number" min="1" max="1000"></label>
<label>Max travel (mm)<input id="probe-travel" type="number" min="1" max="100"></label>
<label>Retract (mm)<input id="probe-retract" type="number" min="0" max="25"></label>
<label>Plate thickness (mm)<input id="probe-plate" type="number" min=".001" max="50" step=".001"></label>
</div>
<div class="actions"><button id="probe-start" disabled>Probe Z−</button><button id="probe-save">Save defaults</button></div>
<p id="probe-state"></p><p id="probe-feedback" role="status"></p>
</details></section><section class="card" id="files">
<div class="selection" aria-label="Selected file">
<div class="file-context">
<h2>Selected file</h2><p id="loaded-file" aria-live="polite">Choose a file from Display SD</p>
<p id="file-meta"></p><p id="history-warning" role="status"></p>
<div class="actions"><button id="run-selected" disabled>Start</button><button id="draw-frame" disabled>Draw Frame</button><button id="delete-selected" disabled>Delete file</button></div>
<div class="actions"><button id="check-job" disabled>Check file</button><button id="download-job" disabled>Download</button><button id="rotary-job" hidden disabled>3D rotary</button><button id="rot-demo" disabled>Handle demo</button></div>
<p id="check-result" role="status"></p>
<p id="delete-result" role="status"></p><p id="frame-note"></p>
</div>
<p id="bounds" role="status"></p><p id="start-point"></p>
<details id="stock-editor" hidden>
<summary id="stock-caption">Stock outline · Off</summary>
<form id="stock-form">
<small>Preview only. Set where X0 Y0 lies on the stock. This does not set machine zero or change Draw Frame.</small>
<label>X width (mm)<input type="number" id="stock-x" min=".001" max="10000" step=".001" required value="50.8"></label>
<label>Y depth (mm)<input type="number" id="stock-y" min=".001" max="10000" step=".001" required value="50.8"></label>
<label>Work zero<select id="stock-zero"><option>Front left</option><option>Front right</option><option>Center</option><option>Back left</option><option>Back right</option></select></label>
<button type="submit">Show stock</button><button type="button" id="stock-off">Off</button>
</form></details>
<figure id="toolpath" hidden style="margin:0">
<canvas id="toolpath-canvas" style="display:block;width:100%;max-width:672px;image-rendering:pixelated" aria-label="Top-down toolpath"></canvas>
<figcaption><span style="color:#ff92cf">✚ Work zero (X0 Y0)</span><span style="color:white">□ First XY target</span><span style="color:#8df257">○ Live tool</span><span style="color:#36cfff">Feed</span><span style="color:#ffad00">Rapid</span><span>Toolpath bounds</span></figcaption>
</figure></div>
<div class="library"><div class="file-heading"><h2>Display SD</h2><span id="file-count"></span></div>
<div class="file-tools"><input id="file-search" type="search" aria-label="Filter files" placeholder="Filter filenames">
<select id="file-sort" aria-label="Sort files">
<option value="name">Filename A–Z</option><option value="reverse">Filename Z–A</option><option value="recent">Newest first</option><option value="oldest">Oldest first</option><option value="result">Run status</option></select></div>
<div class="actions"><label><input id="macros-only" type="checkbox"> Macros only</label>
<button type="button" id="new-macro">New macro</button></div>
<dialog id="macro-editor"><h2>New SD macro</h2>
<p>Save as Macro-name.nc. Use a new name for each revision. Saving never starts motion.</p>
<button type="button" id="macro-copy">Copy selected macro</button><label>Name<input id="macro-name" maxlength="111" autocomplete="off"></label>
<label>GRBL program<textarea id="macro-code" rows="8" spellcheck="false"></textarea></label>
<p>Set units, positioning mode and work offset explicitly. Review the program and clearance before running.</p>
<p role="status" id="macro-message"></p><div class="actions"><button type="button" id="macro-close">Cancel</button>
<button type="button" id="macro-save">Save to SD</button></div></dialog>
<details><summary>Upload a file</summary>
<form id="upload" action="/jobs/upload" method="post" enctype="multipart/form-data">
<label for="file">Drop or choose a G-code file</label><p><input id="file" name="job" type="file" accept=".nc,.gcode,.tap" required></p>
<button>Upload to SD</button></form>
</details><ul id="file-list" aria-label="SD files">)html");
        File root = SD.open("/");
        for (File entry = root ? root.openNextFile() : File(); entry; entry = root.openNextFile()) {
            FluidNCClient::loop();
            String name = entry.name();
            name = name.substring(name.lastIndexOf('/') + 1);
            if (entry.isDirectory() || !validName(name)) continue;
            const int result = JobHistory::read((String("/") + name).c_str(), entry.size(), entry.getLastWrite());
            const char *status = result == JobHistory::completed ? "G" : result == JobHistory::interrupted ? "Y" : "";
            const char *label = result == JobHistory::completed ? "Completed" :
                result == JobHistory::interrupted ? "Interrupted or failed" : "No recorded run";
            server.sendContent("<li data-date=\"" + String(static_cast<long long>(entry.getLastWrite())) +
                               "\"><label><input type=\"radio\" name=\"selected-job\" value=\"" + name +
                               "\"><span><span class=\"job-name\" data-key=\"" +
                               JobHistory::recordPath((String("/") + name).c_str(), entry.size(), entry.getLastWrite()) +
                               "\" data-result=\"" + status + "\" title=\"" +
                               label + "\">" + name + "</span><small>" + String(entry.size()) +
                               " bytes <time></time></small></span></label></li>");
        }
        server.sendContent(R"html(</ul></div></section>
<section class="card" id="terminal" hidden>
<header><h2>GRBL terminal</h2><button id="terminal-clear" type="button">Clear log</button></header>
<div class="actions" id="terminal-shortcuts">
<button data-query="?"><b>?</b> Status</button>
<button data-query="$$"><b>$$</b> Settings</button>
<button data-query="$G"><b>$G</b> Modes</button>
<button data-query="$I"><b>$I</b> Build info</button>
</div>
<pre id="terminal-log" tabindex="0" aria-label="GRBL responses"></pre>
<form id="terminal-form" autocomplete="off">
<input id="terminal-line" aria-label="GRBL command" placeholder="Enter $$ or $103=value" maxlength="30" autocapitalize="characters" spellcheck="false" required>
<button id="terminal-send" disabled>Send</button></form>
<p role="status" id="terminal-state">Checking connection…</p>
<small>Use a query above or enter one numeric setting. Writes persist on the controller. Use Control for motion. ↑ / ↓ recalls commands.</small>
</section>
<section class="card" id="settings"><h2>System</h2>
<form id="identity">
<label for="panel-name">Panel name</label>
<div id="identity-row"><input id="panel-name" maxlength="32" required disabled autocomplete="off" placeholder="Shop CNC" aria-describedby="name-help">
<button id="save-name" disabled>Save name</button></div>
<small id="name-help">Use a unique name with letters, numbers, spaces or hyphens. The local address works on networks with mDNS.</small>
<p id="name-preview" hidden></p>
<p>Local address · <a id="panel-link">Loading…</a></p>
<small>Direct IP · <a id="ip-link"></a></small>
<p id="name-result" role="status"></p>
</form>
<div id="panel-options">
<h2>Touchscreen settings</h2>
<button id="pref-load" type="button">Reload settings</button><p id="pref-msg" role="status"></p>
<div id="pref-groups"></div>
<details><summary>Backup and restart</summary>
<small>Export replaces the touchscreen backup on Display SD. Clear All erases FluidTouch preferences and restarts the panel. Restart and Clear All require firmware administrator sign-in.</small>
<div class="actions"><button data-panel-tool="export">Export to SD</button><button data-panel-tool="restart">Restart panel</button><button data-panel-tool="clear">Clear All</button></div>
<output id="tool-feedback"></output></details></div>
<div class="actions"><a href="/display">Display snapshot</a></div>
<details class="diagnostics" id="diagnostics">
<summary>Connection diagnostics</summary><pre id="diagnostic-report">Loading…</pre>
</details></section></div></main>)html");
        static constexpr char settingsPage[] =
#include "panel_settings_page.h"
        ;
        server.sendContent(settingsPage,sizeof(settingsPage)-1);
        server.sendContent(R"html(<script>
const viewLinks=[...document.querySelectorAll('.panel-nav a')];
function showView(hash){
  const current=viewLinks.find(link=>link.hash===hash)||viewLinks[0];
  for(const link of viewLinks){
    const active=link===current;
    document.getElementById(link.hash.slice(1)).hidden=!active;
    if(active)link.setAttribute('aria-current','location');
    else link.removeAttribute('aria-current');
  }
}
for(const link of viewLinks)link.addEventListener('click',event=>{
  if(event.ctrlKey||event.metaKey||event.shiftKey||event.altKey)return;
  event.preventDefault();
  history.replaceState(null,'',link.hash);
  showView(link.hash);
});
window.addEventListener('hashchange',()=>showView(location.hash));
showView(location.hash);
const form=document.querySelector('#upload'), button=form.querySelector('button'), outcome=document.querySelector('output');
async function upload(file,outcome=document.querySelector("output")){
  if(!file||button.disabled)return;
  button.disabled=true;outcome.textContent='Uploading…';
  const body=new FormData();body.append('job',file);
  try{const r=await fetch(form.action+'?uploaded='+Math.floor(Date.now()/1000),{method:'POST',body});outcome.textContent=await r.text();
  if(r.ok)location.reload();}catch{outcome.textContent='Connection lost.';}finally{button.disabled=false;}
}
form.onsubmit=e=>{e.preventDefault();upload(document.querySelector('#file').files[0]);};
form.ondragover=e=>{e.preventDefault();form.classList.add('dragging');};
form.ondragleave=e=>{if(!form.contains(e.relatedTarget))form.classList.remove('dragging');};
form.ondrop=e=>{e.preventDefault();form.classList.remove('dragging');if(e.dataTransfer.files.length===1)upload(e.dataTransfer.files[0]);};
const files=document.querySelector('#file-list'), sort=document.querySelector('#file-sort');
const checkJob=document.querySelector('#check-job'),downloadJob=document.querySelector('#download-job');
const checkResult=document.querySelector('#check-result');
function fileTools(){
  document.getElementById('rotary-job').disabled=checkJob.disabled=downloadJob.disabled=busy||!selected();
}
downloadJob.onclick=()=>{
  if(!busy&&selected())location.assign('/jobs/download?'+new URLSearchParams({name:selected().value}));
};
checkJob.onclick=async()=>{
  const file=selected();
  if(!file||busy)return;
  checkResult.textContent='Checking sender compatibility…';
  try{
    const r=await fetch('/jobs/preflight?'+new URLSearchParams({name:file.value}),{cache:'no-store'});
    const message=await r.text();
    if(selected()===file)checkResult.textContent=message;
  }catch{if(selected()===file)checkResult.textContent='File check unavailable.';}
};
const run=document.querySelector('#run-selected');
const deleteFile=document.querySelector('#delete-selected'), deleteResult=document.querySelector('#delete-result');
let canDelete=false, deleting=false;
function updateDeleteButton(){deleteFile.disabled=!canDelete||deleting||!selected();}
const frame=document.querySelector('#draw-frame'), bounds=document.querySelector('#bounds');
const toolpath=document.querySelector('#toolpath'), canvas=document.querySelector('#toolpath-canvas');
const palette=[0x101418,0x687078,0xffad00,0x36cfff,0xff62bd,0xffffff,0x60e5cf];
let preview=null, previewWcs=null, activeWcs=null, previewRequest=0;
function renderToolpath(state,plot=preview,target=canvas,system=previewWcs){
  if(!plot)return;
  const {width,height,left,top,scale,image}=plot, ctx=target.getContext('2d');
  ctx.putImageData(image,0,0);
  if(!state || !state.connected || !system || state.wcs!==system || !Array.isArray(state.work))return;
  const x=(state.work[0]-left)*scale, y=(top-state.work[1])*scale;
  if(!Number.isFinite(x)||!Number.isFinite(y)||x<0||y<0||x>=width||y>=height)return;
  ctx.beginPath();ctx.arc(x,y,2.5,0,Math.PI*2);ctx.lineWidth=1.2;ctx.strokeStyle='#8df257';ctx.stroke();
}
function decodePlot(plot){
  const {width,height,pixels}=plot;
  if(width!==224||height!==96||pixels.length!==width*height)throw Error('Invalid preview');
  const image=canvas.getContext('2d').createImageData(width,height);
  for(let i=0;i<pixels.length;i++){
    const c=palette[Number(pixels[i])], offset=4*i;
    image.data[offset]=c>>16;image.data[offset+1]=(c>>8)&255;
    image.data[offset+2]=c&255;image.data[offset+3]=255;
  }
  return {...plot,image};
}
function loadToolpath(b,wcs){
  if(!b.plot)return;
  preview=decodePlot(b.plot);
  canvas.width=preview.width;canvas.height=preview.height;
  previewWcs=b.workSystem?'G'+b.workSystem:wcs;
  toolpath.hidden=false;renderToolpath();
}
const loaded=document.querySelector('#loaded-file'), frameNote=document.querySelector('#frame-note');
const fileMeta=document.querySelector('#file-meta'), startPoint=document.querySelector('#start-point');
const filter=document.querySelector('#file-search'), count=document.querySelector('#file-count');
const historyWarning=document.querySelector('#history-warning');
const selected=()=>files.querySelector('input:checked');
const filename=row=>row.querySelector('input').value;
const date=row=>Math.max(0,Number(row.dataset.date)>=1577836800?Number(row.dataset.date):0);
const nameOrder=new Intl.Collator(undefined,{numeric:true,sensitivity:'base'});
let ready=false, simulator=false, verifiedFile=null, deferred=false, busy=false;
function describeFile(){
  const file=selected();
  if(!file){fileMeta.textContent='';return;}
  const row=file.closest('li'),label=row.querySelector('.job-name');
  loaded.textContent=file.value;
  loaded.dataset.result=label.dataset.result;
  fileMeta.textContent=label.title+' · '+row.querySelector('small').textContent+
    (row.hidden?' · Outside filter':'');
}
const macrosOnly=document.querySelector('#macros-only'), editor=document.querySelector('#macro-editor');
macrosOnly.onchange=()=>{filterFiles();files.scrollTop=0;};
document.querySelector('#new-macro').onclick=()=>editor.showModal();
document.querySelector('#macro-copy').onclick=async()=>{
  const file=selected(), msg=document.querySelector('#macro-message'), code=document.querySelector('#macro-code');
  if(!file || !file.value.startsWith('Macro-') || busy){msg.textContent='Select a macro and wait for Idle.';return;}
  if(code.value && !confirm('Replace the editor contents?'))return;
  try {
    const r=await fetch('/jobs/download?'+new URLSearchParams({name:file.value}),{cache:'no-store'});
    if(!r.ok)throw Error(await r.text());
    code.value=await r.text();
    document.querySelector('#macro-name').value=file.value.slice(6,file.value.lastIndexOf('.'))+'-copy';
    msg.textContent='Copied '+file.value;
  } catch(e){msg.textContent=e.message;}
};
document.querySelector('#macro-close').onclick=()=>editor.close();
document.querySelector('#macro-save').onclick=async()=>{
  const name=document.querySelector('#macro-name').value.trim();
  const code=document.querySelector('#macro-code').value.replace(/\r\n?/g,'\n').trim();
  const msg=document.querySelector('#macro-message');
  if(!/^[a-zA-Z0-9 _.-]{1,111}$/.test(name)){msg.textContent='Enter a name using letters, numbers, spaces, dots, underscores or hyphens.';return;}
  if(!code || /[^\x20-\x7e\n\t]|[?!~]/.test(code) || code.split('\n').some(line=>line.length>126)){
    msg.textContent='Use ASCII G-code with up to 126 characters per line. Remove ?, ! and ~ even in comments.';return;
  }
  if(button.disabled || busy){msg.textContent='Wait until the panel is idle.';return;}
  await upload(new File([code+'\n'],'Macro-'+name+'.nc',{type:'text/plain'}),msg);
};
function filterFiles(){
  const term=filter.value.trim().toLowerCase();
  let visible=0;
  for(const row of files.children){
    row.hidden=!filename(row).toLowerCase().includes(term) ||
          (macrosOnly.checked && !/^Macro-.+\.(nc|tap|gcode)$/.test(filename(row)));
    if(!row.hidden)visible++;
  }
  count.textContent=visible+' of '+files.children.length+' files';
  describeFile();
}
filter.oninput=()=>{filterFiles();files.scrollTop=0;};
function sortFiles(){
  const rows=[...files.children];
  const status=row=>row.querySelector('.job-name').dataset.result;
  rows.sort((a,b)=>{
    const order=sort.value==='recent'?date(b)-date(a):sort.value==='oldest'?date(a)-date(b):
      sort.value==='result'?status(a).localeCompare(status(b)):0;
    return order||(sort.value==='reverse'?-1:1)*nameOrder.compare(filename(a),filename(b));
  });
  files.append(...rows);
  filterFiles();
  const row=selected()?.closest('li');
  if(row&&!row.hidden)files.scrollTop+=row.getBoundingClientRect().top-files.getBoundingClientRect().top;
  else files.scrollTop=0;
}
for(const row of files.children){
  const time=row.querySelector('time');
  if(date(row)) time.textContent=' · '+new Date(date(row)*1000).toLocaleString();
}
const sortPreference='crowpanel.jobs.fileSort';
try{
  const saved=localStorage.getItem(sortPreference);
  if([...sort.options].some(o=>o.value===saved))sort.value=saved;
}catch{}
sort.onchange=()=>{
  try{localStorage.setItem(sortPreference,sort.value);}catch{}
  sortFiles();
};
sortFiles();
const stockEditor=document.querySelector('#stock-editor'),stockCaption=document.querySelector('#stock-caption');
const stockX=document.querySelector('#stock-x'),stockY=document.querySelector('#stock-y'),stockZero=document.querySelector('#stock-zero');
const stockOverrides=new Map();
function stockKey(file){return 'crowpanel.stock.'+file.closest('li').querySelector('.job-name').dataset.key;}
function readStock(file){
  const key=stockKey(file);
  if(stockOverrides.has(key))return stockOverrides.get(key);
  try{
    const v=JSON.parse(localStorage.getItem(key));
    if(v&&[v.stockX,v.stockY].every(n=>Number.isFinite(n)&&n>=.001&&n<=10000)&&
       Number.isInteger(v.stockZero)&&v.stockZero>=0&&v.stockZero<stockZero.options.length)
      return {stockX:v.stockX,stockY:v.stockY,stockZero:v.stockZero};
  }catch{}
  return null;
}
function applyStock(value){
  const file=selected();
  if(!file)return;
  const key=stockKey(file);
  stockOverrides.set(key,value);
  try{if(value)localStorage.setItem(key,JSON.stringify(value));else localStorage.removeItem(key);}catch{}
  files.onchange();
}
document.querySelector('#stock-form').onsubmit=e=>{
  e.preventDefault();
  applyStock({stockX:stockX.valueAsNumber,stockY:stockY.valueAsNumber,stockZero:stockZero.selectedIndex});
};
document.querySelector('#stock-off').onclick=()=>applyStock(null);
let pendingPreview;
files.onchange=async()=>{
  const file=selected();
  if(!file)return;
  fileTools();
  checkResult.textContent='';
  const stock=readStock(file);
  stockX.value=stock?.stockX??50.8;
  stockY.value=stock?.stockY??50.8;
  stockZero.selectedIndex=stock?.stockZero??0;
  stockCaption.textContent=stock?'□ Stock · '+stockX.value+' × '+stockY.value+' mm · '+stockZero.value:'Stock outline · Off';
  const rotaryButton=document.getElementById('rotary-job');
  rotaryButton.hidden=true;
  frame.hidden=frameNote.hidden=stockEditor.hidden=true;
  if(document.getElementById('rotary-view')?.open)document.getElementById('rotary-view').close();
  stockEditor.open=false;
  updateDeleteButton();
  deleteResult.textContent='';
  const request=++previewRequest, wcs=activeWcs;
  pendingPreview?.abort();
  pendingPreview=new AbortController();
  preview=null;
  startPoint.textContent='';
  toolpath.hidden=true;
  verifiedFile=null;
  frame.disabled=true;
  run.disabled=!ready;
  describeFile();
  deferred=busy;
  if(deferred){bounds.textContent='Preview will load after the current operation.';return;}
  bounds.textContent='Reading G-code…';
  try{
    const response=await fetch('/jobs/bounds?'+new URLSearchParams({name:file.value,preview:'1',...stock}),{cache:'no-store',signal:pendingPreview.signal});
    if(request!==previewRequest || file!==selected())return;
    if(!response.ok){
      const message=await response.text();
      if(request===previewRequest&&file===selected()){
        deferred=response.status===409;
        bounds.textContent=message;
      }
      return;
    }
    const b=await response.json();
    if(request!==previewRequest || file!==selected())return;
    if(b.rotary){
      bounds.textContent='A-axis job · Check stock and cutter dimensions in 3D rotary.';
      rotaryButton.hidden=false;
      if(!busy && !document.getElementById('files').hidden && !document.querySelector('dialog[open]'))rotaryButton.click();
      return;
    }
    frame.hidden=frameNote.hidden=stockEditor.hidden=false;
    loadToolpath(b,wcs);
    if(b.plot){
      const key=file.closest('li').querySelector('.job-name').dataset.key;
      lastPlot={key,plot:preview,wcs:previewWcs};
      try{sessionStorage.setItem('crowpanel.preview',JSON.stringify({key,plot:b.plot,wcs:previewWcs}));}catch{}
    }
    startPoint.textContent='Work zero · X0 Y0';
    const target=document.createElement('span');
    target.style.color='white';
    target.textContent='   ·   First XY target: X '+b.startX+'  Y '+b.startY+' mm';
    startPoint.append(target);
    if(b.minX<b.maxX&&b.minY<b.maxY)verifiedFile=file;
    const time=b.priorMs?'Last uninterrupted run · '+(b.priorMs/60000).toFixed(1)+' min':
      b.estimatedSeconds?'Estimated '+(b.estimatedSeconds/60).toFixed(1)+' min · modeled travel and dwell':
      b.feedSeconds===null?'Feed time unavailable':'Approx. '+(b.feedSeconds/60).toFixed(1)+' min at programmed feed, excluding rapid moves';
    bounds.textContent=`X ${b.minX} to ${b.maxX} mm · Y ${b.minY} to ${b.maxY} mm · ${b.workSystem?'G'+b.workSystem:'Active work coordinates'} · ${time}`;
    if(b.minZ!==undefined)bounds.textContent+=' | Programmed Z '+b.minZ+' to '+b.maxZ+' mm';
    if(!b.plot)bounds.textContent+=' | Preview unavailable';
  }catch{if(request===previewRequest&&file===selected())bounds.textContent='Could not read job bounds.';}
};
deleteFile.onclick=async()=>{
  const file=selected();
  if(!canDelete||deleting||!file||!confirm('Permanently delete "'+file.value+'" from the CrowPanel SD card?'))return;
  deleting=true;
  updateDeleteButton();
  try{
    const response=await fetch('/jobs/delete',{method:'POST',headers:actionHeaders,
      body:new URLSearchParams({name:file.value})});
    if(!response.ok){deleteResult.textContent=await response.text();return;}
    if(file===selected()){
      ++previewRequest;
      document.getElementById('rotary-job').hidden=true;
      frame.hidden=frameNote.hidden=false;
      verifiedFile=null;
      preview=null;
      deferred=false;
      pendingPreview?.abort();
      startPoint.textContent='';
      delete loaded.dataset.result;
      toolpath.hidden=true;
      loaded.textContent='Select a file';
      stockEditor.hidden=true;
      bounds.textContent='';
      frame.disabled=true;
      run.disabled=true;
    }
    file.closest('li').remove();
    filterFiles();
    deleteResult.textContent='Deleted '+file.value+'.';
  }catch{deleteResult.textContent='Could not confirm deletion. Refresh the file list.';}
  finally{deleting=false;updateDeleteButton();}
};
frame.onclick=async()=>{
  const file=selected();
  if(!ready||!file||verifiedFile!==file)return;
  const prompt=simulator?'Draw the XY perimeter in the GRBL simulator?':
    'Confirm that the tool clears stock, clamps, and fixtures at the current Z along the route to work X0/Y0 and around the frame.';
  if(!confirm(prompt))return;
  frame.disabled=true;
  try{
    const r=await fetch('/jobs/frame',{method:'POST',headers:actionHeaders,body:new URLSearchParams({name:file.value,clearance:'confirmed'})});
    outcome.textContent=await r.text();
  }catch{outcome.textContent='Connection lost.';}
};
run.onclick=async()=>{
    const file=selected();
    if(!ready||!file)return;
    if((macrosOnly.checked && file.closest('li').hidden) ||
        (file.value.startsWith('Macro-') && !confirm('Run '+file.value+'? Check work zero, tool and clearance. This can move the machine.'))) {
      outcome.textContent='Start cancelled. Select a visible file to run.';
      return;
    }
    run.disabled=true;
    outcome.textContent='Checking entire file before start…';
    try{
      const r=await fetch('/jobs/run',{method:'POST',headers:actionHeaders,body:new URLSearchParams({name:file.value})});
      outcome.textContent=await r.text();
    }catch{outcome.textContent='Connection lost.';}
};
for(const control of document.querySelectorAll('[data-action]')){
  control.onclick=async()=>{
    try{
      const r=await fetch('/jobs/control',{method:'POST',headers:actionHeaders,body:new URLSearchParams({action:control.dataset.action})});
      if(!r.ok)outcome.textContent=await r.text();
    }catch{outcome.textContent='Connection lost.';}
  };
}
const jobState=document.querySelector('#job-state'), progress=document.querySelector('#job-progress');
const machineState=document.querySelector('#machine-state');
function showHome(s){
  const label=document.querySelector('#home-status');
  const home=s?.connected&&s.homing?s.homing:'Home unknown';
  if(label.dataset.home!==home)label.textContent=label.dataset.home=home;
  const detail=s?.connected?s.homingDetail||'Home All has not been confirmed.':'No current controller status.';
  label.title=detail;
  document.querySelector('#home-detail').textContent=detail;
}
const stateNames=['Idle','Run','Hold','Jog','Alarm','Door','Check','Home','Sleep','Offline'];
function showMachineState(name){
  if(machineState.textContent!==name)machineState.textContent=name;
  machineState.dataset.tone=name.toLowerCase();
}
const wcs=document.querySelector('#wcs'), setupResult=document.querySelector('#setup-result');
const probeStart=document.querySelector('#probe-start'), probeFeedback=document.querySelector('#probe-feedback');
const actionHeaders={'X-CrowPanel-Action':'1'};
// Serial transactions continue on the main loop even if the browser closes.
const panelTerminal=(()=>{
  const by=id=>document.getElementById('terminal-'+id);
  const input=by('line'),log=by('log'),send=by('send'),info=by('state');
  const keys=[...by('shortcuts').querySelectorAll('[data-query]')];
  const history=[];
  let pending=false,reason='Checking connection…',cursor=0,draft='';
  function append(line){
    log.textContent=(log.textContent+line+'\n').slice(-24000);
    log.scrollTop=log.scrollHeight;
  }
  function redraw(){
    send.disabled=pending||!!reason;
    for(const key of keys)key.disabled=send.disabled;
    info.textContent=pending?'Waiting for GRBL…':reason||'Ready';
  }
  function state(s){
    reason=!s?.connected?'GRBL offline.':!s.readOnly?'Requires the GRBL panel connection.':
      !s.motionEnabled?'Waiting for a fresh GRBL connection.':
      s.running||s.setupBusy||s.state==='starting'||!s.idle?'Wait for Idle.':'';
    redraw();
  }
  async function submit(raw){
    if(pending||reason)return;
    const command=raw.trim().toUpperCase();
    if(!command)return;
    if(!/^(?:\?|\$[$GI]|\$(0|[1-9]\d{0,2})=\d{1,8}(?:\.\d+)?)$/.test(command)){
      append('Use ?, $$, $G, $I or $number=value.');return;
    }
    const write=command.includes('=');
    if(write&&!confirm('Save '+command+' to GRBL? This changes the controller’s stored settings.'))return;
    pending=true;redraw();
    append('> '+command);
    if(history[history.length-1]!==command)history.push(command);
    if(history.length>25)history.shift();
    cursor=history.length;draft='';
    if(raw===input.value)input.value='';
    try{
      const r=await fetch('/jobs/terminal',{method:'POST',headers:actionHeaders,
        body:new URLSearchParams({command}),signal:AbortSignal.timeout(6000)});
      const token=await r.text();
      if(r.status!==202||!/^\d+$/.test(token)){append(token||'Command rejected.');return;}
      const until=Date.now()+7500;
      while(Date.now()<until){
        await new Promise(resolve=>setTimeout(resolve,180));
        const reply=await fetch('/jobs/terminal?ticket='+token,{cache:'no-store',signal:AbortSignal.timeout(3500)});
        if(reply.status===202)continue;
        if(!reply.ok)throw Error();
        append(await reply.text());
        return;
      }
      throw Error();
    }catch{append('Reply unavailable.'+(write?' Check $$ before retrying the write.':''));}
    finally{pending=false;redraw();}
  }
  by('form').onsubmit=e=>{e.preventDefault();submit(input.value)};
  for(const k of keys)k.onclick=()=>submit(k.dataset.query);
  by('clear').onclick=()=>{log.textContent=''};
  input.onkeydown=e=>{
    if(!['ArrowUp','ArrowDown'].includes(e.key))return;
    e.preventDefault();
    if(cursor===history.length)draft=input.value;
    cursor=Math.max(0,Math.min(history.length,cursor+(e.key==='ArrowUp'?-1:1)));
    input.value=history[cursor]??draft;
  };
  redraw();
  return {state};
})();

const nameInput=document.querySelector('#panel-name'),saveName=document.querySelector('#save-name');
const nameResult=document.querySelector('#name-result'),namePreview=document.querySelector('#name-preview');
let identity=null,savingName=false,nameBusy=true;
function previewName(){
  const name=nameInput.value.trim();
  const valid=/^[a-z0-9](?:[a-z0-9 -]*[a-z0-9])?$/i.test(name)&&name.length<=32;
  const changed=identity&&name!==identity.panelName;
  namePreview.hidden=!changed;
  namePreview.textContent=valid?'New address · http://'+name.toLowerCase().replace(/[ -]+/g,'-')+'.local/jobs':
    'Start and end with a letter or number. Leave off .local.';
  saveName.disabled=!identity||!valid||nameBusy||savingName||(!changed&&identity.mdnsActive);
  saveName.textContent=savingName?'Saving…':identity&&!changed&&!identity.mdnsActive?'Retry mDNS':'Save name';
}
function showIdentity(s,reset=false){
  if(s.ownerUpdates && !document.getElementById('owner-update')){
    const link=document.createElement('a');
    link.id='owner-update';link.href='/firmware';link.textContent='Firmware update';
    document.querySelector('a[href="/display"]').after(link);
  }
  if(!s.panelName)return;
  if(!reset&&identity&&s.panelName===identity.panelName&&s.panelIP===identity.panelIP&&s.mdnsActive===identity.mdnsActive){
    previewName();
    return;
  }
  if(reset||!identity||nameInput.value===identity.panelName)nameInput.value=s.panelName;
  identity=s;
  nameInput.disabled=savingName;
  document.querySelector('#panel-title').textContent=s.panelName;
  document.title=s.panelName+' · Jobs';
  for(const [id,host] of [['panel-link',s.panelHost+'.local'],['ip-link',s.panelIP]]){
    const link=document.getElementById(id);
    link.href=link.textContent='http://'+host+'/jobs';
  }
  if(!s.mdnsActive)nameResult.textContent='Name saved locally. mDNS unavailable. Use the direct IP or retry.';
  previewName();
}
nameInput.oninput=()=>{nameResult.textContent='';previewName();};
document.querySelector('#identity').onsubmit=async e=>{
  e.preventDefault();
  if(saveName.disabled)return;
  savingName=true;nameInput.disabled=true;previewName();
  try{
    const r=await fetch('/jobs/identity',{method:'POST',headers:actionHeaders,body:new URLSearchParams({name:nameInput.value.trim()})});
    if(!r.ok){nameResult.textContent=await r.text();return;}
    const saved=await r.json();
    nameResult.textContent=location.hostname.endsWith('.local')&&location.hostname!==saved.panelHost+'.local'?
      'Saved. Open the new local address above to continue.':'Saved. Allow a few seconds for discovery.';
    showIdentity(saved,true);
  }catch{nameResult.textContent='Could not confirm the name. Reopen the direct IP to check.';}
  finally{savingName=false;nameInput.disabled=false;previewName();}
};
const reconnect=document.querySelector('#reconnect'), reconnectResult=document.querySelector('#reconnect-result');
let reconnectPending=false, reconnectDeadline=0;
reconnect.onclick=async()=>{
  if(reconnect.disabled||reconnectPending||!confirm('Reconnect the CrowPanel to GRBL? A fresh Idle report can re-enable motion controls. Confirm the machine is stopped and clear. This does not home, unlock or resume a job.'))return;
  reconnect.disabled=reconnectPending=true;
  reconnectResult.textContent='Reconnecting to GRBL…';
  try{
    const r=await fetch('/jobs/setup',{method:'POST',headers:actionHeaders,
      body:new URLSearchParams({action:'reconnect',confirm:'reconnect'})});
    reconnectResult.textContent=await r.text();
    if(r.ok)reconnectDeadline=Date.now()+4500;
  }catch{reconnectResult.textContent='Reconnect not confirmed. Check the panel.';}
  finally{reconnectPending=false;}
};
const probeFields=Object.fromEntries(['feed','travel','retract','plate'].map(key=>[key,document.querySelector('#probe-'+key)]));
fetch('/jobs/probe').then(r=>r.json()).then(values=>{
  for(const [key,input] of Object.entries(probeFields)) if(!input.value)input.value=key==='plate'?values[key].toFixed(3):values[key];
}).catch(()=>{probeFeedback.textContent='Could not load probe defaults.';});
async function probe(action){
  const fields=new URLSearchParams({action});
  for(const [key,input] of Object.entries(probeFields))fields.set(key,input.value);
  try{
    const response=await fetch('/jobs/probe',{method:'POST',headers:actionHeaders,body:fields});
    probeFeedback.textContent=await response.text();
  }catch{probeFeedback.textContent='Connection lost.';}
}
probeStart.onclick=()=>probe('start');
document.querySelector('#probe-save').onclick=()=>probe('save');
// A is a single indexed increment. Never queue another click during a request.
const aJog=document.getElementById('a-jog'), aSteps=document.getElementById('step-a'),
      aFeed=document.getElementById('feed-a'), aHint=document.getElementById('a-limit');
let aProfile='',aSending=false;
function showRotaryJog(s){
  const a=s.aJog;
  aJog.hidden=!a;
  if(!a)return;
  document.getElementById('a-position').textContent=s.connected&&Number.isFinite(a.position)?
    ' · Machine '+a.position.toFixed(3)+'°':'';
  const signature=[a.list,a.step,a.feed,a.limit].join('|');
  if(signature!==aProfile){
    aProfile=signature;
    const choices=a.list.split(',').map(Number).filter(n=>n>=.001&&n<=90);
    aSteps.replaceChildren(...choices.map(n=>new Option(n+'°',String(n))));
    if(choices.length)aSteps.value=String(choices.reduce((p,v)=>Math.abs(v-a.step)<Math.abs(p-a.step)?v:p));
    aFeed.max=a.limit;
    aFeed.value=a.limit?Math.min(a.feed,a.limit):'';
  }
  aHint.textContent=a.limit?'One step per tap · 50–'+a.limit+'°/min (GRBL $113)'+
    (!a.ready?' · Waiting for stationary A, spindle off and pad disarmed.':''):'Waiting for the GRBL A feed limit ($113).';
}
async function setup(fields){
  try{
    const r=await fetch('/jobs/setup',{method:'POST',headers:actionHeaders,body:new URLSearchParams(fields)});
    setupResult.textContent=await r.text();
  }catch{setupResult.textContent='Connection lost.';}
}
wcs.onchange=()=>setup({action:'wcs',coordinate:wcs.value});
for(const b of document.querySelectorAll('button[data-setup]')){
  b.onclick=()=>{
    const {setup:action,axis='',direction='',directionY=''}=b.dataset;
    if(axis==='A'){
      if(aSending||b.disabled||!aSteps.value||!aFeed.reportValidity())return;
      aSending=true;
      for(const k of aJog.querySelectorAll('button'))k.disabled=true;
      setup({action,axis,direction,step:aSteps.value,feed:aFeed.value}).finally(()=>{aSending=false});
      return;
    }
    if(action==='work-origin'){
      const target=axis==='XY'?'X0 and Y0':axis+'0';
      const route=axis==='Z'?'at the current XY':'at the current Z';
      if(confirm('Move to work '+target+'? Confirm the tool clears stock and clamps along the move '+route+'.'))
        setup({action,axis,clearance:'confirmed'});
      return;
    }
    setup({action,axis,direction,directionY,step:document.querySelector(axis==='Z'?'#step-z':'#step').value});
  };
}
let historyRevision;
async function refreshJobColors(){
  const response=await fetch('/jobs',{cache:'no-store'});
  if(!response.ok)throw Error('Could not refresh file outcomes');
  const updated=new DOMParser().parseFromString(await response.text(),'text/html');
  const outcomes=new Map(Array.from(updated.querySelectorAll('#file-list li'), row=>[
    row.querySelector('input').value,row.querySelector('.job-name')
  ]));
  for(const row of files.children){
    const next=outcomes.get(row.querySelector('input').value), label=row.querySelector('.job-name');
    if(next&&label){label.dataset.result=next.dataset.result;label.title=next.title;}
  }
}
const monitor=document.querySelector('#monitor'),runMap=document.querySelector('#run-map');
let lastPlot=null,runPlot=null;
try{
  const saved=JSON.parse(sessionStorage.getItem('crowpanel.preview'));
  if(saved)lastPlot={...saved,plot:decodePlot(saved.plot)};
}catch{}
function duration(seconds){
  return [Math.floor(seconds/3600),Math.floor(seconds/60)%60,Math.floor(seconds)%60]
    .map(n=>String(n).padStart(2,'0')).join(':');
}
function showRun(s){
  monitor.hidden=!(s.running&&s.connected);
  if(monitor.hidden){runPlot=null;return;}
  const held=s.state==='held'||s.machineState===2;
  const modeled=s.planned>=0, left=s.remaining;
  const put=(key,value)=>document.querySelector('#run-'+key).textContent=value;
  document.querySelector('#run-basis').firstChild.nodeValue=modeled?'Est. progress':'File accepted';
  put('percent',progress.value.toFixed(1)+'%');
  put('clock',duration((s.activeMs||0)/1000));
  put('left',held?'Paused':left?'~'+duration(left):s.state==='draining'?'Finishing':'—');
  put('end',!held&&left?new Date(Date.now()+1000*left).toLocaleTimeString([],{hour:'numeric',minute:'2-digit'}):'—');
  put('position',s.wcs+' · '+s.work.map((v,i)=>'XYZ'[i]+' '+v.toFixed(3)).join('   ')+
    ' mm · Feed '+s.feed+' mm/min · Override '+(s.feedOverride??'—')+'%');
  put('detail',(modeled?(s.repeat?'Last run + live pace':'Path model + live pace')+' · '+s.percent.toFixed(1)+'% file accepted':'No timing profile')+
    ' · Paused '+duration((s.pausedMs||0)/1000));
  if(!s.activeKey||runPlot?.key!==s.activeKey)runPlot=s.activeKey&&lastPlot?.key===s.activeKey?lastPlot:null;
  runMap.hidden=!runPlot;
  if(runPlot){
    const {plot,wcs}=runPlot;
    if(runMap.width!==plot.width||runMap.height!==plot.height){runMap.width=plot.width;runMap.height=plot.height;}
    renderToolpath(s,plot,runMap,wcs);
  }
}
async function poll(){
  try{
    const r=await fetch('/jobs/state',{cache:'no-store'});
    if(!r.ok)throw Error('Status unavailable');
    const s=await r.json();
    panelTerminal.state(s);
    activeWcs=s.connected?s.wcs:null;
    busy=s.running||s.setupBusy||s.state==='starting';
    const rotaryDialog=document.getElementById('rotary-view');
    document.getElementById('rot-demo').disabled=busy;
    if(busy && rotaryDialog?.open)rotaryDialog.close();
    nameBusy=busy||(s.connected&&!s.idle);
    if(!savingName)showIdentity(s);
    if(reconnectDeadline&&(s.motionEnabled||Date.now()>=reconnectDeadline)){
      reconnectDeadline=0;
      reconnectResult.textContent=s.motionEnabled?'':'Motion remains disabled. Check GRBL, spindle and inputs before retrying.';
    }
    reconnect.hidden=!s.readOnly||s.motionEnabled;
    reconnect.disabled=!s.canReconnect||busy||reconnectPending||!!reconnectDeadline;
    if(s.motionEnabled)reconnectResult.textContent='';
    canDelete=!busy&&(!s.connected||s.idle);
    if(!busy&&deferred&&selected())files.onchange();
    updateDeleteButton();
    renderToolpath(s);
    if(historyRevision!==s.historyRevision){
      if(historyRevision!==undefined&&s.historyRevision!==historyRevision+1){
        refreshJobColors().then(describeFile).catch(()=>{historyWarning.textContent='Reload to refresh run history.';});
      }
      historyRevision=s.historyRevision;
      for(const label of files.querySelectorAll('.job-name')){
        if(!s.historyKey||label.dataset.key!==s.historyKey)continue;
        label.dataset.result=s.historyResult;
        label.title=s.historyResult==='G'?'Completed':'Interrupted or failed';
      }
      historyWarning.textContent=s.historySaved===false?'Last run result could not be verified on SD.':'';
      if(sort.value==='result')sortFiles();else describeFile();
    }
    jobState.textContent=s.readOnly?(s.connected?(s.motionEnabled?'Genmitsu J11 · '+s.state:'Genmitsu J11 · motion disabled'):
      'Waiting for Genmitsu on J11 · '+s.serialRxBytes+' bytes received'):
      (s.connected?'GRBL simulator: '+s.state:'GRBL simulator disconnected');
    if(s.running&&s.activeFile)jobState.textContent+=' · '+s.activeFile;
    progress.value=s.state==='complete'?100:s.running?(s.planned>=0?s.planned:s.percent):0;
    showRun(s);
    wcs.value=s.wcs;
    showMachineState(s.connected?(stateNames[s.machineState]||'Unknown'):'Offline');
    showHome(s);
    const telemetry={wcs:s.wcs,feed:s.feed,spindle:s.spindle,modes:[s.motionMode,s.distanceMode,s.units].join(' '),
      coolant:s.coolant,inputs:[...s.limits.map((active,i)=>active?'XYZ'[i]:null),s.probeTriggered?'Probe':null].filter(Boolean).join(', ')||'None'};
    for(const [key,value] of Object.entries(telemetry))document.querySelector('#status-'+key).textContent=s.connected?value:'—';
    for(const key of ['machine','work']){
      document.querySelectorAll('[data-pos="'+key+'"]').forEach((field,i)=>{
        field.textContent=s.connected?s[key][i].toFixed(3):'—';
      });
    }
    const setupReady=s.connected&&(!s.readOnly||s.motionEnabled)&&!busy&&s.idle;
    showRotaryJog(s);
    ready=setupReady&&!s.probeTriggered;
    simulator=!s.readOnly;
    frameNote.textContent=simulator?'':'Draw Frame uses the Genmitsu machine coordinates. Confirm tool clearance at the current Z.';
    frame.disabled=!ready||!verifiedFile||verifiedFile!==selected();
    probeStart.disabled=!setupReady||s.probeTriggered;
    document.querySelector('#probe-state').textContent=s.connected?
      (s.probeTriggered?'Plate triggered · ':'Plate released · ')+s.probeResult:'GRBL disconnected';
    run.disabled=!ready||!selected()||(macrosOnly.checked && selected().closest("li").hidden);
    fileTools();
    if(s.fileError)jobState.textContent+=' · '+s.fileError;
    for(const b of document.querySelectorAll('[data-setup]')){
      if(b.dataset.setup==='stop'){
        b.hidden=!s.readOnly;b.disabled=!s.motionEnabled&&!s.setupBusy;
      }else if(b.dataset.axis==='A'){
        b.disabled=!setupReady||!s.aJog?.ready||!s.aJog.limit||!aSteps.value||aSending;
      }else if(b.dataset.setup==='work-origin'){
        b.disabled=!ready||s.spindle!==0;
      }else {
        b.disabled=!setupReady&&!(b.dataset.setup==='home'&&s.readOnly&&s.motionEnabled&&!s.setupBusy);
      }
    }
    for(const b of document.querySelectorAll('[data-action]')){
      b.disabled=!s.connected||!({
        hold:s.state==='running'||s.state==='draining',resume:s.state==='held',cancel:s.running
      })[b.dataset.action];
    }
  }catch{
    panelTerminal.state(null);
    canDelete=false;
    updateDeleteButton();
    monitor.hidden=true;
    progress.value=0;
    document.getElementById('rotary-job').disabled=checkJob.disabled=downloadJob.disabled=true;
    document.getElementById('rot-demo').disabled=true;
    jobState.textContent='Connection lost.';
    nameBusy=true;previewName();
    reconnect.disabled=true;
    renderToolpath();
    showMachineState('Offline');
    showHome(null);
    document.querySelectorAll('.telemetry dd').forEach(field=>{field.textContent='—';});
    ready=false;
    run.disabled=true;
    frame.disabled=true;
    for(const control of document.querySelectorAll('[data-setup],[data-action]'))control.disabled=true;
    probeStart.disabled=true;
    document.querySelectorAll('[data-pos]').forEach(field=>{field.textContent='—';});
  }
  finally{setTimeout(poll,600);}
}
poll();
const diagnostics=document.querySelector('#diagnostics'), diagnosticReport=document.querySelector('#diagnostic-report');
async function pollDiagnostics(){
  if(!diagnostics.open)return;
  try{
    const response=await fetch('/jobs/diagnostics',{cache:'no-store'});
    if(!response.ok)throw Error();
    const d=await response.json();
    diagnosticReport.textContent=[
      d.transport,
      'GRBL link: '+(d.connected?'connected':'waiting for status')+(d.motionEnabled?' · motion enabled':''),
      'Serial bytes: '+d.rxBytes+' received'+(d.readOnly?' / '+d.txBytes+' sent':''),
      ...(d.stream?[
        'Sender: '+(d.stream.buffered?'buffered motion ('+d.stream.windowBytes+' byte window)':'single line'),
        'Lines: '+d.stream.sentLines+' sent / '+d.stream.ackLines+' acknowledged',
        'Awaiting replies: '+d.stream.pendingLines+' lines / '+d.stream.pendingBytes+' bytes',
        'Peak outstanding: '+d.stream.peakLines+' lines / '+d.stream.peakBytes+' bytes',
        'Longest acknowledgment: '+d.stream.maxAckMs+' ms · longest sender gap: '+d.stream.maxTickGapMs+' ms',
        'Run to Idle during streaming: '+d.stream.runToIdle+' ('+d.stream.runToIdleWithoutPendingAck+' with no pending replies)',
        'Status samples during streaming: '+d.stream.runReports+' Run / '+d.stream.idleReports+' Idle',
        ...(d.stream.errorLine?['Sender error at line '+d.stream.errorLine]:[])
      ]:[]),
      ...(d.jobError?['Job error: '+d.jobError]:[]),
      ...(d.readOnly?[
        'Status reports: '+d.statusReports,
        'Status timeouts: '+d.statusTimeouts+' · longest service gap: '+d.maxServiceGapMs+' ms',
        'Last received byte: '+(d.lastByteAgeMs===undefined?'none':d.lastByteAgeMs+' ms ago'),
        'Recent RX (hex): '+(d.recentRxHex||'none'),
        'Latest status: '+(d.lastStatus||'none'),
        'Latest other reply: '+(d.lastReply||'none'),
        'Latest GRBL error: '+(d.lastError||'none'),
        'Setup result: '+(d.setupResult||'none'),
        'GRBL version reply: '+(d.versionReply||'none'),
        'Inputs: '+(d.inputs?Object.entries(d.inputs).map(([name,on])=>name+' '+(on?'active':'clear')).join(' · '):'unavailable'),
        'Settings ('+d.settingsState+'): '+(Object.entries(d.settings||{}).map(([key,value])=>'$'+key+'='+value).join(' · ')||'none')
      ]:[]),
      'SD card: '+(d.sdMounted?'mounted':'unavailable'),
      'Wi-Fi signal: '+d.wifiRssiDbm+' dBm · uptime: '+d.uptimeSeconds+' s',
      'Display: '+d.displayPower+' · deep sleep: '+(d.deepSleepSeconds?d.deepSleepSeconds+' s':'disabled'),
      'ESP reset reason: '+d.resetReason
    ].join('\n');
  }catch{diagnosticReport.textContent='Could not read diagnostics.';}
  if(diagnostics.open)setTimeout(pollDiagnostics,1500);
}
diagnostics.ontoggle=()=>{if(diagnostics.open)pollDiagnostics();};
</script>)html");
        static constexpr char rotaryPage[] =
#include "rotary_preview.h"
        ;
        server.sendContent(rotaryPage, sizeof(rotaryPage)-1);
        server.sendContent("</html>");
        server.sendContent("");
    });
    server.on("/jobs/upload", HTTP_POST, [&server] {
        incoming.close();
        if (result == 202) {
            File check = SD.open(staging, FILE_READ);
            const bool complete = check && check.size() == written;
            check.close();
            result = complete && SD.rename(staging, target) ? 201 : 507;
        }
        if (result == 201) {
            const String uploaded = server.arg("uploaded");
            char *end = nullptr;
            const long long seconds = strtoll(uploaded.c_str(), &end, 10);
            if (uploaded.length() == 10 && *end == '\0' && seconds >= 1577836800 && seconds < 4102444800LL) {
                const time_t timestamp = static_cast<time_t>(seconds);
                const struct utimbuf times = {timestamp, timestamp};
                utime(("/sd" + target).c_str(), &times);
            }
            UITabFiles::requestRefresh();
        }
        const char *message = result == 201 ? "Saved to Display SD." :
                              result == 409 ? "Job active or filename already exists." :
                              result == 413 ? "File exceeds 16 MiB." :
                              result == 507 ? "Could not write to Display SD." :
                              "Choose one complete G-code file with a valid filename.";
        server.send(result, "text/plain", message);
        finishClient();
    }, [&server] {
        HTTPUpload &part = server.upload();
        switch (part.status) {
            case UPLOAD_FILE_START:
                if (receivedPart || part.name != "job") {
                    incoming.close();
                    result = 400;
                    return;
                }
                receivedPart = true;
                if (!validName(part.filename)) return;
                target = "/" + part.filename;
                if (FluidNCClient::getStatus().is_sd_printing || SD.exists(target)) {
                    result = 409;
                    return;
                }
                incoming = SD.open(staging, FILE_WRITE);
                result = incoming ? 202 : 507;
                break;
            case UPLOAD_FILE_WRITE:
                if (result != 202) break;
                if (part.currentSize > maxBytes - written) {
                    result = 413;
                    break;
                }
                if (incoming.write(part.buf, part.currentSize) != part.currentSize) result = 507;
                else written += part.currentSize;
                break;
            case UPLOAD_FILE_END:
                if (result == 202 && (!written || written != part.totalSize)) result = 400;
                incoming.close();
                break;
            case UPLOAD_FILE_ABORTED:
                finishClient();
                break;
        }
    });
}

