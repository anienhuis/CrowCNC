#pragma once

class WebServer;

namespace LanJobs {
// Mount the existing pendant SD through FluidTouch's storage initialization.
void registerRoutes(WebServer &server);
void finishClient();
bool connectSavedBenchNetwork();
}
