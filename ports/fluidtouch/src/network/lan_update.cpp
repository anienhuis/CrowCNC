#include "network/lan_update.h"
#include "network/fluidnc_client.h"
#include <Update.h>
#include <WebServer.h>
#include <esp_random.h>

#ifdef CROWCNC_OWNER_BUILD
#include "../../.pio/lan_update_credentials.h"
#endif

namespace {
#ifdef CROWPANEL_OTA_PASSWORD
constexpr char user[] = "admin";
constexpr char realm[] = "CrowPanel firmware";
char uploadToken[33];
bool writing = false;
bool complete = false;
int result = 400;

bool authenticated(WebServer &server) {
    return server.header("Authorization").startsWith("Digest ") &&
           server.authenticate(user, CROWPANEL_OTA_PASSWORD);
}

bool canUpdate() {
    const auto &status = FluidNCClient::getStatus();
    return !status.is_sd_printing && !FluidNCClient::benchSetupBusy() &&
           strcmp(FluidNCClient::localGrblJobState(), "starting") != 0 &&
           (!status.is_connected || status.isIdle());
}
#endif
}

void LanUpdate::finishClient() {
#ifdef CROWPANEL_OTA_PASSWORD
    if (writing) Update.abort();
    writing = complete = false;
    result = 400;
#endif
}

void LanUpdate::registerRoutes(WebServer &server) {
#ifdef CROWPANEL_OTA_PASSWORD
    snprintf(uploadToken, sizeof(uploadToken), "%08lx%08lx%08lx%08lx",
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
    server.on("/firmware", HTTP_GET, [&server] {
        if (!authenticated(server)) {
            server.requestAuthentication(DIGEST_AUTH, realm);
            return;
        }
        server.sendHeader("Cache-Control", "no-store");
        server.send(200, "text/html; charset=utf-8",
            String(R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>CrowPanel firmware</title><link rel="icon" type="image/svg+xml" href="/panel.svg"><style>
:root{color-scheme:dark}body{max-width:36rem;margin:2rem auto;padding:0 1rem;font:1rem system-ui}
form{display:grid;gap:.8rem}button,input{font:inherit}button{min-height:44px;justify-self:start}
</style><h1>CrowPanel firmware</h1>
<form method="post" enctype="multipart/form-data">
<label for="image">CrowPanel firmware.bin</label>
<input id="image" name="firmware" type="file" accept=".bin" required>
<button>Install firmware</button><output role="status"></output></form>
<p><a href="/jobs">Back to dashboard</a></p><script>
const form=document.querySelector('form'), image=document.querySelector('#image');
const button=form.querySelector('button'), outcome=form.querySelector('output');
form.onsubmit=async event=>{
  event.preventDefault();
  if(!image.files.length||button.disabled)return;
  button.disabled=true;
  outcome.textContent='Uploading firmware…';
  try{
    const response=await fetch('/firmware?size='+image.files[0].size+'&token=)html") +
    uploadToken + R"html(',{method:'POST',body:new FormData(form)});
    outcome.textContent=await response.text();
    if(!response.ok)button.disabled=false;
  }catch{outcome.textContent='Connection lost. Check whether the panel rebooted.';button.disabled=false;}
};
</script></html>)html");
    });
    server.on("/firmware", HTTP_POST, [&server] {
        if (result == 401) {
            server.requestAuthentication(DIGEST_AUTH, realm);
            return;
        }
        if (result == 200 && complete && Update.end()) {
            writing = false;
            server.send(200, "text/plain", "Firmware installed. The panel is restarting.");
            delay(300);
            ESP.restart();
            return;
        }
        server.send(result == 200 ? 422 : result, "text/plain",
                    result == 409 ? "Stop motion or the active job before updating." :
                    result == 403 ? "Reload the firmware page before uploading." :
                    "Firmware rejected. Choose a complete CrowPanel firmware.bin.");
    }, [&server] {
        HTTPUpload &upload = server.upload();
        switch (upload.status) {
            case UPLOAD_FILE_START: {
                if (writing || complete) {
                    result = 400;
                    return;
                }
                if (!authenticated(server)) {
                    result = 401;
                    return;
                }
                if (!server.arg("token").equalsConstantTime(uploadToken)) {
                    result = 403;
                    return;
                }
                if (!canUpdate()) {
                    result = 409;
                    return;
                }
                const String requestedSize = server.arg("size");
                char *end = nullptr;
                const unsigned long size = strtoul(requestedSize.c_str(), &end, 10);
                if (!size || *end || upload.name != "firmware") return;
                writing = Update.begin(size, U_FLASH);
                result = writing ? 200 : 422;
                break;
            }
            case UPLOAD_FILE_WRITE:
                if (writing && result == 200 &&
                    Update.write(upload.buf, upload.currentSize) != upload.currentSize) result = 422;
                break;
            case UPLOAD_FILE_END:
                complete = writing && result == 200;
                break;
            case UPLOAD_FILE_ABORTED:
                finishClient();
                break;
        }
    });
#else
    server.on("/firmware", HTTP_GET, [&server] {
        server.send(403, "text/plain", "CrowCNC preview uses USB updates only.");
    });
#endif
}
