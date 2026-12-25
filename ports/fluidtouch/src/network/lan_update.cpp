#include "network/lan_update.h"
#include <WebServer.h>

// Community builds use USB for all updates.
void LanUpdate::finishClient() {}
void LanUpdate::registerRoutes(WebServer &server) {
    server.on("/firmware", HTTP_GET, [&server] {
        server.send(403, "text/plain", "CrowCNC preview uses USB updates only.");
    });
}
