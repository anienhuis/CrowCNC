#include "network/pendant.h"
#include "network/panel_actions.h"
#include "network/fluidnc_client.h"
#include "network/grbl_job.h"
#include "network/grbl_terminal.h"
#include "network/grbl_reconnect.h"
#include "network/job_history.h"
#include "network/job_check.h"
#include "network/grbl_homing.h"
#include "network/gcode_bounds.h"
#include "network/frame_travel.h"
#include "network/xmodem_sender.h"
#include "ui/ui_common.h"
#include "ui/tabs/control/ui_tab_control_joystick.h"
#include "ui/tabs/control/ui_tab_control_probe.h"
#include "config.h"
#include "debug_log.h"
#include <Preferences.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <SD.h>
#include <cmath>
#include <ArduinoJson.h>
// Both serial modes use UART0 (GPIO43 TX / GPIO44 RX), which is also the debug
// console (`Serial`):
// - "UART": FluidNC wired to the board's UART0 header, which can also supply
//   the display's 5 V.
// - "USB CDC": UART0 routed through the on-board CH340 USB-UART bridge to the
//   USB-C jack. FluidNC's USB host sees the CH340 as a USB CDC ACM device. The
//   ESP32-S3's native USB peripheral (GPIO19/20) is NOT connected to the USB-C
//   jack on this board, so this uses Serial rather than the USBCDC class.
//
// While either is active, the link uses its own HardwareSerial object on UART0
// and `Serial` (the debug console) stays stopped, so Serial.print() debug calls
// do nothing. The global `g_serialMuted` flag (declared in debug_log.h) also
// silences the LOG_* macros, and stopUart0Logging() the core/IDF logging.
static HardwareSerial fluidncUart(0);
static HardwareSerial genmitsuUart(1);
namespace {
uint32_t commissioningTx = 0;
uint32_t commissioningReports = 0;
uint32_t commissioningLastStatus = 0;
uint32_t lastServiceMs = 0, largestServiceGapMs = 0, timeoutGapMs = 0, timeoutAgeMs = 0, timeoutCount = 0;
bool commissioningMotion = false;
GrblReconnect webReconnect;
GrblHoming homeStatus;
Preferences homeStore;
HomeSnapshot savedHome{};
bool homeStoreReady = false, haveSnapshot = false, checkBootHome = false;

void forgetHome() {
    checkBootHome = false;
    if (haveSnapshot && homeStore.remove("idle")) haveSnapshot = false;
}

void trackHome(const char *line) {
    if (!homeStoreReady || (!checkBootHome && !homeStatus.known())) return;
    if (checkBootHome && strncmp(line, "<Idle|", 6)) {
        forgetHome();
        return;
    }
    HomeSnapshot now{};
    if (!now.read(line)) return;
    if (checkBootHome) {
        checkBootHome = false;
        if (savedHome.matches(now)) homeStatus.previous();
        else forgetHome();
    }
    if (!homeStatus.known() || (haveSnapshot && savedHome.matches(now))) return;
    if (homeStore.putBytes("idle", &now, sizeof(now)) == sizeof(now)) {
        savedHome = now;
        haveSnapshot = true;
    }
}
const char *commissioningResult = "No setup command yet";
uint32_t commissioningLastByte = 0;
uint8_t commissioningBytes[32] = {};
char commissioningReply[128] = {};
char commissioningError[128] = {};
char commissioningStatus[256] = {};
char commissioningVersion[96] = {};
constexpr int commissioningSettingIds[] = {3, 5, 6, 10, 13, 20, 21, 22, 23, 24, 25, 26, 27, 103, 113, 123, 130, 131, 132, 133};
float commissioningSettings[sizeof(commissioningSettingIds) / sizeof(int)];
bool commissioningSettingSeen[sizeof(commissioningSettingIds) / sizeof(int)];
uint32_t commissioningSettingsRequested = 0;
bool commissioningSettingsComplete = false;
bool frameOffsetSeen = false;

bool isFeedOrRapidOverride(const char *command) {
    const auto value = static_cast<uint8_t>(command[0]);
    return value >= 0x90 && value <= 0x97 && command[1] == '\0';
}
uint32_t frameOffsetMs = 0;
float frameStartX = 0, frameStartY = 0, frameStartZ = 0;
float frameOffsetX = 0, frameOffsetY = 0;

bool verifiedFrameSettings() {
    if (!commissioningSettingsComplete) return false;
    for (size_t i = 0; i < sizeof(commissioningSettingIds) / sizeof(int); ++i) {
        switch (commissioningSettingIds[i]) {
            case 13:
                if (!commissioningSettingSeen[i] || commissioningSettings[i] != 0) return false;
                break;
            case 22:
                if (!commissioningSettingSeen[i] || commissioningSettings[i] != 1) return false;
                break;
            case 23:
                if (!commissioningSettingSeen[i] || commissioningSettings[i] != 3) return false;
                break;
            case 130: case 131:
                if (!commissioningSettingSeen[i] || commissioningSettings[i] != 400) return false;
                break;
        }
    }
    return true;
}
}
//
// Currently-active serial stream (set on connect, used by all read/write paths).
// nullptr means no serial connection is active (WebSocket mode or disconnected).
static Stream*       activeStream  = nullptr;

namespace {
class DisplaySdGrblIO final : public GrblJob::IO {
public:
    File file;
    String historyPath;
    JobCheck check;
    String source;
    mutable char lastReadError[256] = {};
    const char *readError() const override {
        strlcpy(lastReadError, check.error[0] ? check.error : "Could not read G-code line", sizeof(lastReadError));
        return lastReadError;
    }
    bool uninterrupted = false;
    static constexpr unsigned frameLineCount = 7;
    char frame[frameLineCount][72] = {};
    unsigned frameLine = 0;
    uint32_t frameDrainTimeout = GrblJob::defaultDrainTimeout;

    uint32_t fileBytes = 0;
    uint32_t size() { return frame[0][0] ? frameLineCount : fileBytes; }

    GrblJob::Read readLine(char *line, unsigned capacity, uint32_t &position) override {
        if (frame[0][0]) {
            if (frameLine == frameLineCount) return GrblJob::Read::end;
            if (strlcpy(line, frame[frameLine], capacity) >= capacity) return GrblJob::Read::error;
            position = ++frameLine;
            return GrblJob::Read::line;
        }
        if (!file) {
            check.reject(source.c_str(), "SD file unavailable");
            return GrblJob::Read::error;
        }
        if (check.offset == fileBytes) return GrblJob::Read::end;
        unsigned length = 0;
        while (check.offset < fileBytes) {
            const int byte = file.read();
            if (!check.accept(byte, source.c_str())) return GrblJob::Read::error;
            if (byte == '\n') break;
            if (byte == '\r') continue;
            if (length + 1 >= capacity) {
                check.reject(source.c_str(), "Sender buffer exhausted");
                return GrblJob::Read::error;
            }
            line[length++] = static_cast<char>(byte);
        }
        line[length] = '\0';
        position = check.offset;
        return GrblJob::Read::line;
    }

    bool write(const char *data) override {
        if (data[0] == '\x18') homeStatus.invalidate("Controller reset requested. Verify homing.");
        if (!activeStream || (FluidNCClient::isGrblCommissioning() && !FluidNCClient::commissioningMotionEnabled()))
            return false;
        const size_t sent = activeStream->print(data);
        if (FluidNCClient::isGrblCommissioning()) commissioningTx += sent;
        return sent == strlen(data);
    }

    void faultHold() override {
        if (activeStream) activeStream->write(static_cast<uint8_t>('!'));
    }
    void close() override;
};

DisplaySdGrblIO localIO;
GrblJob localJob(localIO);

void DisplaySdGrblIO::close() {
    file.close();
    if (historyPath.length()) {
        JobHistory::run.tick(millis(), false);
        const bool complete = uninterrupted && localJob.status() == GrblJob::State::complete;
        JobHistory::finish(historyPath, complete ? JobHistory::completed : JobHistory::interrupted);
        JobHistory::activeKey = "";
        historyPath = "";
    }
    uninterrupted = false;
    frame[0][0] = '\0';
    frameLine = 0;
    frameDrainTimeout = GrblJob::defaultDrainTimeout;
}
String localPath;
bool syncingStart = false;
bool sawBuildInfo = false;
enum class StartStatus { barrier, request, waiting };
StartStatus startStatus = StartStatus::barrier;
uint32_t syncDeadline = 0;
bool cancelledHold = false;
enum class SetupReply { none, barrier, drainBarrier, jogReady, rotaryStatus, originStatus, command, parser, status, probeCheck, probeSettings, probe, probePosition, offset, retract, restore };
SetupReply setupReply = SetupReply::none;
GrblTerminal terminal;
enum class Stick { none, touch, pad };
Stick owner = Stick::none;
Stick rejectedStick = Stick::none;
uint32_t lastInput = 0;
JogPacer jogPacer;
bool padDraining=false;
const char *lastPadStop="None";
uint32_t lastPadGap=0, lastPadStageMs=0, lastPadReadMs=0;
const char *lastPadStage="None";
char padStopStatus[sizeof(commissioningStatus)]={};
bool stickAllowed(const FluidNCStatus &s) {
    return FluidNCClient::commissioningMotionEnabled() && millis()-commissioningLastStatus < 600 &&
        s.isIdle() && !s.pin_probe && !s.pin_limit_x && !s.pin_limit_y && !s.pin_limit_z &&
        !s.spindle_speed && !strcmp(s.modal_spindle,"M5") &&
        !strncmp(commissioningStatus,"<Idle|",6) && strchr(commissioningStatus,'>') &&
        (strstr(commissioningStatus,"|FS:0,0|") || strstr(commissioningStatus,"|FS:0,0>")) &&
        !strstr(commissioningStatus,"|Pn:");
}
bool setupRotary = false;
float rotaryStart[4];
uint32_t rotaryTimeoutMs = 0;
bool rotaryReady(const FluidNCStatus &s, const char *report, float (&position)[4]) {
    return UICommon::isAAxisEnabled() && !UITabControlJoystick::padArmed() &&
        owner==Stick::none && stickAllowed(s) && PanelActions::rotaryPosition(report,position);
}
bool setupWorkOrigin = false;
bool verifyCoordinate = false;
float originStart[3], originOffset[3];
String pendingSetupLine;
bool sawSetupBuildInfo = false;
bool refreshSetupWcs = false;
uint32_t setupDeadline = 0;
bool probing = false;
bool probeContact = false;
bool probeReportReceived = false;
bool probeOffsetSaved = false;
int probeWcs = 0;
float probeThickness = 0;
float probeRetract = 0;
float probeFeed = 0;
float probeTriggerZ = 0;
bool probeMetricReport = false;
const char *probeResult = "Ready";

bool stageLocalGrblJob() {
    if (!localIO.write("$I\n")) {
        localIO.close();
        return false;
    }
    syncingStart = true;
    sawBuildInfo = false;
    startStatus = StartStatus::barrier;
    syncDeadline = millis() + 4000;
    return true;
}

bool sendSetupLine(SetupReply reply, const char *command) {
    if (localIO.write(command)) {
        if (reply == SetupReply::command && owner != Stick::none) {
            if (owner==Stick::pad) jogPacer.sentPad(millis());
            else jogPacer.sent(millis());
            setupDeadline=millis()+1500;
        } else if (reply == SetupReply::command) homeStatus.commandSent(command, setupDeadline);
        setupReply = reply;
        return true;
    }
    if (homeStatus.pending() || !strcmp(command, "$H\n")) homeStatus.invalidate("Home All communication failed.");
    if (owner != Stick::none) rejectedStick = owner;
    if (FluidNCClient::isGrblCommissioning()) commissioningResult = "Serial write failed";
    if (probing) probeResult = "Serial write failed";
    probing = false;
    owner = Stick::none;
    setupReply = SetupReply::none;
    return false;
}
}

using namespace websockets;

// Static member initialization
WebsocketsClient FluidNCClient::webSocket;
FluidNCStatus FluidNCClient::currentStatus;
MachineConfig FluidNCClient::currentConfig;
String FluidNCClient::resolvedIP = "";
uint32_t FluidNCClient::lastStatusRequestMs = 0;
bool FluidNCClient::initialized = false;
FluidNCMessageCallback FluidNCClient::messageCallback = nullptr;
FluidNCMessageCallback FluidNCClient::terminalCallback = nullptr;
bool FluidNCClient::autoReportingEnabled = false;
bool FluidNCClient::autoReportingAttempted = false;
uint32_t FluidNCClient::lastPollingMs = 0;
uint32_t FluidNCClient::lastGCodePollMs = 0;
uint32_t FluidNCClient::lastAutoReportAttemptMs = 0;
bool FluidNCClient::everConnectedSuccessfully = false;
bool FluidNCClient::isHandlingDisconnect = false;
ConnectionType FluidNCClient::activeSerialMode = CONN_WIFI;  // CONN_WIFI = "no serial active"
char FluidNCClient::uartRxBuffer[512] = {};
uint16_t FluidNCClient::uartRxPos = 0;
uint32_t FluidNCClient::uartBytesReceived = 0;

// Wired (UART / USB CDC) link check. A serial link has no disconnect event, and
// FluidNC's auto-report only sends on change, so an idle machine can be silent.
// After LINK_IDLE_MS without any received byte, send a '?' (realtime: FluidNC
// answers at once in any state, with no "ok"); no answer within
// LINK_PROBE_TIMEOUT_MS means the link is gone (cable unplugged, FluidNC
// restarted or crashed). While lost, keep probing; any reply restores it.
static const uint32_t LINK_IDLE_MS = 30000;
static const uint32_t LINK_PROBE_TIMEOUT_MS = 5000;
static uint32_t serialLastRxMs = 0;
static uint32_t serialProbeSentMs = 0;  // 0: no probe outstanding
static bool serialLinkLost = false;

XModemTransferState FluidNCClient::xmodemTransferState = {};
bool FluidNCClient::isXModemTransfer = false;
TaskHandle_t FluidNCClient::xmodemTaskHandle = nullptr;
String FluidNCClient::rxLineBuffer = "";
uint32_t FluidNCClient::rxLineBufferMs = 0;
bool FluidNCClient::espnowLinkUp = false;

EspNowLink& FluidNCClient::espnowLink() {
    static EspNowLink link(espnowPlatformRadio());
    return link;
}

// A partial line with no '\n' after this long is handled as-is, in case a
// firmware version sends binary frames without line endings
static const uint32_t RX_PARTIAL_LINE_TIMEOUT_MS = 100;
// Guard against unbounded growth if a '\n' never arrives
static const size_t RX_LINE_BUFFER_MAX = 32768;

void FluidNCClient::init() {
    if (initialized) return;
    
    LOG_PRINTLN("[FluidNC] Initializing client");
    initialized = true;
}

bool FluidNCClient::connect(const MachineConfig &config) {
    if (!initialized) {
        LOG_PRINTLN("[FluidNC] Error: Client not initialized");
        return false;
    }
    if (isClassicGrbl() && config.connection_type != CONN_USB_CDC) return false;
    
    // Store config
    currentConfig = config;
    if (isClassicGrbl()) {
        homeStatus = GrblHoming{};
        if (isGrblCommissioning()) {
            homeStatus.onForget(forgetHome);
            if (!homeStoreReady && homeStore.begin("grbl-home", false)) {
                homeStoreReady = true;
                haveSnapshot = homeStore.getBytesLength("idle") == sizeof(savedHome) &&
                    homeStore.getBytes("idle", &savedHome, sizeof(savedHome)) == sizeof(savedHome);
                checkBootHome = haveSnapshot;
            } else forgetHome();
        }
    }

    if (isGrblCommissioning()) {
        commissioningTx = commissioningReports = commissioningLastByte = 0;
        webReconnect = GrblReconnect{};
        commissioningMotion = false;
        commissioningResult = "No setup command yet";
        commissioningLastStatus = 0;
        commissioningReply[0] = commissioningError[0] = commissioningStatus[0] = commissioningVersion[0] = '\0';
        commissioningSettingsRequested = 0;
        commissioningSettingsComplete = false;
        frameOffsetSeen = false;
        memset(commissioningSettingSeen, 0, sizeof(commissioningSettingSeen));
        genmitsuUart.setRxBufferSize(2048);
        // V1.5 J11 exposes these GPIOs directly, so UART stays independent of the SD mux.
        genmitsuUart.begin(115200, SERIAL_8N1, 2, 8);
        activeStream = &genmitsuUart;
        activeSerialMode = CONN_UART;
        uartRxPos = 0;
        uartBytesReceived = 0;
        serialLastRxMs = millis();
        serialProbeSentMs = 0;
        serialLinkLost = false;
        autoReportingEnabled = autoReportingAttempted = false;
        everConnectedSuccessfully = false;
        currentStatus = FluidNCStatus{};
        sendStartupCommands();
        return true;
    }
    
    if (config.connection_type == CONN_UART || config.connection_type == CONN_USB_CDC) {
        // Both modes are ESP32 UART0 (GPIO43 TX / GPIO44 RX), the debug console:
        // UART wires FluidNC to the board's UART0 header (which can also power
        // the display), USB CDC reaches it through the CH340 on the USB-C jack.
        // The baud rate must match FluidNC's uart for that channel (for USB CDC,
        // `uart3: usb_host: baud:`). Don't plug USB-C in while using the UART0
        // header: the CH340 drives the same RX pin.
        bool usb = config.connection_type == CONN_USB_CDC;
        uint32_t baud = (config.uart_baud_rate > 0) ? config.uart_baud_rate : 115200;

        // Pre-mute *before* touching Serial so any LOG_* call from a concurrent
        // task (or from Serial.end() / Serial.begin() internals) can't escape
        // onto the wire as garbage to FluidNC.
        LOG_PRINTF("[FluidNC] Connecting via %s at %u baud\n",
                   usb ? "USB CDC (UART0 / on-board USB-UART bridge)" : "UART0 header (TX=43, RX=44)",
                   (unsigned)baud);
        LOG_PRINTLN("[FluidNC] NOTE: Serial debug output is suppressed until disconnect");
        Serial.flush();
        delay(50);          // Let the last debug bytes drain physically
        g_serialMuted = true;
        stopUart0Logging();

        // Stop the debug console and re-open UART0 for FluidNC through its own
        // object. With `Serial` stopped, the hundreds of Serial.print() debug
        // calls across the firmware do nothing instead of reaching FluidNC as
        // commands. The larger RX buffer keeps back-to-back status reports +
        // WCO + GCode state from overflowing the default 256-byte ring.
        Serial.end();
        delay(100);          // Brief gap so FluidNC's USB host sees a clean re-enumeration
        fluidncUart.setRxBufferSize(2048);
        fluidncUart.begin(baud);

        activeSerialMode = config.connection_type;
        uartRxPos = 0;
        autoReportingEnabled = false;
        autoReportingAttempted = false;
        everConnectedSuccessfully = false;
        uartBytesReceived = 0;
        serialLastRxMs = millis();
        serialProbeSentMs = 0;
        serialLinkLost = false;
        activeStream = &fluidncUart;

        // FluidNC's USB host typically needs ~500-1500 ms to enumerate the CH340
        // and mount its CDC endpoint. Sending commands before that is just throwing
        // bytes into a void. Wait for the link to settle, drain any startup garbage
        // (the CH340 emits a break on open and FluidNC echoes a welcome banner),
        // then send the report-interval request. The auto-report attempt timer
        // doesn't start until after this settle, so the 2 s fallback-polling timeout
        // is measured from a meaningful baseline. A direct UART only needs a
        // moment to drain whatever FluidNC was already sending.
        uint32_t settleEnd = millis() + (usb ? 1500 : 200);
        while (millis() < settleEnd) {
            while (fluidncUart.available()) {
                (void)fluidncUart.read();
                uartBytesReceived++;
            }
            delay(10);
        }

        // Send a soft "are you there" then enable auto-reporting. If FluidNC
        // missed the first $Report/Interval (still mid-mount), we'll resend
        // it from loop() on a state change or via fallback polling.
        fluidncUart.print("\n");                       // Flush any partial line
        sendStartupCommands();
        lastPollingMs = millis() - 1000;
        lastGCodePollMs = millis() - 10000;
        currentStatus.is_connected = false;
        return true;
    }

    activeStream = nullptr;

    if (config.connection_type == CONN_ESPNOW) {
        activeSerialMode = CONN_ESPNOW;
        autoReportingEnabled = false;
        autoReportingAttempted = false;
        everConnectedSuccessfully = false;
        espnowLinkUp = false;
        rxLineBuffer = "";
        currentStatus.is_connected = false;
        if (!espnowIsPaired(config.espnow_pairing)) {
            LOG_PRINTLN("[FluidNC] ESP-NOW machine has not been paired with FluidNC");
            return false;
        }
        EspNowLink& link = espnowLink();
        if (!link.begin()) {
            return false;
        }
        // The link searches for FluidNC; loop() finishes the connection
        LOG_PRINTF("[FluidNC] Connecting to %s over ESP-NOW\n", config.espnow_pairing.hostname);
        link.setPairing(config.espnow_pairing);
        return true;
    }

    // Reset serial-mode flag for WebSocket connections
    activeSerialMode = CONN_WIFI;

    // Check WiFi connection first
    if (WiFi.status() != WL_CONNECTED) {
        LOG_PRINTLN("[FluidNC] Error: WiFi not connected");
        return false;
    }
    
    LOG_PRINTF("[FluidNC] Connecting to %s:%d via WebSocket\n", 
                  config.fluidnc_url, config.websocket_port);
    
    // Resolve hostname if needed (mDNS support)
    String resolvedHost = String(config.fluidnc_url);
    IPAddress serverIP;
    if (resolvedHost.indexOf('.') == -1 || resolvedHost.endsWith(".local")) {
        // It's a hostname or mDNS name, try to resolve it
        LOG_PRINTF("[FluidNC] Resolving hostname: %s\n", resolvedHost.c_str());
        
        // Try resolving with retries (mDNS can be slow to respond)
        bool resolved = false;
        for (int attempt = 0; attempt < 5 && !resolved; attempt++) {
            if (attempt > 0) {
                LOG_PRINTF("[FluidNC] Retry attempt %d/5...\n", attempt + 1);
                delay(1000);  // Longer delay between retries for mDNS
            }
            
            if (resolvedHost.endsWith(".local")) {
                // Use MDNS.queryHost() for .local hostnames (strip the .local suffix)
                String hostname = resolvedHost.substring(0, resolvedHost.length() - 6);
                LOG_PRINTF("[FluidNC] Using mDNS query for: %s\n", hostname.c_str());
                serverIP = MDNS.queryHost(hostname);
            } else {
                // Use standard DNS for non-.local hostnames
                WiFi.hostByName(resolvedHost.c_str(), serverIP);
            }
            
            // Validate that we got a real IP address (not 0.0.0.0)
            if (serverIP != IPAddress(0, 0, 0, 0)) {
                LOG_PRINTF("[FluidNC] Resolved on attempt %d to IP: %s\n", attempt + 1, serverIP.toString().c_str());
                resolved = true;
            } else {
                LOG_PRINTF("[FluidNC] Attempt %d returned invalid IP (0.0.0.0)\n", attempt + 1);
            }
        }
        
        if (!resolved) {
            LOG_PRINTF("[FluidNC] Failed to resolve hostname: %s after 5 attempts\n", resolvedHost.c_str());
            LOG_PRINTLN("[FluidNC] Tip: Try using the IP address instead, or check that mDNS is working on your network");
            return false;
        }
        resolvedHost = serverIP.toString();
        LOG_PRINTF("[FluidNC] Using resolved IP: %s\n", resolvedHost.c_str());
    }
    
    // Cache the resolved IP so other modules (e.g. UploadManager) don't need to
    // re-resolve hostnames/mDNS names themselves - just call getMachineIP()
    resolvedIP = resolvedHost;
    
    // Set up event callbacks
    webSocket.onMessage(onMessageCallback);
    webSocket.onEvent(onEventsCallback);
    
    // Connect to WebSocket (ws://hostname:port/)
    char wsUrl[128];
    snprintf(wsUrl, sizeof(wsUrl), "ws://%s:%d/", resolvedHost.c_str(), config.websocket_port);
    bool connected = webSocket.connect(wsUrl);
    
    if (!connected) {
        LOG_PRINTLN("[FluidNC] Initial connection failed");
        currentStatus.is_connected = false;
        return false;
    }
    
    LOG_PRINTLN("[FluidNC] WebSocket connection initiated");
    currentStatus.is_connected = false;  // Will be set to true when first message received
    
    return true;
}

void FluidNCClient::disconnect() {
    terminal.fail("Disconnected. Check $$ before retrying a write.");
    homeStatus.invalidate("Home All has not been confirmed on this connection.");
    LOG_PRINTLN("[FluidNC] Disconnecting");
    if (isClassicGrbl()) {
        owner = Stick::none;
        setupReply = SetupReply::none;
        probing = false;
        localJob.connectionLost();
        if (syncingStart) localIO.close();
        syncingStart = false;
    }
    if (activeSerialMode == CONN_ESPNOW) {
        // Stops keepalives; FluidNC drops the pendant after 10 s of silence
        espnowLink().clearPairing();
        activeSerialMode = CONN_WIFI;
        espnowLinkUp = false;
        rxLineBuffer = "";
    } else
    if (activeSerialMode == CONN_UART || activeSerialMode == CONN_USB_CDC) {
        // Close UART0 but leave the debug console off (and muted) until the
        // next boot: FluidNC is still wired to it, so anything printed would
        // arrive there as commands, including on the way to a reconnect.
        if (activeStream == &genmitsuUart) genmitsuUart.end();
        else fluidncUart.end();
        activeSerialMode = CONN_WIFI;
        activeStream = nullptr;
        uartRxPos = 0;
    } else
    if (webSocket.available()) {
        webSocket.close();
    }
    currentStatus.is_connected = false;
    currentStatus.state = STATE_DISCONNECTED;
    autoReportingEnabled = false;
    autoReportingAttempted = false;
    resolvedIP = "";
}

void FluidNCClient::stopReconnectionAttempts() {
    LOG_PRINTLN("[FluidNC] Stopping reconnection attempts");
    // Don't call close() if we're already handling a disconnect event
    // This prevents re-entrant calls that cause stack overflow
    if (!isHandlingDisconnect && webSocket.available()) {
        webSocket.close();
    }
    currentStatus.is_connected = false;
    currentStatus.state = STATE_DISCONNECTED;
}

bool FluidNCClient::isConnected() {
    if (activeSerialMode == CONN_ESPNOW) {
        return currentStatus.is_connected && espnowLink().connected();
    }
    if (activeSerialMode == CONN_UART || activeSerialMode == CONN_USB_CDC) {
        return currentStatus.is_connected;
    }
    return currentStatus.is_connected && webSocket.available();
}

bool FluidNCClient::isAutoReporting() {
    return autoReportingEnabled;
}

bool FluidNCClient::isUartMode() {
    return activeSerialMode == CONN_UART;
}

bool FluidNCClient::isUsbCdcMode() {
    return activeSerialMode == CONN_USB_CDC;
}

bool FluidNCClient::isSerialMode() {
    return activeSerialMode == CONN_UART || activeSerialMode == CONN_USB_CDC;
}

bool FluidNCClient::isWiFiMode() {
    // "WiFi mode" means no serial or ESP-NOW link is active. activeSerialMode
    // is the runtime source of truth (currentConfig may not match what's actually
    // open, e.g. after disconnect()).
    return activeSerialMode == CONN_WIFI;
}

bool FluidNCClient::isEspNowMode() {
    return activeSerialMode == CONN_ESPNOW;
}

bool FluidNCClient::isClassicGrbl() {
#ifdef FLUIDTOUCH_CLASSIC_GRBL_BENCH
    return true;
#else
    return false;
#endif
}

bool FluidNCClient::isGrblCommissioning() {
#ifdef FLUIDTOUCH_GRBL_USB_SIMULATOR
    return false;
#else
    return isClassicGrbl();
#endif
}

bool FluidNCClient::commissioningMotionEnabled() {
    return commissioningMotion && isConnected() && millis() - commissioningLastStatus < 1500;
}

bool FluidNCClient::canReconnectGrbl() {
    return initialized && isGrblCommissioning() && activeStream == &genmitsuUart &&
        currentConfig.connection_type == CONN_USB_CDC && !commissioningMotion &&
        !syncingStart && !localJob.active() && !benchSetupBusy() && !probing &&
        !cancelledHold && !currentStatus.is_sd_printing &&
        !webReconnect.pending(millis()) &&
        (!isConnected() || (currentStatus.isIdle() && !currentStatus.pin_probe));
}

bool FluidNCClient::reconnectGrbl() {
    if (!canReconnectGrbl()) return false;
    const MachineConfig config = currentConfig;
    disconnect();
    if (!connect(config)) return false;
    webReconnect.begin(millis());
    commissioningResult = "Reconnecting; waiting for fresh Idle";
    return true;
}

bool FluidNCClient::stopCommissioningMotion() {
    if (!isGrblCommissioning() || !activeStream ||
        (!commissioningMotion && !benchSetupBusy() && !syncingStart && !localJob.active())) return false;
    if (syncingStart || localJob.active()) {
        return controlLocalGrblJob("cancel");
    }
    homeStatus.invalidate("Controller reset requested. Verify homing.");
    const bool sent = activeStream->write(static_cast<uint8_t>(0x18)) == 1;
    commissioningMotion = false;
    frameOffsetSeen = false;
    terminal.fail("Controller reset. Check $$ before retrying a write.");
    commissioningResult = sent ? "Reset sent; motion disabled" : "Reset write failed";
    if (probing) probeResult = "Probe stopped";
    probing = false;
    owner = Stick::none;
    setupReply = SetupReply::none;
    return sent;
}

const char *FluidNCClient::jobFileError() { return localIO.check.error; }

bool FluidNCClient::startLocalGrblJob(const char *path) {
    if (syncingStart || localJob.active()) return false;
    localIO.check = {};
    if (!isClassicGrbl() || !isSerialMode() || !isConnected() ||
        (isGrblCommissioning() && (!commissioningMotionEnabled() || currentStatus.pin_probe)) ||
        !currentStatus.isIdle() || syncingStart || localJob.active() || cancelledHold ||
        benchSetupBusy()) return false;
    String name(path);
    name.toLowerCase();
    if (!name.endsWith(".nc") && !name.endsWith(".gcode") && !name.endsWith(".tap")) return false;
    localIO.file = SD.open(path, FILE_READ);
    localIO.source = path;
    if (!localIO.file || localIO.file.isDirectory()) {
        localIO.check.reject(path, "Cannot open SD file");
        localIO.close();
        return false;
    }
    // Check the same handle before the start barrier or any run history writes.
    if (!localIO.check.scan(localIO.file, path, FluidNCClient::loop)) {
        localIO.close();
        return false;
    }
    localIO.fileBytes = localIO.check.offset;
    localIO.check = {};
    if (!isConnected() || !currentStatus.isIdle() || benchSetupBusy() || cancelledHold ||
        (isGrblCommissioning() && (!commissioningMotionEnabled() || currentStatus.pin_probe))) {
        localIO.close();
        return false;
    }
    // Use build info as a barrier distinct from the periodic parser-state poll.
    // Its final 'ok' drains older replies before the first file line goes out.
    localPath = path;
    frameOffsetSeen = false;
    if (!stageLocalGrblJob()) return false;
    localIO.historyPath = JobHistory::recordPath(path, localIO.file.size(), localIO.file.getLastWrite());
    // Record an unfinished attempt before streaming, so loss of power leaves it yellow.
    auto &run = JobHistory::run;
    run = JobHistory::previewKey == localIO.historyPath ? JobHistory::plan : JobTiming{};
    JobHistory::activeKey = localIO.historyPath;
    run.prior = JobHistory::duration(localIO.historyPath);
    JobHistory::write(localIO.historyPath, JobHistory::interrupted, run.prior);
    run.last = millis();
    return true;
}

const char *FluidNCClient::startLocalGrblFrame(const char *path, bool clearanceConfirmed) {
    const bool physical = isGrblCommissioning();
    if (physical && !clearanceConfirmed)
        return "Confirm tool clearance for the complete XY route at the current Z.";
    if (physical && (!commissioningMotionEnabled() || !verifiedFrameSettings()))
        return "Draw Frame requires motion enabled and verified Genmitsu travel settings.";
    if (!isClassicGrbl() || !isSerialMode() || !isConnected() || !currentStatus.isIdle() ||
        syncingStart || localJob.active() || cancelledHold || benchSetupBusy() || currentStatus.pin_probe)
        return "Wait until GRBL is idle and the probe input is released.";
    File file = SD.open(path, FILE_READ);
    if (!file || file.isDirectory()) return "File unavailable.";
    GcodeBoundsReader reader;
    unsigned line = 1;
    if (!readGcodeBounds(file, reader, line, FluidNCClient::loop)) return reader.rotary ? "Draw Frame is unavailable for rotary jobs." : "Could not verify XY bounds.";
    const auto &b = reader.bounds;
    const char *wcs = currentStatus.modal_wcs;
    if (strlen(wcs) != 3 || wcs[0] != 'G' || wcs[1] != '5' || wcs[2] < '4' || wcs[2] > '9' ||
        (b.workSystem && b.workSystem != 50 + wcs[2] - '0'))
        return "Select the work coordinate system used by the file.";
    if (physical && (!commissioningMotionEnabled() || !currentStatus.isIdle() ||
                     !frameOffsetSeen || millis() - frameOffsetMs >= 4000 ||
                     currentStatus.pin_probe || currentStatus.spindle_speed != 0 ||
                     strcmp(currentStatus.modal_spindle, "M5") != 0))
        return "Wait for Idle with spindle off and a fresh work offset, then retry.";
    constexpr FrameTravel simulatorTravel{-400, 400, -400, 400};
    constexpr FrameTravel genmitsuTravel{0, 400, 0, 400};
    const auto &travel = physical ? genmitsuTravel : simulatorTravel;
    if (!travel.containsFrame(b, currentStatus.wco_x, currentStatus.wco_y,
                                       currentStatus.mpos_x, currentStatus.mpos_y))
        return "The frame or its approach is outside machine travel, or the rectangle has no area.";
    const double x[] = {0, b.minX, b.maxX, b.maxX, b.minX, b.minX};
    const double y[] = {0, b.minY, b.minY, b.maxY, b.maxY, b.minY};
    Preferences prefs;
    unsigned frameFeed = 1000;
    if (prefs.begin(PREFS_SYSTEM_NAMESPACE, true)) {
        frameFeed = prefs.getUInt("frame_feed", frameFeed);
        prefs.end();
    }
    if (frameFeed < 250 || frameFeed > 2000) frameFeed = 1000;
    // GRBL acknowledges buffered moves before the axes finish them. Allow
    // time for both approach moves and the full perimeter, at GRBL's 10% minimum feed override
    // plus a margin for acceleration and status polling.
    const double length = std::hypot(currentStatus.mpos_x - currentStatus.wco_x,
                                     currentStatus.mpos_y - currentStatus.wco_y) +
                          std::hypot(b.minX, b.minY) +
                          2 * (b.maxX - b.minX + b.maxY - b.minY);
    const uint32_t estimate = static_cast<uint32_t>(std::ceil(length * 600000 / frameFeed)) + 30000;
    if (estimate > GrblJob::defaultDrainTimeout) localIO.frameDrainTimeout = estimate;
    strcpy(localIO.frame[0], "M5 M9");
    for (unsigned i = 0; i < DisplaySdGrblIO::frameLineCount - 1; ++i) {
        // Send the checked endpoints directly in machine coordinates on J11.
        snprintf(localIO.frame[i + 1], sizeof(localIO.frame[i + 1]),
                 physical ? "G21 G90 G94 G53 G1 X%.3f Y%.3f F%u" : "G21 G90 G94 G1 X%.3f Y%.3f F%u",
                 x[i] + (physical ? currentStatus.wco_x : 0), y[i] + (physical ? currentStatus.wco_y : 0),
                 frameFeed);
    }
    frameStartX = currentStatus.mpos_x;
    frameStartY = currentStatus.mpos_y;
    frameStartZ = currentStatus.mpos_z;
    frameOffsetX = currentStatus.wco_x;
    frameOffsetY = currentStatus.wco_y;
    localPath = "Draw Frame";
    return stageLocalGrblJob() ? nullptr : "Could not start the frame.";
}

void FluidNCClient::releaseJoystick(bool pad) {
    const Stick source = pad ? Stick::pad : Stick::touch;
    if (rejectedStick == source) rejectedStick = Stick::none;
    if (owner != source) return;
    padDraining=pad;
    owner = Stick::none;
    if (setupReply == SetupReply::barrier) {
        // Consume the outstanding $I response before accepting another setup.
        setupReply = SetupReply::drainBarrier;
    } else if (activeStream && (setupReply == SetupReply::command || setupReply == SetupReply::jogReady)) {
        activeStream->write(static_cast<uint8_t>(0x85));
        if (setupReply == SetupReply::jogReady) {
            setupReply = SetupReply::status;
            localIO.write("?");
        }
    }
}

bool FluidNCClient::joystick(float x, float y, float z, bool pad) {
    const Stick source = pad ? Stick::pad : Stick::touch;
    if (rejectedStick == source || (owner != Stick::none && owner != source)) return false;
    char line[72];
    if (!JogVector{x,y,z}.command(line,pad)) { releaseJoystick(pad); return true; }
    if (owner == source && benchSetupBusy()) {
        if (millis()-lastInput > 150 || !commissioningMotionEnabled()) {
            releaseJoystick(pad);
            return false;
        }
        pendingSetupLine = line;
        jogPacer.fresh = true;
        lastInput = millis();
        return true;
    }
    if (!isGrblCommissioning() || !stickAllowed(currentStatus) || probing ||
        !startBenchSetup(line, false)) return false;
    owner = source;
    if (pad) jogPacer.beginPad();
    lastInput = millis();
    setupDeadline = lastInput + 1500;
    return true;
}

const char *FluidNCClient::startTerminal(const String &command, uint32_t &ticket) {
    if (!GrblTerminal::valid(command.c_str(), command.length()))
        return "Use ?, $$, $G, $I or a numeric setting such as $103=value.";
    if (!isGrblCommissioning() || !activeStream || !commissioningMotionEnabled() ||
        !currentStatus.isIdle() || millis()-commissioningLastStatus>=600 || syncingStart ||
        localJob.active() || cancelledHold || benchSetupBusy() || probing ||
        owner!=Stick::none || UITabControlJoystick::padArmed() || isXModemTransfer)
        return "Requires a fresh Idle report. Finish jobs, setup and jogging first.";
    if (command.indexOf('=')>=0 && !stickAllowed(currentStatus))
        return "Stop the spindle and release all inputs before changing settings.";
    if (!terminal.begin(command.c_str(),command.length())) return "Terminal busy.";
    ticket=terminal.ticket;
    setupDeadline=millis()+4500;
    if (!localIO.write("$I\n")) {
        terminal.fail("Serial link unavailable.");
        return terminal.output;
    }
    return nullptr;
}

const char *FluidNCClient::terminalReply(uint32_t ticket) {
    if (!ticket || ticket!=terminal.ticket) return "Response expired. Check GRBL before trying again.";
    return terminal.busy() ? nullptr : terminal.output;
}

bool FluidNCClient::benchSetupBusy() {
    return terminal.busy() || setupReply != SetupReply::none;
}

const char *FluidNCClient::setupFeedback() { return commissioningResult; }

void FluidNCClient::recordPadStop(const char *reason, uint32_t gap, const char *stage, uint32_t stageMs, uint32_t readMs) {
    lastPadStop=reason;
    lastPadGap=gap;
    lastPadStage=stage;
    lastPadStageMs=stageMs;
    lastPadReadMs=readMs;
    strlcpy(padStopStatus,commissioningStatus,sizeof(padStopStatus));
}

bool FluidNCClient::padStopping() {
    return padDraining && benchSetupBusy() && owner==Stick::none;
}

const char *FluidNCClient::padBlockReason() {
    if (!commissioningMotionEnabled()) return "Motion off";
    if (millis()-commissioningLastStatus>=600) return "Status late";
    if (currentStatus.pin_probe || currentStatus.pin_limit_x || currentStatus.pin_limit_y ||
        currentStatus.pin_limit_z || strstr(commissioningStatus,"|Pn:")) return "Input active";
    if (currentStatus.spindle_speed || strcmp(currentStatus.modal_spindle,"M5")) return "Spindle state";
    if (!currentStatus.isIdle() && currentStatus.state!=STATE_JOG) return "GRBL state";
    if (rejectedStick==Stick::pad) return "Jog interrupted";
    if (syncingStart || localJob.active() || probing || benchSetupBusy()) return "GRBL busy";
    return "Jog blocked";
}

bool FluidNCClient::padAvailable() {
    if (rejectedStick==Stick::pad) return false;
    if (owner==Stick::pad || (padDraining && benchSetupBusy()))
        return commissioningMotionEnabled() && (currentStatus.isIdle() || currentStatus.state==STATE_JOG);
    return owner==Stick::none && !syncingStart && !localJob.active() && !probing &&
        !cancelledHold && !benchSetupBusy() && stickAllowed(currentStatus);
}

bool FluidNCClient::cancelPanelJog() {
    if (!isGrblCommissioning() || !activeStream || syncingStart || localJob.active() ||
        currentStatus.state != STATE_JOG || probing) return false;
    if (owner != Stick::none) {
        Stick interrupted=owner;
        releaseJoystick(owner==Stick::pad);
        rejectedStick=interrupted;
        return true;
    }
    return activeStream->write(static_cast<uint8_t>(0x85)) == 1;
}

const char *FluidNCClient::unlockAlarm() {
    if (!isGrblCommissioning() || currentStatus.state != STATE_ALARM ||
        !PanelActions::unlockAllowed(commissioningStatus, millis()-commissioningLastStatus))
        return "Requires a fresh stationary Alarm report with all inputs released.";
    if (!startBenchSetup("$X\n", false))
        return "Unlock unavailable. Check the link, motion permission and active operations.";
    homeStatus.invalidate("Unlock does not establish machine position. Home before relying on it.");
    return nullptr;
}

bool FluidNCClient::startBenchSetup(const char *line, bool refreshWcs) {
    const bool setupFromAlarm = isGrblCommissioning() && (strncmp(line, "$H", 2) == 0 || !strcmp(line,"$X\n")) &&
                               currentStatus.state == STATE_ALARM;
    if (!isClassicGrbl() || !isSerialMode() || !isConnected() ||
        (!currentStatus.isIdle() && !setupFromAlarm) ||
        (isGrblCommissioning() && !commissioningMotionEnabled()) ||
        syncingStart || localJob.active() || cancelledHold || benchSetupBusy()) return false;
    // Queue behind previous serial commands. Use a distinct build-info response
    // and its acknowledgement as the barrier before accepting this action's ok.
    if (!localIO.write("$I\n")) return false;
    padDraining=false;
    setupRotary = false;
    setupWorkOrigin = false;
    verifyCoordinate = false;
    if (isGrblCommissioning()) frameOffsetSeen = false;
    pendingSetupLine = line;
    setupReply = SetupReply::barrier;
    sawSetupBuildInfo = false;
    refreshSetupWcs = refreshWcs;
    setupDeadline = millis() + 120000;
    if (isGrblCommissioning()) {
        commissioningResult = "Setup queued";
        commissioningError[0] = '\0';
    }
    return true;
}

int FluidNCClient::rotaryFeedLimit() {
    if (!isGrblCommissioning()) return RotaryJog::maxFeed;
    if (commissioningSettingsComplete) {
        for (size_t i=0; i<sizeof(commissioningSettingIds)/sizeof(int); ++i)
            if (commissioningSettingIds[i]==113 && commissioningSettingSeen[i])
                return RotaryJog::limit(commissioningSettings[i]);
    }
    return 0;
}

bool FluidNCClient::canJogRotary() {
    float position[4];
    return isGrblCommissioning() && !benchSetupBusy() && !syncingStart && !localJob.active() &&
        !cancelledHold && !probing && rotaryReady(currentStatus,commissioningStatus,position);
}

const char *FluidNCClient::jogRotary(float degrees, int feed) {
    char line[64];
    const int limit = rotaryFeedLimit();
    if (!limit) return "Waiting for a valid GRBL A feed limit ($113).";
    if (!PanelActions::rotaryCommand(line,degrees,feed,limit))
        return "Choose an A step up to 90 degrees and a feed from 50 to the displayed A limit.";
    if (!canJogRotary() || !PanelActions::rotaryPosition(commissioningStatus,rotaryStart))
        return "Check A is enabled, pad disarmed, fresh four-axis Idle, spindle off and inputs clear.";
    if (!startBenchSetup(line,false)) return "Machine busy or disconnected.";
    setupRotary=true;
    // Allow even a 90-degree move at the minimum 50 degrees/minute to finish.
    rotaryTimeoutMs=5000u+static_cast<uint32_t>(std::ceil(std::fabs(degrees)*60000.0f/feed));
    setupDeadline=millis()+2000;
    return nullptr;
}

const char *FluidNCClient::jogToWorkOrigin(WorkOrigin axes, int feed, bool clearanceConfirmed,
                                             float destination, bool machine, bool typedTarget) {
    if (!std::isfinite(destination) || (axes==WorkOrigin::xy && (machine || destination!=0)))
        return "Choose a finite single-axis destination.";
    const bool physical = isGrblCommissioning();
    if (!clearanceConfirmed) return "Confirm clearance along the entire move.";
    if (!isClassicGrbl() || !isSerialMode() || !isConnected() || !currentStatus.isIdle() ||
        currentStatus.pin_probe || currentStatus.spindle_speed != 0 ||
        strcmp(currentStatus.modal_spindle, "M5") != 0)
        return "Wait for Idle with the spindle off and the probe released.";
    const auto &s = currentStatus;
    if (strlen(s.modal_wcs) != 3 || strncmp(s.modal_wcs, "G5", 2) != 0 ||
        s.modal_wcs[2] < '4' || s.modal_wcs[2] > '9')
        return "Wait for the active G54–G59 work coordinate system.";
    if (feed < 1 || feed > 10000) return "Set a valid jog feed.";
    const float tx = destination + (machine ? 0 : s.wco_x);
    const float ty = destination + (machine ? 0 : s.wco_y);
    const float tz = destination + (machine ? 0 : s.wco_z);
    if (physical) {
        if (!verifiedFrameSettings() || !frameOffsetSeen || millis() - frameOffsetMs >= 4000)
            return "Wait for verified travel and a fresh work offset.";
        constexpr FrameTravel xyTravel{0, 400, 0, 400};
        const bool x = axes == WorkOrigin::x || axes == WorkOrigin::xy;
        const bool y = axes == WorkOrigin::y || axes == WorkOrigin::xy;
        if (!xyTravel.contains(s.mpos_x, s.mpos_y) ||
            !xyTravel.contains(x ? tx : s.mpos_x, y ? ty : s.mpos_y))
            return "Position or target outside verified XY travel.";
        if (axes == WorkOrigin::z) {
            float travel = 0;
            for (size_t i = 0; i < sizeof(commissioningSettingIds) / sizeof(int); ++i)
                if (commissioningSettingIds[i] == 132 && commissioningSettingSeen[i]) travel = commissioningSettings[i];
            // Homing places machine zero at an end of travel. Use the side
            // demonstrated by the current Z position, never the opposite side.
            if (!PanelActions::zTravel(s.mpos_z,tz,travel))
                return "The Z target is outside the observed side of machine travel. Jog Z away from home first.";
        }
    }
    char target[40];
    const char *axis = axes == WorkOrigin::x ? "X" : axes == WorkOrigin::y ? "Y" : "Z";
    if (axes == WorkOrigin::xy)
        snprintf(target, sizeof(target), "X%.3f Y%.3f", physical ? s.wco_x : 0, physical ? s.wco_y : 0);
    else
        snprintf(target, sizeof(target), "%s%.3f", axis, !physical ? destination :
                 axes == WorkOrigin::x ? tx : axes == WorkOrigin::y ? ty : tz);
    char line[72];
    snprintf(line, sizeof(line), "$J=G90 G21 %s%s F%d\n", physical ? "G53 " : "", target, feed);
    if (!startBenchSetup(line, false)) return "GRBL is unavailable for jogging.";
    setupWorkOrigin = true;
    verifyCoordinate = physical && typedTarget;
    if (physical) frameOffsetSeen = true;  // This jog does not alter coordinate offsets.
    originStart[0] = s.mpos_x; originStart[1] = s.mpos_y; originStart[2] = s.mpos_z;
    originOffset[0] = s.wco_x; originOffset[1] = s.wco_y; originOffset[2] = s.wco_z;
    return nullptr;
}

bool FluidNCClient::startBenchZProbe(float feed, float distance, float retract, float thickness) {
    if (!(feed >= 1 && feed <= 1000 && distance >= 0.1f && distance <= 100 &&
          distance <= feed * 1.5f && retract >= 0 && retract <= 25 &&
          thickness > 0 && thickness <= 50)) return false;
    const char *wcs = currentStatus.modal_wcs;
    if (strlen(wcs) != 3 || wcs[0] != 'G' || wcs[1] != '5' || wcs[2] < '4' || wcs[2] > '9' ||
        currentStatus.pin_probe) return false;
    char command[72];
    snprintf(command, sizeof(command), "G91 G38.3 Z-%.3f F%.3f\n", distance, feed);
    if (!startBenchSetup(command, false)) return false;
    probeWcs = wcs[2] - '3';
    probeThickness = thickness;
    probeRetract = retract;
    probeFeed = feed;
    probeContact = probeOffsetSaved = false;
    probeReportReceived = false;
    probing = true;
    probeResult = "Checking GRBL mode";
    return true;
}

const char *FluidNCClient::benchProbeResult() { return probeResult; }

const char *FluidNCClient::homingStatus() { return homeStatus.label(); }
const char *FluidNCClient::homingDetail() { return homeStatus.detail(); }

bool FluidNCClient::localJobControls(bool &resume) {
    const auto controls = localJob.controls();
    resume = controls == GrblJob::Controls::resumeStop;
    return controls != GrblJob::Controls::none;
}

const char *FluidNCClient::localGrblJobState() {
    if (syncingStart) return "starting";
    switch (localJob.status()) {
        case GrblJob::State::sending: return "running";
        case GrblJob::State::held: return "held";
        case GrblJob::State::draining: return "draining";
        case GrblJob::State::complete: return "complete";
        case GrblJob::State::cancelled: return "cancelled";
        case GrblJob::State::failed: return "failed";
        default: return "ready";
    }
}

bool FluidNCClient::controlLocalGrblJob(const char *action) {
    if (!isClassicGrbl() || !isSerialMode() || !isConnected()) return false;
    if (strcmp(action, "hold") == 0) {
        if (!localJob.hold()) return false;
        localIO.uninterrupted = false;
        return true;
    }
    if (strcmp(action, "resume") == 0) return localJob.resume(millis());
    if (strcmp(action, "cancel") != 0 || (!syncingStart && !localJob.active())) return false;
    if (syncingStart) {
        // Mark the staged operation as cancelled before any file lines go out.
        syncingStart = false;
        if (!localJob.start(localIO.size())) {
            localIO.close();
            return false;
        }
    }
    cancelledHold = true;
    return localJob.cancel();
}

uint32_t FluidNCClient::getUartBytesReceived() {
    return uartBytesReceived;
}

String FluidNCClient::grblDiagnostics() {
    JsonDocument doc;
    const bool commissioning = isGrblCommissioning();
    doc["transport"] = commissioning ? "Genmitsu J11 · RX IO2 / TX IO8 · 115200 8N1" : "USB simulator";
    doc["readOnly"] = commissioning;
    doc["motionEnabled"] = commissioningMotionEnabled();
    if (*jobFileError()) doc["jobError"] = jobFileError();
    else if (localJob.error() && *localJob.error()) doc["jobError"] = localJob.error();
    if (commissioning) {
        doc["setupResult"] = commissioningResult;
        doc["padStop"] = lastPadStop;
        doc["padStopGapMs"] = lastPadGap;
        doc["padStopStage"] = lastPadStage;
        doc["padStopStageMs"] = lastPadStageMs;
        doc["padStopReadMs"] = lastPadReadMs;
        doc["padStopStatus"] = padStopStatus;
    }
    doc["connected"] = isConnected();
    doc["rxBytes"] = uartBytesReceived;
    doc["homing"] = homingStatus();
    doc["homingDetail"] = homingDetail();
    const auto &m = localJob.metrics();
    auto stream = doc["stream"].to<JsonObject>();
    stream["buffered"] = localJob.buffered();
    stream["windowBytes"] = GrblJob::window;
    stream["sentLines"] = m.sent;
    stream["ackLines"] = m.acknowledged;
    stream["pendingBytes"] = localJob.active() ? localJob.outstandingBytes() : 0;
    stream["pendingLines"] = localJob.active() ? localJob.outstandingLines() : 0;
    stream["peakBytes"] = m.peakBytes;
    stream["peakLines"] = m.peakLines;
    stream["maxAckMs"] = m.maxAckMs;
    stream["maxTickGapMs"] = m.maxTickGapMs;
    stream["idleReports"] = m.idleReports;
    stream["runReports"] = m.runReports;
    stream["runToIdle"] = m.idleTransitions;
    stream["runToIdleWithoutPendingAck"] = m.emptyTransitions;
    stream["errorLine"] = m.errorLine;
    if (commissioning) {
        doc["txBytes"] = commissioningTx;
        doc["statusReports"] = commissioningReports;
        if (uartBytesReceived) doc["lastByteAgeMs"] = millis() - commissioningLastByte;
        doc["maxServiceGapMs"] = largestServiceGapMs;
        doc["statusTimeouts"] = timeoutCount;
        doc["lastTimeoutServiceGapMs"] = timeoutGapMs;
        doc["lastTimeoutStatusAgeMs"] = timeoutAgeMs;
        String hex;
        const uint32_t first = uartBytesReceived > sizeof(commissioningBytes) ?
                               uartBytesReceived - sizeof(commissioningBytes) : 0;
        for (uint32_t i = first; i < uartBytesReceived; ++i) {
            char digit[4];
            snprintf(digit, sizeof(digit), "%02X ", commissioningBytes[i % sizeof(commissioningBytes)]);
            hex += digit;
        }
        doc["recentRxHex"] = hex;
        doc["lastStatus"] = commissioningStatus;
        doc["lastReply"] = commissioningReply;
        doc["lastError"] = commissioningError;
        doc["versionReply"] = commissioningVersion;
        doc["settingsState"] = commissioningSettingsComplete ? "received" :
                               commissioningSettingsRequested ? "awaiting settings reply" : "waiting for idle";
        auto settings = doc["settings"].to<JsonObject>();
        for (size_t i = 0; i < sizeof(commissioningSettingIds) / sizeof(int); ++i) {
            if (commissioningSettingSeen[i]) settings[String(commissioningSettingIds[i])] = commissioningSettings[i];
        }
        if (isConnected()) {
            auto inputs = doc["inputs"].to<JsonObject>();
            inputs["X limit"] = currentStatus.pin_limit_x;
            inputs["Y limit"] = currentStatus.pin_limit_y;
            inputs["Z limit"] = currentStatus.pin_limit_z;
            inputs["A limit"] = currentStatus.pin_limit_a;
            inputs["Probe"] = currentStatus.pin_probe;
        }
    }
    String output;
    serializeJson(doc, output);
    return output;
}

// ============================================================================
// XModem upload support (UART / USB CDC)
// ============================================================================

struct XModemTaskParams {
    char localPath[256];
    char remotePath[256];
};

void FluidNCClient::xmodemUploadTask(void* pvParams) {
    XModemTaskParams* params = (XModemTaskParams*)pvParams;
    LOG_PRINTF("[XModem] Task started: %s -> %s\n", params->localPath, params->remotePath);

    File file = SD.open(params->localPath);
    if (!file) {
        LOG_PRINTLN("[XModem] Failed to open local file");
        strncpy(xmodemTransferState.error, "Failed to open file on SD card",
                sizeof(xmodemTransferState.error) - 1);
        xmodemTransferState.success = false;
        xmodemTransferState.completed = true;
        xmodemTransferState.active = false;
        isXModemTransfer = false;
        free(params);
        vTaskDelete(nullptr);
        return;
    }

    size_t fileSize = file.size();
    xmodemTransferState.totalBytes = fileSize;
    xmodemTransferState.bytesSent  = 0;

    // Use whichever serial stream the user picked (UART or USB CDC)
    Stream* xmodemStream = activeStream;
    if (!xmodemStream) {
        LOG_PRINTLN("[XModem] No active serial stream");
        strncpy(xmodemTransferState.error, "No serial stream",
                sizeof(xmodemTransferState.error) - 1);
        xmodemTransferState.success   = false;
        xmodemTransferState.completed = true;
        xmodemTransferState.active    = false;
        isXModemTransfer = false;
        file.close();
        free(params);
        vTaskDelete(nullptr);
        return;
    }

    XModemSender::Stats stats;
    bool ok = XModemSender::sendFile(
        *xmodemStream,
        params->remotePath,
        file,
        fileSize,
        [](size_t sent, size_t total) {
            xmodemTransferState.bytesSent = sent;
        },
        xmodemTransferState.error,
        sizeof(xmodemTransferState.error),
        []() { return (bool)xmodemTransferState.cancelRequested; },
        &stats
    );
    xmodemTransferState.naks = stats.naks;
    xmodemTransferState.timeouts = stats.timeouts;
    xmodemTransferState.smallBlocks = stats.smallBlocks;

    file.close();

    // Drain any bytes left in the serial buffer before resuming normal parsing
    uint32_t drainEnd = millis() + 300;
    while (millis() < drainEnd) {
        while (xmodemStream->available()) xmodemStream->read();
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }

    if (ok) {
        xmodemTransferState.error[0] = '\0';
    } else if (xmodemTransferState.error[0] == '\0') {
        strncpy(xmodemTransferState.error, "Transfer failed",
                sizeof(xmodemTransferState.error) - 1);
    }
    xmodemTransferState.success   = ok;
    xmodemTransferState.completed = true;
    xmodemTransferState.active    = false;
    isXModemTransfer = false;  // Resume normal UART line parsing

    LOG_PRINTF("[XModem] Task complete: %s\n", ok ? "SUCCESS" : "FAILED");

    free(params);
    xmodemTaskHandle = nullptr;
    vTaskDelete(nullptr);
}

bool FluidNCClient::startXModemUpload(const char* localPath,
                                       const char* remotePath,
                                       const char* filename) {
    if (isGrblCommissioning()) return false;
    if (activeSerialMode != CONN_UART && activeSerialMode != CONN_USB_CDC) {
        LOG_PRINTLN("[XModem] Not in a serial (UART or USB CDC) mode");
        return false;
    }
    if (xmodemTransferState.active) {
        LOG_PRINTLN("[XModem] Transfer already in progress");
        return false;
    }

    XModemTaskParams* params = (XModemTaskParams*)malloc(sizeof(XModemTaskParams));
    if (!params) {
        LOG_PRINTLN("[XModem] Out of memory for task params");
        return false;
    }
    strncpy(params->localPath,  localPath,  sizeof(params->localPath)  - 1);
    strncpy(params->remotePath, remotePath, sizeof(params->remotePath) - 1);
    params->localPath[sizeof(params->localPath)   - 1] = '\0';
    params->remotePath[sizeof(params->remotePath) - 1] = '\0';

    // Reset state
    memset((void*)&xmodemTransferState, 0, sizeof(xmodemTransferState));
    strncpy(xmodemTransferState.filename, filename, sizeof(xmodemTransferState.filename) - 1);
    xmodemTransferState.active = true;

    // Block normal UART parsing while the transfer runs
    isXModemTransfer = true;

    BaseType_t rc = xTaskCreatePinnedToCore(
        xmodemUploadTask,
        "xmodem_upload",
        8192,
        params,
        5,
        &xmodemTaskHandle,
        0  // Run on core 0; LVGL runs on core 1
    );

    if (rc != pdPASS) {
        LOG_PRINTLN("[XModem] xTaskCreate failed");
        free(params);
        memset((void*)&xmodemTransferState, 0, sizeof(xmodemTransferState));
        isXModemTransfer = false;
        return false;
    }

    LOG_PRINTF("[XModem] Upload task created: %s -> %s\n", localPath, remotePath);
    return true;
}

bool FluidNCClient::isXModemTransferActive() {
    return xmodemTransferState.active;
}

void FluidNCClient::cancelXModemUpload() {
    if (xmodemTransferState.active) {
        xmodemTransferState.cancelRequested = true;
    }
}

const XModemTransferState& FluidNCClient::getXModemState() {
    return xmodemTransferState;
}

// ============================================================================
// Main event loop
// ============================================================================

void FluidNCClient::loop() {
    if (!initialized) return;

    // Polled even when not connected in ESP-NOW mode, so pairing can run
    espnowLink().poll(millis());
    if (activeSerialMode == CONN_ESPNOW) {
        espnowLoop();
        return;
    }

    if (activeStream != nullptr) {
        // While an XModem transfer task is running, skip normal line parsing
        // (and the link check: FluidNC only speaks XModem meanwhile)
        if (isXModemTransfer) {
            serialLastRxMs = millis();
            serialProbeSentMs = 0;
            return;
        }

        const uint32_t serviceMs = millis();
        const uint32_t serviceGap = lastServiceMs ? serviceMs - lastServiceMs : 0;
        lastServiceMs = serviceMs;
        if (commissioningMotion && serviceGap > largestServiceGapMs) largestServiceGapMs = serviceGap;
        // Drain serial receive buffer, process complete lines
        bool received = false;
        while (activeStream->available()) {
            char c = (char)activeStream->read();
            if (isGrblCommissioning()) {
                commissioningBytes[uartBytesReceived % sizeof(commissioningBytes)] = static_cast<uint8_t>(c);
                commissioningLastByte = millis();
            }
            uartBytesReceived++;
            received = true;
            if (c == '\n') {
                uartRxBuffer[uartRxPos] = '\0';
                if (uartRxPos > 0) {
                    processUartLine(uartRxBuffer);
                }
                uartRxPos = 0;
            } else if (c != '\r') {
                if (uartRxPos < sizeof(uartRxBuffer) - 1) {
                    uartRxBuffer[uartRxPos++] = c;
                }
            }
        }

        // Check the watchdog after consuming any status already queued on the UART.
        // Some Genmitsu builds pause status replies during $H. Keep other
        // operations excluded until homing returns to Idle or times out.
        const bool homing = benchSetupBusy() && pendingSetupLine.startsWith("$H") &&
                            static_cast<int32_t>(millis() - setupDeadline) < 0;
        if (isGrblCommissioning() && commissioningMotion && !commissioningMotionEnabled() &&
            !(homing && currentStatus.is_connected)) {
            ++timeoutCount;
            timeoutGapMs = serviceGap;
            timeoutAgeMs = millis() - commissioningLastStatus;
            if (localJob.active()) {
                localJob.connectionLost();
            }
            if (syncingStart) {
                syncingStart = false;
                localIO.close();
            }
            commissioningMotion = false;
            commissioningResult = "GRBL status lost; motion disabled";
            homeStatus.invalidate("GRBL status lost. Verify homing.");
            frameOffsetSeen = false;
            if (probing) probeResult = "Probe interrupted: status lost";
            probing = false;
            owner = Stick::none;
            setupReply = SetupReply::none;
        }
        // Link check (see LINK_IDLE_MS)
        uint32_t nowMs = millis();
        if (received) {
            serialLastRxMs = nowMs;
            serialProbeSentMs = 0;
            if (serialLinkLost) {
                // FluidNC is back; it may have restarted and forgotten the report
                // interval, so set the connection up again. is_connected returns
                // with the next status report.
                LOG_PRINTLN("[FluidNC] Wired link restored");
                serialLinkLost = false;
                sendStartupCommands();
            }
        } else if (!homing && (currentStatus.is_connected || serialLinkLost)) {
            if (serialProbeSentMs == 0 && nowMs - serialLastRxMs >= LINK_IDLE_MS) {
                sendRaw("?");
                serialProbeSentMs = nowMs;
            } else if (serialProbeSentMs != 0 && nowMs - serialProbeSentMs >= LINK_PROBE_TIMEOUT_MS) {
                if (!serialLinkLost) {
                    LOG_PRINTLN("[FluidNC] No answer from FluidNC - wired link lost");
                    serialLinkLost = true;
                    homeStatus.invalidate("Controller connection lost.");
                    currentStatus.is_connected = false;
                    currentStatus.state = STATE_DISCONNECTED;
                }
                // Probe again after another idle period
                serialLastRxMs = nowMs;
                serialProbeSentMs = 0;
            }
        }

        // Auto-report timeout check (same logic as WebSocket path)
        if (autoReportingAttempted && !autoReportingEnabled) {
            uint32_t now = millis();
            if (now - lastAutoReportAttemptMs >= 2000) {
                autoReportingAttempted = false;  // Switch to fallback polling
            }
        }
        // Fallback polling over active serial stream
        if (!autoReportingAttempted && !autoReportingEnabled) {
            uint32_t now = millis();
            if (!terminal.saving() && !(syncingStart && startStatus == StartStatus::request) &&
                now - lastPollingMs >= (isClassicGrbl() ? 250u : 1000u)) {
                sendRaw("?");
                lastPollingMs = now;
            }
            if (isGrblCommissioning() && !benchSetupBusy() && !syncingStart && !localJob.active() &&
                currentStatus.isIdle() && commissioningReports >= 8 &&
                !commissioningSettingsComplete &&
                (!commissioningSettingsRequested || now - commissioningSettingsRequested >= 10000)) {
                commissioningSettingsRequested = now;
                sendRaw("$$\n");
            }
            if (!syncingStart && !localJob.active() && !benchSetupBusy() && now - lastGCodePollMs >= 10000 &&
                (!isGrblCommissioning() || !commissioningSettingsRequested || commissioningSettingsComplete)) {
                sendRaw("$G\n");
                lastGCodePollMs = now;
            }
        }
        if (isClassicGrbl()) {
            if (owner != Stick::none && (millis()-lastInput > 150 || !commissioningMotionEnabled() ||
                (!currentStatus.isIdle() && currentStatus.state != STATE_JOG) ||
                millis()-commissioningLastStatus >= 600 || currentStatus.pin_probe ||
                currentStatus.pin_limit_x || currentStatus.pin_limit_y || currentStatus.pin_limit_z ||
                currentStatus.spindle_speed || strcmp(currentStatus.modal_spindle,"M5") ||
                strstr(commissioningStatus,"|Pn:")))
            {
                Stick interrupted = owner;
                releaseJoystick(owner == Stick::pad);
                rejectedStick = interrupted;
            }
            if (owner != Stick::none && setupReply==SetupReply::jogReady &&
                (owner==Stick::pad ? jogPacer.padDue(millis()) : jogPacer.due(millis())) && static_cast<int32_t>(millis()-setupDeadline)<0)
                sendSetupLine(SetupReply::command,pendingSetupLine.c_str());
            homeStatus.tick(nowMs);
            if (!currentStatus.is_connected && !checkBootHome) homeStatus.invalidate("Home All has not been confirmed on this connection.");
            if (terminal.busy() && (!currentStatus.is_connected || static_cast<int32_t>(nowMs-setupDeadline)>=0))
                terminal.fail("No GRBL response. Check $$ before retrying a write.");
            if (setupReply != SetupReply::none && (!currentStatus.is_connected ||
                static_cast<int32_t>(nowMs - setupDeadline) >= 0)) {
                if (owner != Stick::none) rejectedStick = owner;
                if (isGrblCommissioning()) commissioningResult = "Setup did not complete";
                if (probing) probeResult = "Probe interrupted";
                probing = false;
                owner = Stick::none;
                setupReply = SetupReply::none;
            }
            if (syncingStart && (!currentStatus.is_connected || static_cast<int32_t>(nowMs - syncDeadline) >= 0)) {
                syncingStart = false;
                localIO.close();
                strlcpy(currentStatus.last_message, "Could not synchronize with Grbl", sizeof(currentStatus.last_message));
            }
            if (syncingStart && startStatus == StartStatus::request) {
                // The UART buffer has been drained since the barrier acknowledgement.
                if (localIO.write("?")) {
                    startStatus = StartStatus::waiting;
                    lastPollingMs = nowMs;
                } else {
                    syncingStart = false;
                    localIO.close();
                }
            }
            if (!currentStatus.is_connected) localJob.connectionLost();
            localJob.tick(nowMs);
            currentStatus.planned_percent = -1;
            currentStatus.remaining_seconds = currentStatus.paused_ms = 0;
            currentStatus.repeat_timing = false;
            currentStatus.is_sd_printing = syncingStart || localJob.active();
            if (currentStatus.is_sd_printing) {
                currentStatus.sd_percent = syncingStart ? 0 : 100.0f * localJob.bytesAccepted() / localJob.size();
                const int separator = localPath.lastIndexOf('/');
                strlcpy(currentStatus.sd_filename, localPath.c_str() + separator + 1, sizeof(currentStatus.sd_filename));
                if (!currentStatus.sd_start_time_ms) currentStatus.sd_start_time_ms = nowMs;
                currentStatus.sd_elapsed_ms = nowMs - currentStatus.sd_start_time_ms;
                if (localIO.historyPath.length()) {
                    auto &run = JobHistory::run;
                    run.tick(millis(), localJob.status() == GrblJob::State::held || currentStatus.state == STATE_HOLD);
                    currentStatus.sd_elapsed_ms = run.active;
                    currentStatus.paused_ms = run.paused;
                    const float done = run.fraction(currentStatus.sd_percent / 100);
                    if (done >= 0) currentStatus.planned_percent = std::min(99.9f, done * 100);
                    currentStatus.remaining_seconds = run.remaining(done);
                    currentStatus.repeat_timing = run.prior > 0;
                }
            } else {
                currentStatus.sd_start_time_ms = 0;
                if (localJob.error()) {
                    strlcpy(currentStatus.last_message, localJob.error(), sizeof(currentStatus.last_message));
                }
            }
        }
        return;
    }
    
    // Handle WebSocket events - ArduinoWebsockets handles polling internally
    webSocket.poll();

    // Handle a trailing partial line that never got its '\n'
    if (rxLineBuffer.length() > 0 && millis() - rxLineBufferMs >= RX_PARTIAL_LINE_TIMEOUT_MS) {
        flushLineBuffer();
    }

    // Only check auto-reporting and polling if WebSocket is connected
    if (!webSocket.available()) {
        return;
    }
    
    // Check if auto-reporting timed out (no status received within 2 seconds of attempt)
    if (autoReportingAttempted && !autoReportingEnabled) {
        uint32_t now = millis();
        if (now - lastAutoReportAttemptMs >= 2000) {
            // No status received - assume auto-reporting failed
            LOG_PRINTLN("[FluidNC] Auto-reporting timeout - switching to fallback polling");
            autoReportingAttempted = false;  // Allow fallback polling to start
        }
    }
    
    // Only perform fallback polling if:
    // 1. Auto-reporting attempt completed (either succeeded or timed out)
    // 2. Auto-reporting is not enabled
    if (!autoReportingAttempted && !autoReportingEnabled) {
        performFallbackPolling();
    }
}

void FluidNCClient::espnowLoop() {
    EspNowLink& link = espnowLink();
    if (link.pairingChanged()) {
        saveEspNowPairing(link.pairing());  // FluidNC moved to another channel
    }

    bool up = link.connected();
    if (up && !espnowLinkUp) {
        // Same start-up as a new WebSocket connection; is_connected is set
        // when the first status report arrives
        LOG_PRINTLN("[FluidNC] ESP-NOW link up");
        rxLineBuffer = "";
        currentStatus.last_update_ms = millis();
        lastPollingMs = millis() - 1000;
        lastGCodePollMs = millis() - 10000;
        sendStartupCommands();
    } else if (!up && espnowLinkUp) {
        LOG_PRINTLN("[FluidNC] ESP-NOW link down");
        currentStatus.is_connected = false;
        currentStatus.state = STATE_DISCONNECTED;
        autoReportingEnabled = false;
        autoReportingAttempted = false;
    }
    espnowLinkUp = up;

    // The link delivers '\n'-terminated lines with '\r' already removed
    for (int c; (c = link.read()) >= 0;) {
        if (c != '\n') {
            rxLineBuffer += (char)c;
        } else if (rxLineBuffer.length() > 0) {
            String line = rxLineBuffer;
            rxLineBuffer = "";
            handleLine(line.c_str());
        }
    }

    if (!up) {
        return;
    }
    if (autoReportingAttempted && !autoReportingEnabled && millis() - lastAutoReportAttemptMs >= 2000) {
        LOG_PRINTLN("[FluidNC] Auto-reporting timeout - switching to fallback polling");
        autoReportingAttempted = false;
    }
    if (!autoReportingAttempted && !autoReportingEnabled) {
        performFallbackPolling();
    }
}

void FluidNCClient::saveEspNowPairing(const EspNowPairing& pairing) {
    currentConfig.espnow_pairing = pairing;
    int index = MachineConfigManager::getSelectedMachineIndex();
    MachineConfig config;
    if (index >= 0 && MachineConfigManager::getMachine(index, config) && config.connection_type == CONN_ESPNOW) {
        config.espnow_pairing = pairing;
        MachineConfigManager::saveMachine(index, config);
        LOG_PRINTF("[FluidNC] Saved ESP-NOW channel %u for %s\n", pairing.channel, config.name);
    }
}

void FluidNCClient::sendRaw(const char* data) {
    const bool overrideAllowed = isGrblCommissioning() && isFeedOrRapidOverride(data) &&
        commissioningMotionEnabled() && !syncingStart && !benchSetupBusy() && !cancelledHold;
    // Only realtime traffic may share the UART with the job's reply FIFO.
    if (isClassicGrbl() && (syncingStart || localJob.active()) && !overrideAllowed &&
        strcmp(data, "?") != 0) return;
    if (isGrblCommissioning() && !overrideAllowed && strcmp(data, "?") != 0 &&
        strcmp(data, "$G\n") != 0 && strcmp(data, "$I\n") != 0 && strcmp(data, "$$\n") != 0) return;
    if (activeSerialMode == CONN_ESPNOW) {
        espnowLink().write((const uint8_t*)data, strlen(data));
        return;
    }
    if (activeStream != nullptr) {
        const size_t written = activeStream->print(data);
        if (isGrblCommissioning()) commissioningTx += written;
        return;
    }
    webSocket.send(data);
}

const FluidNCStatus& FluidNCClient::getStatus() {
    return currentStatus;
}

void FluidNCClient::clearLastMessage() {
    currentStatus.last_message[0] = '\0';
}

void FluidNCClient::clearAlarmMessage() {
    currentStatus.alarm_message[0] = '\0';
}

// Translate FluidNC alarm codes into human-readable descriptions.
// Reference: http://wiki.fluidnc.com/en/support/alarm_and_error_codes
static const char* alarmCodeToDescription(int code) {
    switch (code) {
        case 1:  return "Hard Limit - reset required. Machine position may be lost; re-homing is recommended.";
        case 2:  return "Soft Limit - G-code motion exceeds machine travel.";
        case 3:  return "Abort During Cycle - reset while in motion. Re-homing is recommended.";
        case 4:  return "Probe Fail - probe was not in the expected initial state.";
        case 5:  return "Probe Fail - no workpiece contact detected during probing.";
        case 6:  return "Homing Fail - homing cycle was reset.";
        case 7:  return "Homing Fail - safety door opened during homing.";
        case 8:  return "Homing Fail - pull-off failed to clear the limit switch.";
        case 9:  return "Homing Fail - could not find a limit switch.";
        case 10: return "Spindle Control Error.";
        case 11: return "Control Pin Error.";
        case 12: return "Ambiguous Limit Switch - unable to determine which switch is active.";
        case 13: return "Hard Stop.";
        case 14: return "Unhomed - machine needs to be homed ($H).";
        case 15: return "Initialization Alarm.";
        default: return nullptr;
    }
}

void FluidNCClient::sendCommand(const char* command) {
    if (isGrblCommissioning() &&
        (strcmp(command, "$HX\n") == 0 || strcmp(command, "$HY\n") == 0 || strcmp(command, "$HZ\n") == 0 ||
         strcmp(command, "G10 L20 P0 X0\n") == 0 || strcmp(command, "G10 L20 P0 Y0\n") == 0 ||
         strcmp(command, "G10 L20 P0 Z0\n") == 0 || strcmp(command, "G10 L20 P0 A0\n") == 0 ||
         strcmp(command, "G10 L20 P0 X0 Y0 Z0\n") == 0 || strcmp(command, "G10 L20 P0 X0 Y0 Z0 A0\n") == 0)) {
        startBenchSetup(command, false);
        return;
    }
    if (!currentStatus.is_connected) {
        LOG_PRINTLN("[FluidNC] Error: Not connected");
        return;
    }
    
    if (isGrblCommissioning() && isFeedOrRapidOverride(command)) {
        sendRaw(command);
        return;
    }

    if (isClassicGrbl() && benchSetupBusy() && strcmp(command, "?") != 0) {
        if (command[0] != '\x18' || command[1] != '\0') return;
        terminal.fail("Interrupted by reset.");
        if (probing) probeResult = "Probe reset";
        probing = false;
        owner = Stick::none;
        setupReply = SetupReply::none;
    }
    if (isClassicGrbl() && (syncingStart || localJob.active() || cancelledHold)) {
        if (command[0] == '\x18' && command[1] == '\0') {
            if (syncingStart || localJob.active()) {
                controlLocalGrblJob("cancel");
                return;
            }
        } else if (strcmp(command, "!") == 0 && localJob.active()) {
            controlLocalGrblJob("hold");
            return;
        } else if (strcmp(command, "~") == 0 && localJob.active()) {
            controlLocalGrblJob("resume");
            return;
        } else if (strcmp(command, "?") != 0) {
            return;
        }
    }
    LOG_PRINTF("[FluidNC] Sending command: %s\n", command);
    sendRaw(command);
}

void FluidNCClient::requestStatusReport() {
    if (!currentStatus.is_connected) return;
    sendRaw("?");  // Realtime status query
}

String FluidNCClient::getMachineIP() {
    if (!currentStatus.is_connected) return "";
    
    // Return the IP address resolved during connect() (handles hostnames and
    // .local mDNS names) so callers never need to re-resolve it themselves.
    if (resolvedIP.length() > 0) {
        return resolvedIP;
    }
    
    // Fallback: derive from the configured URL directly (shouldn't normally
    // be needed since connect() always sets resolvedIP on success)
    String url = String(currentConfig.fluidnc_url);
    
    // Extract IP from URL (may already be just an IP address)
    // If it starts with a protocol, remove it
    int protocolEnd = url.indexOf("://");
    if (protocolEnd >= 0) {
        url = url.substring(protocolEnd + 3);
    }
    
    // Remove port if present
    int portStart = url.indexOf(":");
    if (portStart > 0) {
        url = url.substring(0, portStart);
    }
    
    // Remove path if present
    int pathStart = url.indexOf("/");
    if (pathStart > 0) {
        url = url.substring(0, pathStart);
    }
    
    return url;
}

void FluidNCClient::setMessageCallback(FluidNCMessageCallback callback) {
    messageCallback = callback;
    LOG_PRINTLN("[FluidNC] Message callback registered");
}

void FluidNCClient::clearMessageCallback() {
    messageCallback = nullptr;
    LOG_PRINTLN("[FluidNC] Message callback cleared");
}

void FluidNCClient::setTerminalCallback(FluidNCMessageCallback callback) {
    terminalCallback = callback;
    LOG_PRINTLN("[FluidNC] Terminal callback registered");
}

void FluidNCClient::clearTerminalCallback() {
    terminalCallback = nullptr;
    LOG_PRINTLN("[FluidNC] Terminal callback cleared");
}

void FluidNCClient::onMessageCallback(WebsocketsMessage message) {
    // Text frames (e.g. "CURRENT_ID:2", "PING") are single messages.
    if (!message.isBinary()) {
        String text = message.data();
        while (text.endsWith("\n") || text.endsWith("\r")) {
            text.remove(text.length() - 1);
        }
        if (text.length() > 0) {
            handleLine(text.c_str());
        }
        return;
    }

    // Binary frames carry controller output as '\n'-terminated lines. FluidNC can
    // pack several lines into one frame (e.g. "[MSG:...]\n<Hold:0|...>\n[GC:...]\n")
    // or split a long line (e.g. a $Files/ListGcode JSON response) across frames,
    // so reassemble and hand each complete line on separately.
    rxLineBuffer += message.c_str();
    rxLineBufferMs = millis();

    int newline;
    while ((newline = rxLineBuffer.indexOf('\n')) >= 0) {
        String line = rxLineBuffer.substring(0, newline);
        rxLineBuffer.remove(0, newline + 1);
        while (line.endsWith("\r")) {
            line.remove(line.length() - 1);
        }
        if (line.length() > 0) {
            handleLine(line.c_str());
        }
    }

    if (rxLineBuffer.length() > RX_LINE_BUFFER_MAX) {
        Serial.printf("[FluidNC] Line buffer exceeded %d bytes without newline - flushing\n", RX_LINE_BUFFER_MAX);
        flushLineBuffer();
    }
}

void FluidNCClient::flushLineBuffer() {
    if (rxLineBuffer.length() == 0) return;
    String line = rxLineBuffer;
    rxLineBuffer = "";
    handleLine(line.c_str());
}

void FluidNCClient::handleLine(const char* payload) {
    // Only log non-status messages to reduce serial spam
    if (payload[0] != '<') {
        LOG_PRINTF("[FluidNC] Received: %s\n", payload);
    }
    
    // Call message callback if registered (for file lists, etc.)
    if (messageCallback) {
        messageCallback(payload);
    }
    
    // Call terminal callback if registered (for terminal display)
    // Terminal tab will filter out status messages (starting with '<')
    if (terminalCallback) {
        terminalCallback(payload);
    }
    
    // Parse different message types
    if (payload[0] == '<') {
        // Status report: <Idle|MPos:0.000,0.000,0.000|WPos:0.000,0.000,0.000|...>
        parseStatusReport(payload);
    } else if (strncmp(payload, "[GC:", 4) == 0) {
        // GCode parser state: [GC:G0 G54 G17 G21 G90 G94 M5 M9 T0 F0 S0]
        parseGCodeState(payload);
    } else if (payload[0] == '[') {
        // Other realtime feedback: [MSG:...], [G92:...], etc.
        parseRealtimeFeedback(payload);
    } else if (strncmp(payload, "error:", 6) == 0 || strncmp(payload, "ALARM:", 6) == 0) {
        // Plain-text error/alarm lines, e.g. "error:9" or "ALARM:2"
        strncpy(currentStatus.last_message, payload, sizeof(currentStatus.last_message) - 1);
        currentStatus.last_message[sizeof(currentStatus.last_message) - 1] = '\0';
        
        // For ALARM lines, also populate a dedicated, translated alarm_message so
        // the ALARM popup always shows the actual alarm reason - not whatever
        // unrelated message (e.g. auto-report confirmation) happened to arrive last.
        if (strncmp(payload, "ALARM:", 6) == 0) {
            int code = atoi(payload + 6);
            const char* description = alarmCodeToDescription(code);
            if (description) {
                snprintf(currentStatus.alarm_message, sizeof(currentStatus.alarm_message),
                         "Alarm %d: %s", code, description);
            } else {
                snprintf(currentStatus.alarm_message, sizeof(currentStatus.alarm_message),
                         "Alarm %d", code);
            }
            Serial.printf("[FluidNC] Alarm message: %s\n", currentStatus.alarm_message);
        }
    }
}

void FluidNCClient::onEventsCallback(WebsocketsEvent event, String data) {
    switch(event) {
        case WebsocketsEvent::ConnectionOpened:
            LOG_PRINTLN("[FluidNC] WebSocket connected");
            rxLineBuffer = "";
            // Don't set is_connected yet - wait for first status report
            currentStatus.state = STATE_IDLE;
            currentStatus.last_update_ms = millis();
            
            // Initialize polling timestamps to allow immediate fallback polling if auto-reporting fails
            lastPollingMs = millis() - 1000;
            lastGCodePollMs = millis() - 10000;

            sendStartupCommands();
            break;
            
        case WebsocketsEvent::ConnectionClosed:
            LOG_PRINTLN("[FluidNC] WebSocket disconnected");
            rxLineBuffer = "";
            
            // Set flag to prevent re-entrant close() calls
            isHandlingDisconnect = true;
            
            // Only show popup if we've ever successfully received a status report
            if (everConnectedSuccessfully) {
                // Build error message
                char error_msg[256];
                snprintf(error_msg, sizeof(error_msg), 
                        "Lost connection to machine.\n\nCheck network connection and\nmachine power, then restart.");
                
                // Show error dialog
                UICommon::showConnectionErrorDialog("Machine Disconnected", error_msg);
            }
            
            currentStatus.is_connected = false;
            currentStatus.state = STATE_DISCONNECTED;
            
            // Clear flag after handling disconnect
            isHandlingDisconnect = false;
            break;
            
        case WebsocketsEvent::GotPing:
            LOG_PRINTLN("[FluidNC] Received ping");
            break;
            
        case WebsocketsEvent::GotPong:
            LOG_PRINTLN("[FluidNC] Received pong");
            break;
    }
}

void FluidNCClient::parseStatusReport(const char* message) {
    // Example: <Idle|MPos:0.000,0.000,0.000|FS:0,0|Ov:100,100,100>
    // Or with WCO: <Idle|MPos:0.000,0.000,0.000|FS:0,0|WCO:0.000,0.000,0.000>
    
    // If we receive a status report while auto-reporting was attempted, mark it as enabled
    if (autoReportingAttempted && !autoReportingEnabled) {
        autoReportingEnabled = true;
        autoReportingAttempted = false;  // Clear the attempt flag
        LOG_PRINTLN("[FluidNC] ✓ Auto-reporting confirmed (status received)");
    }
    
    // If we receive ANY status report and not connected yet, mark as connected
    // This handles both auto-reporting and fallback polling
    if (!currentStatus.is_connected) {
        currentStatus.is_connected = true;
        LOG_PRINTLN("[FluidNC] ✓ Connection established (status received)");
        
        // Hide connecting popup
        UICommon::hideConnectingPopup();
        
        // Also hide error dialog if showing
        UICommon::hideConnectionErrorDialog();
    }
    
    // Only log status every 5 seconds to reduce spam
    static uint32_t lastStatusLog = 0;
    uint32_t now = millis();
    if (now - lastStatusLog >= 5000) {
        LOG_PRINTF("[FluidNC] Status update (5s): %s\n", message);
        lastStatusLog = now;
    }
    
    currentStatus.last_update_ms = millis();
    
    // Mark that we've successfully received at least one status report
    // This flag is used to distinguish between initial connection handshake failures
    // and actual disconnections after successful communication
    if (!everConnectedSuccessfully) {
        everConnectedSuccessfully = true;
        LOG_PRINTLN("[FluidNC] ✓ First status report received - connection validated");
    }
    
    // Track previous state for state change detection
    static MachineState previousState = STATE_DISCONNECTED;
    MachineState newState = currentStatus.state;
    
    // Parse machine state
    if (strstr(message, "<Idle")) {
        newState = STATE_IDLE;
    } else if (strstr(message, "<Run")) {
        newState = STATE_RUN;
    } else if (strstr(message, "<Hold")) {
        newState = STATE_HOLD;
    } else if (strstr(message, "<Jog")) {
        newState = STATE_JOG;
    } else if (strstr(message, "<Alarm")) {
        newState = STATE_ALARM;
    } else if (strstr(message, "<Door")) {
        newState = STATE_DOOR;
    } else if (strstr(message, "<Check")) {
        newState = STATE_CHECK;
    } else if (strstr(message, "<Home")) {
        newState = STATE_HOME;
    } else if (strstr(message, "<Sleep")) {
        newState = STATE_SLEEP;
    }
    
    // Detect state change to IDLE from HOLD or RUN - retry auto-reporting
    if (!isClassicGrbl() && newState == STATE_IDLE && (previousState == STATE_HOLD || previousState == STATE_RUN)) {
        if (!autoReportingEnabled) {
            LOG_PRINTLN("[FluidNC] Machine returned to IDLE - retrying auto-reporting");
            attemptEnableAutoReporting();
        }
    }
    
    // Update state and track for next comparison
    currentStatus.state = newState;
    previousState = newState;
    
    // Parse machine position (MPos:x,y,z,a)
    const char* mpos = strstr(message, "MPos:");
    if (mpos) {
        // Try parsing 4 values (X,Y,Z,A), but allow 3 values (X,Y,Z) for machines without A-axis
        int parsed = sscanf(mpos + 5, "%f,%f,%f,%f",
                           &currentStatus.mpos_x, &currentStatus.mpos_y,
                           &currentStatus.mpos_z, &currentStatus.mpos_a);
        if (parsed == 3) {
            // Only 3 axes parsed - machine doesn't have A-axis, set to 0
            currentStatus.mpos_a = 0.0f;
        }
    }
    
    // Parse work coordinate offset (WCO:x,y,z,a) - sent periodically by FluidNC
    const char* wco = strstr(message, "WCO:");
    if (wco) {
        if (isGrblCommissioning()) frameOffsetSeen = false;
        // Try parsing 4 values (X,Y,Z,A), but allow 3 values (X,Y,Z) for machines without A-axis
        int parsed = sscanf(wco + 4, "%f,%f,%f,%f",
                           &currentStatus.wco_x, &currentStatus.wco_y,
                           &currentStatus.wco_z, &currentStatus.wco_a);
        if (isGrblCommissioning() && parsed >= 3 && std::isfinite(currentStatus.wco_x) &&
            std::isfinite(currentStatus.wco_y) && std::isfinite(currentStatus.wco_z)) {
            frameOffsetSeen = true;
            frameOffsetMs = millis();
        }
        if (parsed == 3) {
            // Only 3 axes parsed - machine doesn't have A-axis, set to 0
            currentStatus.wco_a = 0.0f;
        }
        LOG_PRINTF("[FluidNC] WCO updated: (%.3f,%.3f,%.3f,%.3f)\n",
                      currentStatus.wco_x, currentStatus.wco_y, currentStatus.wco_z, currentStatus.wco_a);
    }
    
    // Calculate work position: WPos = MPos - WCO
    // FluidNC typically only sends MPos in every status report, but includes WCO periodically
    currentStatus.wpos_x = currentStatus.mpos_x - currentStatus.wco_x;
    currentStatus.wpos_y = currentStatus.mpos_y - currentStatus.wco_y;
    currentStatus.wpos_z = currentStatus.mpos_z - currentStatus.wco_z;
    currentStatus.wpos_a = currentStatus.mpos_a - currentStatus.wco_a;
    
    // Parse work position directly (WPos:x,y,z,a) - rarely sent, but handle it
    const char* wpos = strstr(message, "WPos:");
    if (wpos) {
        // Try parsing 4 values (X,Y,Z,A), but allow 3 values (X,Y,Z) for machines without A-axis
        int parsed = sscanf(wpos + 5, "%f,%f,%f,%f",
                           &currentStatus.wpos_x, &currentStatus.wpos_y,
                           &currentStatus.wpos_z, &currentStatus.wpos_a);
        if (parsed == 3) {
            // Only 3 axes parsed - machine doesn't have A-axis, set to 0
            currentStatus.wpos_a = 0.0f;
        }
    }
    
    // Parse feed and spindle (FS:feed,spindle)
    const char* fs = strstr(message, "FS:");
    if (fs) {
        sscanf(fs + 3, "%f,%f", &currentStatus.feed_rate, &currentStatus.spindle_speed);
        LOG_PRINTF("[FluidNC] Parsed FS: feed=%.0f, spindle=%.0f\n", 
                      currentStatus.feed_rate, currentStatus.spindle_speed);
    }
    
    // Parse overrides (Ov:feed,rapid,spindle)
    const char* ov = strstr(message, "Ov:");
    if (ov) {
        sscanf(ov + 3, "%f,%f,%f", &currentStatus.feed_override, &currentStatus.rapid_override, &currentStatus.spindle_override);
        LOG_PRINTF("[FluidNC] Parsed Ov: feed=%.0f%%, rapid=%.0f%%, spindle=%.0f%%\n", 
                      currentStatus.feed_override, currentStatus.rapid_override, currentStatus.spindle_override);
    }

    // Parse pin states (Pn:XYZA P) - field only present when pins are active
    currentStatus.pin_limit_x = false;
    currentStatus.pin_limit_y = false;
    currentStatus.pin_limit_z = false;
    currentStatus.pin_limit_a = false;
    currentStatus.pin_probe   = false;
    const char* pn = strstr(message, "Pn:");
    if (pn) {
        const char* p = pn + 3;
        while (*p && *p != '|' && *p != '>') {
            switch (*p) {
                case 'X': currentStatus.pin_limit_x = true; break;
                case 'Y': currentStatus.pin_limit_y = true; break;
                case 'Z': currentStatus.pin_limit_z = true; break;
                case 'A': currentStatus.pin_limit_a = true; break;
                case 'P': currentStatus.pin_probe   = true; break;
            }
            p++;
        }
    }
    
    // Parse SD card file progress (SD:percent,filename)
    const char* sd = isClassicGrbl() ? nullptr : strstr(message, "SD:");
    if (sd) {
        // Extract percent and filename
        float percent = 0;
        char filename_buf[128] = {0};
        
        // Parse: SD:12.5,filename.gcode or SD:100.0,file.nc
        const char* comma = strchr(sd + 3, ',');
        if (comma) {
            sscanf(sd + 3, "%f", &percent);
            strncpy(filename_buf, comma + 1, sizeof(filename_buf) - 1);
            
            // Remove any trailing > or whitespace
            char* end = strchr(filename_buf, '>');
            if (end) *end = '\0';
            end = strchr(filename_buf, '|');
            if (end) *end = '\0';
            
            // Update status
            currentStatus.is_sd_printing = true;
            currentStatus.sd_percent = percent;
            strncpy(currentStatus.sd_filename, filename_buf, sizeof(currentStatus.sd_filename) - 1);
            currentStatus.sd_filename[sizeof(currentStatus.sd_filename) - 1] = '\0';
            
            // Track start time and calculate elapsed time
            if (currentStatus.sd_start_time_ms == 0) {
                currentStatus.sd_start_time_ms = millis();
            }
            currentStatus.sd_elapsed_ms = millis() - currentStatus.sd_start_time_ms;
            
            LOG_PRINTF("[FluidNC] SD Progress: %.1f%% - %s (Elapsed: %lums)\n",
                          percent, currentStatus.sd_filename, currentStatus.sd_elapsed_ms);
        }
    } else if (!isClassicGrbl()) {
        // No SD: field means not printing from SD
        if (currentStatus.is_sd_printing) {
            LOG_PRINTLN("[FluidNC] SD file completed or stopped");
        }
        currentStatus.is_sd_printing = false;
        currentStatus.sd_percent = 0;
        currentStatus.sd_start_time_ms = 0;
        currentStatus.sd_elapsed_ms = 0;
        currentStatus.sd_filename[0] = '\0';
    }
    
    // Parse modal states (Pn:, WCO:, etc.)
    // Note: Full parser state might come in separate $G response
    
    LOG_PRINTF("[FluidNC] Status: State=%d, MPos=(%.3f,%.3f,%.3f,%.3f), WPos=(%.3f,%.3f,%.3f,%.3f)\n",
                  currentStatus.state,
                  currentStatus.mpos_x, currentStatus.mpos_y, currentStatus.mpos_z, currentStatus.mpos_a,
                  currentStatus.wpos_x, currentStatus.wpos_y, currentStatus.wpos_z, currentStatus.wpos_a);
}

void FluidNCClient::parseRealtimeFeedback(const char* message) {
    // Handle realtime feedback messages like [MSG:...], [G92:...], [PRB:...], etc.
    LOG_PRINTF("[FluidNC] Feedback: %s\n", message);
    
    // Check for probe result message: [PRB:x,y,z:success]
    // Example: [PRB:151.000,149.000,-137.505:1] (success=1) or [PRB:0.000,0.000,0.000:0] (failure=0)
    if (strncmp(message, "[PRB:", 5) == 0) {
        float x, y, z;
        int success;
        if (sscanf(message + 5, "%f,%f,%f:%d", &x, &y, &z, &success) == 4) {
            // Update probe tab result display with coordinates
            if (!isClassicGrbl()) UITabControlProbe::updateResult(x, y, z, success != 0);
            
            LOG_PRINTF("[FluidNC] Probe %s at (%.3f, %.3f, %.3f)\n", 
                         success ? "SUCCESS" : "FAILED", x, y, z);
        }
    }
    
    // Parse FluidNC firmware version from $Build/Info response
    // Example: [VER:3.9 FluidNC v3.9.5:]
    if (strncmp(message, "[VER:", 5) == 0) {
        const char* v = strstr(message + 5, " v");
        if (v) {
            v += 2;  // skip " v"
            const char* end = strchr(v, ':');
            if (!end) end = strchr(v, ']');
            if (!end) end = v + strlen(v);
            size_t len = (size_t)(end - v);
            if (len >= sizeof(currentStatus.fluidnc_version)) len = sizeof(currentStatus.fluidnc_version) - 1;
            strncpy(currentStatus.fluidnc_version, v, len);
            currentStatus.fluidnc_version[len] = '\0';
            LOG_PRINTF("[FluidNC] Firmware version: %s\n", currentStatus.fluidnc_version);
        }
    }

    // Check for auto-report confirmation message
    if (strstr(message, "websocket auto report interval set") != nullptr) {
        LOG_PRINTLN("[FluidNC] ✓ Auto-report confirmed - automatic reporting enabled");
        autoReportingEnabled = true;
        
        if (!currentStatus.is_connected) {
            currentStatus.is_connected = true;
            LOG_PRINTLN("[FluidNC] ✓ Connection established");
            
            // Hide connecting popup
            UICommon::hideConnectingPopup();
            
            // Also hide error dialog if showing (connection succeeded after error)
            UICommon::hideConnectionErrorDialog();
        }
    }
    
    // Update last_message for [MSG:INFO...], [MSG:WARN...] and [MSG:ERR...] messages
    if (strncmp(message, "[MSG:INFO", 9) == 0 ||
        strncmp(message, "[MSG:WARN", 9) == 0 ||
        strncmp(message, "[MSG:ERR",  8) == 0) {
        const char* end = strchr(message, ']');
        if (end) {
            // Skip past "[MSG:LEVEL:" by finding the second colon
            const char* first_colon = strchr(message + 1, ':');
            const char* content = first_colon ? strchr(first_colon + 1, ':') : nullptr;
            if (content && content < end) {
                content++;  // skip the colon after the level tag
            } else {
                content = end;  // nothing to extract
            }

            // Trim leading spaces
            while (*content == ' ' && content < end) content++;

            // Strip "MSG" prefix + one extra character, then trim spaces
            if (content + 3 < end && strncmp(content, "MSG", 3) == 0) {
                content += 4;
                while (*content == ' ' && content < end) content++;
            }
            // Strip "PRINT" prefix + one extra character, then trim spaces
            else if (content + 5 < end && strncmp(content, "PRINT", 5) == 0) {
                content += 6;
                while (*content == ' ' && content < end) content++;
            }

            size_t len = (content < end) ? (size_t)(end - content) : 0;
            if (len >= sizeof(currentStatus.last_message)) {
                len = sizeof(currentStatus.last_message) - 1;
            }
            strncpy(currentStatus.last_message, content, len);
            currentStatus.last_message[len] = '\0';
        }
    }
}

void FluidNCClient::parseGCodeState(const char* message) {
    // Example: [GC:G0 G54 G17 G21 G90 G94 M5 M9 T0 F0 S0]
    // Parse modal states from GCode parser state report
    
    LOG_PRINTF("[FluidNC] GCode State: %s\n", message);
    
    // Extract modal values by searching for specific patterns
    const char* ptr = message + 4;  // Skip "[GC:"
    
    // Parse motion mode (G0, G1, G2, G3, G38.2, G38.3, G38.4, G38.5, G80)
    if (const char* g0 = strstr(ptr, "G0 ")) strcpy(currentStatus.modal_motion, "G0");
    else if (const char* g1 = strstr(ptr, "G1 ")) strcpy(currentStatus.modal_motion, "G1");
    else if (const char* g2 = strstr(ptr, "G2 ")) strcpy(currentStatus.modal_motion, "G2");
    else if (const char* g3 = strstr(ptr, "G3 ")) strcpy(currentStatus.modal_motion, "G3");
    else if (const char* g80 = strstr(ptr, "G80")) strcpy(currentStatus.modal_motion, "G80");
    
    // Parse work coordinate system (G54-G59)
    if (strstr(ptr, "G54")) strcpy(currentStatus.modal_wcs, "G54");
    else if (strstr(ptr, "G55")) strcpy(currentStatus.modal_wcs, "G55");
    else if (strstr(ptr, "G56")) strcpy(currentStatus.modal_wcs, "G56");
    else if (strstr(ptr, "G57")) strcpy(currentStatus.modal_wcs, "G57");
    else if (strstr(ptr, "G58")) strcpy(currentStatus.modal_wcs, "G58");
    else if (strstr(ptr, "G59")) strcpy(currentStatus.modal_wcs, "G59");
    
    // Parse plane (G17, G18, G19)
    if (strstr(ptr, "G17")) strcpy(currentStatus.modal_plane, "G17");
    else if (strstr(ptr, "G18")) strcpy(currentStatus.modal_plane, "G18");
    else if (strstr(ptr, "G19")) strcpy(currentStatus.modal_plane, "G19");
    
    // Parse units (G20=inches, G21=mm)
    if (strstr(ptr, "G20")) strcpy(currentStatus.modal_units, "G20");
    else if (strstr(ptr, "G21")) strcpy(currentStatus.modal_units, "G21");
    
    // Parse distance mode (G90=absolute, G91=incremental)
    if (strstr(ptr, "G90")) strcpy(currentStatus.modal_distance, "G90");
    else if (strstr(ptr, "G91")) strcpy(currentStatus.modal_distance, "G91");
    if (strstr(ptr, "G94")) strcpy(currentStatus.modal_feedrate, "G94");
    else if (strstr(ptr, "G93")) strcpy(currentStatus.modal_feedrate, "G93");
    
    // Parse spindle state (M3=CW, M4=CCW, M5=off)
    if (strstr(ptr, "M3 ")) strcpy(currentStatus.modal_spindle, "M3");
    else if (strstr(ptr, "M4 ")) strcpy(currentStatus.modal_spindle, "M4");
    else if (strstr(ptr, "M5")) strcpy(currentStatus.modal_spindle, "M5");
    
    // Parse coolant state (M7=mist, M8=flood, M9=off; both M7 and M8 can be active simultaneously)
    bool hasMist = strstr(ptr, "M7 ") != nullptr;
    bool hasFlood = strstr(ptr, "M8 ") != nullptr;
    if (hasMist && hasFlood) strcpy(currentStatus.modal_coolant, "M7 M8");
    else if (hasMist) strcpy(currentStatus.modal_coolant, "M7");
    else if (hasFlood) strcpy(currentStatus.modal_coolant, "M8");
    else if (strstr(ptr, "M9")) strcpy(currentStatus.modal_coolant, "M9");
    
    // Parse tool number (T0, T1, etc.)
    const char* tool = strstr(ptr, " T");
    if (tool) {
        int toolNum;
        if (sscanf(tool, " T%d", &toolNum) == 1) {
            snprintf(currentStatus.modal_tool, sizeof(currentStatus.modal_tool), "T%d", toolNum);
        }
    }
    
    // Parse feed rate (F) - programmed feed rate in mm/min
    const char* feed = strstr(ptr, " F");
    // GRBL reports live feed and spindle in FS. Modal F/S are programmed values.
    if (feed && !isGrblCommissioning()) {
        float feedValue;
        if (sscanf(feed, " F%f", &feedValue) == 1) {
            // Only update if not already set by status report
            if (currentStatus.feed_rate == 0.0f) {
                currentStatus.feed_rate = feedValue;
            }
        }
    }
    
    // Parse spindle speed (S) - programmed spindle speed in RPM
    const char* spindle = strstr(ptr, " S");
    if (spindle && !isGrblCommissioning()) {
        float spindleValue;
        if (sscanf(spindle, " S%f", &spindleValue) == 1) {
            // Only update if not already set by status report
            if (currentStatus.spindle_speed == 0.0f) {
                currentStatus.spindle_speed = spindleValue;
            }
        }
    }
    
    LOG_PRINTF("[FluidNC] Parsed modals: Motion=%s, WCS=%s, Plane=%s, Units=%s, Distance=%s, Spindle=%s, Coolant=%s, Tool=%s, Feed=%.0f, SpindleSpeed=%.0f\n",
                  currentStatus.modal_motion, currentStatus.modal_wcs, currentStatus.modal_plane,
                  currentStatus.modal_units, currentStatus.modal_distance, currentStatus.modal_spindle,
                  currentStatus.modal_coolant, currentStatus.modal_tool,
                  currentStatus.feed_rate, currentStatus.spindle_speed);
}

float FluidNCClient::extractFloat(const char* str, const char* key) {
    const char* pos = strstr(str, key);
    if (!pos) return 0.0f;
    
    return atof(pos + strlen(key));
}

void FluidNCClient::extractString(const char* str, const char* key, char* dest, size_t maxLen) {
    const char* pos = strstr(str, key);
    if (!pos) {
        dest[0] = '\0';
        return;
    }
    
    pos += strlen(key);
    const char* end = strchr(pos, '|');
    if (!end) end = strchr(pos, '>');
    if (!end) end = pos + strlen(pos);
    
    size_t len = end - pos;
    if (len >= maxLen) len = maxLen - 1;
    
    strncpy(dest, pos, len);
    dest[len] = '\0';
}

void FluidNCClient::processUartLine(char* line) {
    const char* payload = line;
    if (isClassicGrbl()) homeStatus.observe(payload, millis());
    if (isGrblCommissioning()) {
        if (payload[0] == '<' && strchr(payload, '>')) {
            if (strncmp(payload, "<Alarm", 6) == 0) frameOffsetSeen = false;
            if (!commissioningReports && !webReconnect.normal()) {
                commissioningMotion = webReconnect.accept(payload, millis()) &&
                    !syncingStart && !localJob.active() && !benchSetupBusy();
                commissioningResult = commissioningMotion ? "Reconnected; GRBL Idle" :
                    "Reconnect requires fresh Idle with zero feed and spindle and released inputs";
            } else if (!commissioningReports) {
                commissioningMotion = true;
            }
            ++commissioningReports;
            commissioningLastStatus = millis();
            strlcpy(commissioningStatus, payload, sizeof(commissioningStatus));
        } else {
            if (strncmp(payload, "Grbl ", 5) == 0 || strncmp(payload, "ALARM:", 6) == 0) {
                webReconnect.cancel();
                if (strncmp(payload, "Grbl ", 5) == 0) commissioningMotion = false;
                frameOffsetSeen = false;
            }
            strlcpy(commissioningReply, payload, sizeof(commissioningReply));
            if (strncmp(payload, "error:", 6) == 0 || strncmp(payload, "ALARM:", 6) == 0)
                strlcpy(commissioningError, payload, sizeof(commissioningError));
            if (strncmp(payload, "[VER:", 5) == 0 || strncmp(payload, "Grbl ", 5) == 0)
                strlcpy(commissioningVersion, payload, sizeof(commissioningVersion));
            if (commissioningSettingsRequested && !commissioningSettingsComplete) {
                int number = 0;
                float value = 0;
                if (sscanf(payload, "$%d=%f", &number, &value) == 2 && std::isfinite(value)) {
                    for (size_t i = 0; i < sizeof(commissioningSettingIds) / sizeof(int); ++i) {
                        if (commissioningSettingIds[i] == number) {
                            commissioningSettings[i] = value;
                            commissioningSettingSeen[i] = true;
                            break;
                        }
                    }
                }
                if (strcmp(payload, "ok") == 0 &&
                    commissioningSettingSeen[13] && commissioningSettingSeen[14] && commissioningSettingSeen[15])
                    commissioningSettingsComplete = true;
            }
        }
    }
    if (isClassicGrbl()) {
        if (terminal.busy()) {
            if (terminalCallback && payload[0]!='<' && terminal.phase!=GrblTerminal::Phase::barrier)
                terminalCallback(payload);
            if (static_cast<int32_t>(millis()-setupDeadline)>=0)
                terminal.fail("Timed out. Check $$ before retrying a write.");
            const bool safe = stickAllowed(currentStatus) && !UITabControlJoystick::padArmed() &&
                !strncmp(payload,"<Idle|",6) && !strstr(payload,"|Pn:") &&
                (strstr(payload,"|FS:0,0|") || strstr(payload,"|FS:0,0>"));
            if (const char *out=terminal.receive(payload, terminal.writing ? safe : currentStatus.isIdle())) {
                if (terminal.saving()) {
                    // Never authorize a later move or frame from pre-write settings.
                    commissioningSettingsComplete=false;
                    memset(commissioningSettingSeen,0,sizeof(commissioningSettingSeen));
                    commissioningSettingsRequested=millis();
                    frameOffsetSeen=false;
                    homeStatus.invalidate("Settings edited. Verify homing and axis calibration.");
                }
                if (!localIO.write(out)) terminal.fail("Serial write failed. Check $$ before retrying.");
            }
        }
        if (setupReply != SetupReply::none) {
            if (strncmp(payload, "error:", 6) == 0 || strncmp(payload, "ALARM:", 6) == 0 ||
                strncmp(payload, "Grbl ", 5) == 0) {
                if (owner != Stick::none) rejectedStick = owner;
                if (isGrblCommissioning()) commissioningResult = "GRBL rejected or interrupted setup";
                if (probing) probeResult = probeOffsetSaved ? "Offset saved; retract failed" : "GRBL rejected probing";
                if (probing && strncmp(payload, "error:", 6) == 0 &&
                    (setupReply == SetupReply::probe || setupReply == SetupReply::probePosition || setupReply == SetupReply::offset ||
                     setupReply == SetupReply::retract)) {
                    sendSetupLine(SetupReply::restore, "G90 G0\n");
                } else {
                    probing = false;
                    owner = Stick::none;
                    setupReply = SetupReply::none;
                }
            } else if (setupReply == SetupReply::barrier || setupReply == SetupReply::drainBarrier) {
                if (strncmp(payload, "[VER:", 5) == 0) sawSetupBuildInfo = true;
                else if (sawSetupBuildInfo && strcmp(payload, "ok") == 0) {
                    if (setupReply == SetupReply::drainBarrier ||
                        (owner != Stick::none && (millis()-lastInput > 150 || !stickAllowed(currentStatus)))) {
                        if (owner != Stick::none) rejectedStick = owner;
                        owner = Stick::none;
                        setupReply = SetupReply::none;
                    } else if (pendingSetupLine == "$X\n" &&
                               (!commissioningMotionEnabled() || currentStatus.state != STATE_ALARM ||
                                !PanelActions::unlockAllowed(commissioningStatus,millis()-commissioningLastStatus))) {
                        setupReply = SetupReply::none;
                        commissioningResult = "Unlock cancelled: alarm or inputs changed";
                    } else if (probing) sendSetupLine(SetupReply::probeCheck, "$G\n");
                    else if (setupRotary) sendSetupLine(SetupReply::rotaryStatus, "?");
                    else if (setupWorkOrigin) {
                        setupDeadline = millis() + 4000;
                        sendSetupLine(SetupReply::originStatus, "?");
                    }
                    else sendSetupLine(SetupReply::command, pendingSetupLine.c_str());
                }
            } else if (setupReply == SetupReply::probeCheck && strcmp(payload, "ok") == 0) {
                char expectedWcs[5];
                snprintf(expectedWcs, sizeof(expectedWcs), "G%d", 53 + probeWcs);
                if (!currentStatus.isIdle() || currentStatus.pin_probe ||
                    strcmp(currentStatus.modal_wcs, expectedWcs) != 0 ||
                    strcmp(currentStatus.modal_units, "G21") != 0 ||
                    strcmp(currentStatus.modal_distance, "G90") != 0 ||
                    strcmp(currentStatus.modal_feedrate, "G94") != 0 ||
                    strcmp(currentStatus.modal_spindle, "M5") != 0) {
                    probing = false;
                    owner = Stick::none;
                    setupReply = SetupReply::none;
                    probeResult = "Probe requires idle GRBL, unchanged WCS, released plate, metric absolute mode and spindle off";
                } else {
                    probeMetricReport = false;
                    sendSetupLine(SetupReply::probeSettings, "$$\n");
                }
            } else if (setupReply == SetupReply::probeSettings) {
                // Match the numeric setting as diagnostics do. Some GRBL builds
                // print zero with decimal places or append a setting description.
                float reportUnits;
                if (sscanf(payload, "$13=%f", &reportUnits) == 1)
                    probeMetricReport = reportUnits == 0.0f;
                if (strcmp(payload, "ok") == 0) {
                    if (!probeMetricReport || !currentStatus.isIdle() || currentStatus.pin_probe) {
                        probing = false;
                        owner = Stick::none;
                        setupReply = SetupReply::none;
                        probeResult = "Probe requires metric GRBL position reporting ($13=0), idle and released plate";
                    } else if (sendSetupLine(SetupReply::probe, pendingSetupLine.c_str())) {
                        probeResult = "Probing Z";
                    }
                }
            } else if (setupReply == SetupReply::probe) {
                if (strncmp(payload, "[PRB:", 5) == 0) {
                    // Genmitsu reports an A coordinate in addition to X, Y and Z.
                    float px, py, pz, pa;
                    int success;
                    int end = 0;
                    sscanf(payload, "[PRB:%f,%f,%f:%d]%n", &px, &py, &pz, &success, &end);
                    if (end == 0) {
                        sscanf(payload, "[PRB:%f,%f,%f,%f:%d]%n", &px, &py, &pz, &pa, &success, &end);
                    }
                    probeReportReceived = end > 0 && payload[end] == '\0' && std::isfinite(pz) &&
                                          (success == 0 || success == 1);
                    probeContact = probeReportReceived && success == 1;
                    if (probeContact) probeTriggerZ = pz;
                }
                if (strcmp(payload, "ok") == 0) {
                    if (probeContact) {
                        sendSetupLine(SetupReply::probePosition, "?");
                    } else {
                        probeResult = probeReportReceived ? "No contact; Z offset unchanged" :
                                      "No usable GRBL probe report; Z offset unchanged";
                        sendSetupLine(SetupReply::restore, "G90 G0\n");
                    }
                }
            } else if (setupReply == SetupReply::probePosition && strncmp(payload, "<Idle|", 6) == 0) {
                const char *machine = strstr(payload, "|MPos:");
                float mx, my, stoppedZ;
                if (!machine || sscanf(machine + 6, "%f,%f,%f", &mx, &my, &stoppedZ) != 3 ||
                    !std::isfinite(stoppedZ) || std::fabs(stoppedZ - probeTriggerZ) > 5) {
                    probeResult = "Could not verify probe contact position; Z offset unchanged";
                    sendSetupLine(SetupReply::restore, "G90 G0\n");
                } else {
                    // L20 uses the current position. Correct for any travel after the trigger.
                    char command[56];
                    snprintf(command, sizeof(command), "G90 G10 L20 P%d Z%.3f\n",
                             probeWcs, probeThickness + stoppedZ - probeTriggerZ);
                    sendSetupLine(SetupReply::offset, command);
                }
            } else if (setupReply == SetupReply::offset && strcmp(payload, "ok") == 0) {
                probeOffsetSaved = true;
                probeResult = "Z offset saved";
                if (probeRetract > 0) {
                    char command[56];
                    snprintf(command, sizeof(command), "$J=G91 G21 Z%.3f F%.3f\n", probeRetract, probeFeed);
                    sendSetupLine(SetupReply::retract, command);
                } else {
                    sendSetupLine(SetupReply::restore, "G90 G0\n");
                }
            } else if (setupReply == SetupReply::retract && strcmp(payload, "ok") == 0) {
                sendSetupLine(SetupReply::restore, "G90 G0\n");
            } else if (setupReply == SetupReply::restore && strcmp(payload, "ok") == 0) {
                setupReply = SetupReply::status;
                localIO.write("?");
            } else if (setupReply == SetupReply::command && strcmp(payload, "ok") == 0) {
                if (owner != Stick::none) {
                    setupReply = SetupReply::jogReady;
                } else {
                    homeStatus.acknowledge();
                    setupReply = refreshSetupWcs ? SetupReply::parser : SetupReply::status;
                    localIO.write(refreshSetupWcs ? "$G\n" : "?");
                }
            } else if (setupReply == SetupReply::parser && strcmp(payload, "ok") == 0) {
                setupReply = SetupReply::status;
                localIO.write("?");
            } else if (setupReply == SetupReply::status &&
                       (strncmp(payload, "<Idle|", 6) == 0 || strcmp(payload, "<Idle>") == 0)) {
                homeStatus.idle(payload);
                probing = false;
                owner = Stick::none;
                setupReply = SetupReply::none;
                if (isGrblCommissioning()) {
                    commissioningResult = "GRBL returned to Idle";
                }
            }
        }
        if (strncmp(payload, "Grbl ", 5) == 0) cancelledHold = false;
        const bool jobWasActive = localJob.active();
        if (jobWasActive && (strncmp(payload, "<Hold", 5) == 0 || strncmp(payload, "<Door", 5) == 0))
            localIO.uninterrupted = false;
        localJob.receive(payload, millis());
        handleLine(payload);
        if (setupReply == SetupReply::rotaryStatus && payload[0]=='<') {
            float pos[4];
            bool ok = static_cast<int32_t>(setupDeadline-millis())>0 &&
                      rotaryReady(currentStatus,payload,pos);
            for (int i=0;ok && i<4;i++) ok=pos[i]==rotaryStart[i];
            if (ok) {
                setupDeadline=millis()+rotaryTimeoutMs;
                sendSetupLine(SetupReply::command,pendingSetupLine.c_str());
            } else {
                setupReply=SetupReply::none;
                commissioningResult="A jog cancelled: position or machine state changed";
            }
        }
        if (setupReply == SetupReply::originStatus && payload[0] == '<' && strchr(payload, '>')) {
            const auto &s = currentStatus;
            const bool physical = isGrblCommissioning();
            const char *mpos = strstr(payload, "|MPos:");
            float x, y, z;
            const auto targetCheck = verifyCoordinate ?
                PanelActions::verifyTarget(payload,originStart,originOffset) : PanelActions::Check::send;
            const bool safe = targetCheck != PanelActions::Check::reject &&
                static_cast<int32_t>(millis() - setupDeadline) < 0 &&
                (strncmp(payload, "<Idle|", 6) == 0 || strcmp(payload, "<Idle>") == 0) &&
                s.isIdle() && !s.pin_probe && s.spindle_speed == 0 && strcmp(s.modal_spindle, "M5") == 0 &&
                (!physical || (commissioningMotionEnabled() && verifiedFrameSettings() &&
                    frameOffsetSeen && millis() - frameOffsetMs < 4000 && mpos &&
                    sscanf(mpos + 6, "%f,%f,%f", &x, &y, &z) == 3 &&
                    originStart[0] == x && originStart[1] == y && originStart[2] == z &&
                    originOffset[0] == s.wco_x && originOffset[1] == s.wco_y && originOffset[2] == s.wco_z));
            if (safe && targetCheck == PanelActions::Check::wait) {
                // Normal status polling supplies WCO periodically. Keep the original deadline.
            } else if (safe) {
                setupDeadline = millis() + 120000;
                sendSetupLine(SetupReply::command, pendingSetupLine.c_str());
            } else {
                owner = Stick::none;
                setupReply = SetupReply::none;
                if (physical) commissioningResult = "Coordinate move cancelled: position or machine state changed";
            }
        }
        if (syncingStart) {
            if (strncmp(payload, "error:", 6) == 0 || strncmp(payload, "ALARM:", 6) == 0 ||
                strncmp(payload, "Grbl ", 5) == 0) {
                syncingStart = false;
                localIO.close();
            } else if (startStatus == StartStatus::barrier) {
                if (strncmp(payload, "[VER:", 5) == 0) sawBuildInfo = true;
                else if (sawBuildInfo && strcmp(payload, "ok") == 0) startStatus = StartStatus::request;
            } else if (startStatus == StartStatus::waiting && payload[0] == '<' && strchr(payload, '>')) {
                syncingStart = false;
                const bool idle = strncmp(payload, "<Idle|", 6) == 0 || strcmp(payload, "<Idle>") == 0;
                const bool physicalFrame = isGrblCommissioning() && localIO.frame[0][0];
                const char *mpos = physicalFrame ? strstr(payload, "|MPos:") : nullptr;
                float x, y, z;
                const bool frameReady = !physicalFrame ||
                    (verifiedFrameSettings() && frameOffsetSeen && millis() - frameOffsetMs < 4000 &&
                     frameOffsetX == currentStatus.wco_x && frameOffsetY == currentStatus.wco_y && mpos &&
                     sscanf(mpos + 6, "%f,%f,%f", &x, &y, &z) == 3 &&
                     std::fabs(x - frameStartX) <= 0.001f && std::fabs(y - frameStartY) <= 0.001f &&
                     std::fabs(z - frameStartZ) <= 0.001f && currentStatus.spindle_speed == 0);
                if (!idle || currentStatus.state != STATE_IDLE || currentStatus.pin_probe || !frameReady ||
                    static_cast<int32_t>(millis() - syncDeadline) >= 0 ||
                    (isGrblCommissioning() && !commissioningMotionEnabled()) ||
                    !localJob.start(localIO.size(), localIO.frameDrainTimeout, localIO.historyPath.length() != 0)) {
                    localIO.close();
                    strlcpy(currentStatus.last_message,
                            frameReady ? "Start requires a fresh GRBL Idle report" :
                                         "Draw Frame start position or work offset changed",
                            sizeof(currentStatus.last_message));
                } else {
                    localIO.uninterrupted = true;
                }
            }
        }
        return;
    }

    // FluidNC (4.1.1+) repeats [MSG:RST] once a second after it starts, until
    // the pendant sends a complete line. Our setup commands may have gone out
    // before FluidNC was listening (display and FluidNC powered up together),
    // or FluidNC was reset and forgot the report interval: send them again.
    if (strcmp(payload, "[MSG:RST]") == 0) {
        LOG_PRINTLN("[FluidNC] FluidNC (re)started - re-sending setup commands");
        sendStartupCommands();
    }

    // Fire callbacks
    if (messageCallback) {
        messageCallback(payload);
    }
    if (terminalCallback) {
        terminalCallback(payload);
    }

    // Route to same parsers as WebSocket path
    if (payload[0] == '<') {
        parseStatusReport(payload);
        if (isGrblCommissioning() && !localJob.active() && !benchSetupBusy()) trackHome(payload);
    } else if (strncmp(payload, "[GC:", 4) == 0) {
        parseGCodeState(payload);
    } else if (payload[0] == '[') {
        parseRealtimeFeedback(payload);
    } else if (strncmp(payload, "error:", 6) == 0 || strncmp(payload, "ALARM:", 6) == 0) {
        strncpy(currentStatus.last_message, payload, sizeof(currentStatus.last_message) - 1);
        currentStatus.last_message[sizeof(currentStatus.last_message) - 1] = '\0';
    }
}

void FluidNCClient::attemptEnableAutoReporting() {
    LOG_PRINTLN("[FluidNC] Attempting to enable automatic reporting (250ms)");
    sendRaw("$Report/Interval=250\n");
    
    autoReportingAttempted = true;
    autoReportingEnabled = false;  // Will be set true when we receive status
    lastAutoReportAttemptMs = millis();
}

void FluidNCClient::sendStartupCommands() {
    if (isClassicGrbl()) {
        sendRaw("?");
        sendRaw("$G\n");
        if (isGrblCommissioning()) sendRaw("$I\n");
        return;
    }
    // Attempt to enable automatic status reporting
    attemptEnableAutoReporting();

    // Request firmware version info
    sendRaw("$Build/Info\n");

    // Request GCode parser state once: the touchscreen may have booted
    // while the machine was already running, so modals (WCS, plane,
    // units, tool, feed, spindle) must be refreshed immediately.
    sendRaw("$G\n");
}

void FluidNCClient::performFallbackPolling() {
    // If auto-reporting is enabled, no need to poll
    if (autoReportingEnabled) {
        return;
    }
    
    uint32_t now = millis();
    
    // Send status poll ("?") every 1 second
    if (now - lastPollingMs >= 1000) {
        LOG_PRINTLN("[FluidNC] Fallback polling: sending '?'");
        sendRaw("?");
        lastPollingMs = now;
    }
    
    // Send GCode parser state poll ("$G") every 10 seconds
    if (now - lastGCodePollMs >= 10000) {
        LOG_PRINTLN("[FluidNC] Fallback polling: sending '$G'");
        sendRaw("$G\n");
        lastGCodePollMs = now;
    }
}

