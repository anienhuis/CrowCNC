#pragma once

class WebServer;

namespace LanUpdate {
void registerRoutes(WebServer &server);
void finishClient();
}
