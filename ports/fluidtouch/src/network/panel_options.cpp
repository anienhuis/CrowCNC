#include "config.h"
#include "network/panel_actions.h"
#include "network/fluidnc_client.h"
#include "ui/settings_manager.h"
#include "ui/tabs/settings/ui_tab_settings_jog.h"
#include "ui/tabs/settings/ui_tab_settings_probe.h"
#include "ui/tabs/control/ui_tab_control_joystick.h"
#include "ui/tabs/ui_tab_macros.h"
#include "ui/machine_config.h"
#include "ui/wcs_config.h"
#include "core/power_manager.h"
#include <ArduinoJson.h>
#include <WebServer.h>
#include <SD.h>
#include <Preferences.h>
#include <memory>
#ifdef CROWCNC_OWNER_BUILD
#include "../../.pio/lan_update_credentials.h"
#endif

namespace {
using P = PowerManager;
struct PanelOptions {
    int slot;
    MachineConfig machine;
    char names[6][32]{};
    bool locks[6]{};
    MacroConfig macros[MAX_MACROS]{};
    JsonDocument values;
    String key;

    bool read() {
        slot=MachineConfigManager::getSelectedMachineIndex();
        if(!MachineConfigManager::getMachine(slot,machine))return false;
        Preferences prefs;
        if(!prefs.begin(PREFS_SYSTEM_NAMESPACE,true))return false;
        auto g=values["general"].to<JsonObject>();
        g["selection"]=prefs.getBool("show_mach_sel",true);
        g["folders"]=prefs.getBool("folders_on_top",false);
        g["rotate"]=prefs.getUChar("display_rot",0)==2;
        g["spindle"]=prefs.getBool("spindle_ui",true);
        g["frame"]=prefs.getUInt("frame_feed",1000);
        g["x"]=machine.axis_x_enabled;
        g["y"]=machine.axis_y_enabled;
        g["z"]=machine.axis_z_enabled;
        g["a"]=machine.axis_a_enabled;
        auto p=values["power"].to<JsonObject>();
        p["enabled"]=P::isEnabled();
        p["normal"]=P::getNormalBrightness();
        p["dim"]=P::getDimBrightness();
        p["delay"]=P::getDimTimeout();
        p["sleep"]=P::getSleepTimeout();
        p["deep"]=prefs.getUInt("pm_deepsleep",900);
        prefs.end();
        auto j=values["jog"].to<JsonObject>();
        j["timeout"]=UITabControlJoystick::timeoutSeconds();
        j["xyStep"]=machine.jog_xy_step;
        j["zStep"]=machine.jog_z_step;
        j["aStep"]=machine.jog_a_step;
        j["xyFeed"]=machine.jog_xy_feed;
        j["zFeed"]=machine.jog_z_feed;
        j["aFeed"]=machine.jog_a_feed;
        j["xyMax"]=machine.jog_max_xy_feed;
        j["zMax"]=machine.jog_max_z_feed;
        j["aMax"]=machine.jog_max_a_feed;
        j["xyList"]=machine.jog_xy_steps;
        j["zList"]=machine.jog_z_steps;
        j["aList"]=machine.jog_a_steps;
        auto probe=values["probe"].to<JsonObject>();
        probe["feed"]=machine.probe_feed_rate;
        probe["distance"]=machine.probe_max_distance;
        probe["retract"]=machine.probe_retract;
        probe["thickness"]=machine.probe_thickness;
        WCSConfig::loadWCSConfig(slot,names,locks);
        auto wc=values["wcs"].to<JsonObject>();
        for(int i=0;i<6;i++){
            wc[String("label")+i]=names[i];
            wc[String("lock")+i]=locks[i];
        }
        key=String("m")+slot+"_macros";
        if(!prefs.begin(PREFS_NAMESPACE,true))return false;
        if(prefs.getBytesLength(key.c_str())==sizeof(macros))
            prefs.getBytes(key.c_str(),macros,sizeof(macros));
        prefs.end();
        auto buttons=values["macros"].to<JsonObject>();
        for(int i=0;i<MAX_MACROS;i++){
            auto &m=macros[i];
            buttons[String("title")+i]=m.is_configured?m.name:"";
            buttons[String("file")+i]=m.is_configured?m.file_path:"";
            buttons[String("color")+i]=m.is_configured?m.color_index:0;
        }
        values["slot"]=slot;
        return !values.overflowed();
    }

    // Detect edits made on the touchscreen or another browser since loading.
    String revision(){
        String snapshot;
        serializeJson(values,snapshot);
        uint32_t h=2166136261U;
        for(char c:snapshot)h=(h^uint8_t(c))*16777619U;
        return String(h,HEX);
    }

    const char* save(const String &group,JsonObject v){
        auto number=[&](const char *k,double lo,double hi,bool integer=true){
            double x=v[k].as<double>();
            return (integer?v[k].is<int>():v[k].is<double>()) && x>=lo && x<=hi;
        };
        auto choice=[&](const char *k,std::initializer_list<int> choices){
            for(int i:choices)if(v[k].is<int>() && v[k].as<int>()==i)return true;
            return false;
        };
        auto text=[&](String k,char *out,size_t cap){
            if(!v[k].is<const char*>())return false;
            const char *s=v[k];
            if(strlen(s)>=cap || strlen(s)!=v[k].as<JsonString>().size())return false;
            for(auto c=s;*c;c++)if((unsigned char)*c<32)return false;
            strcpy(out,s);
            return true;
        };
        Preferences prefs;
        auto &m=machine;
        if(group=="general"){
            for(auto k:{"selection","folders","rotate","spindle","x","y","z","a"})
                if(!v[k].is<bool>())return "Invalid switch";
            if(!choice("frame",{250,500,750,1000,1250,1500,1750,2000}))return "Invalid frame feed";
            m.axis_x_enabled=v["x"];m.axis_y_enabled=v["y"];
            m.axis_z_enabled=v["z"];m.axis_a_enabled=v["a"];
            if(!prefs.begin(PREFS_SYSTEM_NAMESPACE,false) ||
               !prefs.putBool("show_mach_sel",v["selection"]) ||
               !prefs.putBool("folders_on_top",v["folders"]) ||
               !prefs.putBool("spindle_ui",v["spindle"]) ||
               !prefs.putUChar("display_rot",v["rotate"].as<bool>()?2:0) ||
               !prefs.putUInt("frame_feed",v["frame"]))return "Display settings write failed";
            prefs.end();
            if(!MachineConfigManager::saveMachine(slot,m))return "Axis settings write failed";
        }else if(group=="power"){
            if(!v["enabled"].is<bool>() || !choice("normal",{25,50,75,100}) ||
               !choice("dim",{5,10,25,50}) || !choice("delay",{0,15,30,45,60,90,120,300}) ||
               !choice("sleep",{0,60,120,300,600,900,1800,3600}) ||
               !choice("deep",{0,300,600,900,1800,3600,5400}))return "Invalid power option";
            int dim=v["delay"], sleep=v["sleep"], deep=v["deep"];
            if(dim && sleep && sleep<dim+10)return "Screen off must follow dimming by at least 10 seconds";
            if(deep && deep<sleep+60)return "Deep sleep must follow screen off by at least 60 seconds";
            P::setEnabled(v["enabled"]);P::setNormalBrightness(v["normal"]);
            P::setDimBrightness(v["dim"]);P::setDimTimeout(dim);P::setSleepTimeout(sleep);
            P::setDeepSleepTimeout(deep);P::saveSettings();P::applyNormalBrightness();
        }else if(group=="jog"){
            if(!choice("timeout",{20,30}) || !number("xyStep",.1,500,false) ||
               !number("zStep",.1,100,false)|| !number("aStep",.1,RotaryJog::maxStep,false) ||
               !number("xyFeed",100,10000)||!number("zFeed",50,5000)||!number("aFeed",50,5000)||
               !number("xyMax",100,15000)||!number("zMax",50,10000)||!number("aMax",50,10000))
                return "Invalid jog value";
            auto steps=[&](const char *k,char *out,int max){
                if(!text(k,out,64))return false;
                const char *s=out;
                while(max-->0){
                    const char* t=s;
                    while(*t && *t!=','){if(!strchr("0123456789. ",*t))return false;t++;}
                    char *end;
                    double x=strtod(s,&end);
                    while(*end==' ')end++;
                    if(x<=0||x>10000||end!=t)return false;
                    if(!*t)return true;
                    s=t+1;
                }
                return false;
            };
            if(!steps("xyList",m.jog_xy_steps,6)||!steps("zList",m.jog_z_steps,5)||
               !steps("aList",m.jog_a_steps,RotaryJog::count))return "Invalid step list";
            float rotarySteps[RotaryJog::count];
            if(!RotaryJog::parse(m.jog_a_steps,rotarySteps))return "Use 1 to 6 A steps from 0.001 to 90 degrees.";
            m.jog_xy_step=v["xyStep"];m.jog_z_step=v["zStep"];m.jog_a_step=v["aStep"];
            m.jog_xy_feed=v["xyFeed"];m.jog_z_feed=v["zFeed"];m.jog_a_feed=v["aFeed"];
            m.jog_max_xy_feed=v["xyMax"];m.jog_max_z_feed=v["zMax"];m.jog_max_a_feed=v["aMax"];
            if(!MachineConfigManager::saveMachine(slot,m))return "Jog write failed";
            if(v["timeout"].as<unsigned>()!=UITabControlJoystick::timeoutSeconds() &&
               !UITabControlJoystick::setTimeoutSeconds(v["timeout"]))return "Pad timeout write failed";
            UITabSettingsJog::loadPreferences();
        }else if(group=="probe"){
            if(!number("feed",10,5000)||!number("distance",1,500)||!number("retract",0,100)||
               !number("thickness",0,100,false))return "Invalid probe value";
            m.probe_feed_rate=v["feed"];m.probe_max_distance=v["distance"];
            m.probe_retract=v["retract"];m.probe_thickness=v["thickness"];
            if(!MachineConfigManager::saveMachine(slot,m))return "Probe write failed";
            UITabSettingsProbe::loadPreferences();
        }else if(group=="wcs"){
            for(int i=0;i<6;i++){
                if(!text(String("label")+i,names[i],32)||!v[String("lock")+i].is<bool>())
                    return "Invalid work offset label or lock";
                locks[i]=v[String("lock")+i];
            }
            WCSConfig::saveWCSConfig(slot,names,locks);
        }else if(group=="macros"){
            for(int i=0;i<MAX_MACROS;i++){
                auto &button=macros[i];
                if(!text(String("file")+i,button.file_path,128)||
                   !text(String("title")+i,button.name,32)||
                   !number((String("color")+i).c_str(),0,7))return "Invalid macro button";
                button.is_configured=button.file_path[0]!=0;
                button.color_index=v[String("color")+i];
                if(button.is_configured && (!button.name[0]||!PanelActions::macroFile(button.file_path)))
                    return "Choose a Macro- file and enter a button name";
                if(!button.is_configured && button.name[0])return "Clear the name or choose a macro";
            }
            if(!prefs.begin(PREFS_NAMESPACE,false)||prefs.putBytes(key.c_str(),macros,sizeof(macros))!=sizeof(macros))
                return "Macro write failed";
        }else return "Unknown group";
        return nullptr;
    }
};

bool settingsBusy(){
    const auto &s=FluidNCClient::getStatus();
    return s.is_sd_printing || FluidNCClient::benchSetupBusy() || UITabControlJoystick::padArmed() ||
           !strcmp(FluidNCClient::localGrblJobState(),"starting") || (s.is_connected && !s.isIdle());
}
}

void registerPanelOptions(WebServer &server){
    server.on("/jobs/preferences",HTTP_GET,[&server]{
        if(settingsBusy())return server.send(409,"text/plain","Wait for Idle and disarm the joystick.");
        std::unique_ptr<PanelOptions> data(new PanelOptions);
        if(!data->read())return server.send(503,"text/plain","Machine settings unavailable.");
        String rev=data->revision();
        data->values["revision"]=rev;
        String body;
        serializeJson(data->values,body);
        server.sendHeader("Cache-Control","no-store");
        server.send(200,"application/json",body);
    });
    server.on("/jobs/preferences",HTTP_POST,[&server]{
        if(server.header("X-CrowPanel-Action")!="1")return server.send(403,"text/plain","Use the local dashboard.");
        if(settingsBusy())return server.send(409,"text/plain","Wait for Idle and disarm the joystick.");
        String group=server.arg("group");
        if(group=="restart"||group=="clear"){
#ifdef CROWPANEL_OTA_PASSWORD
            if(!server.header("Authorization").startsWith("Digest ")||!server.authenticate("admin",CROWPANEL_OTA_PASSWORD)){
                server.requestAuthentication(DIGEST_AUTH,"CrowPanel firmware");
                return;
            }
#else
            return server.send(403,"text/plain","Requires administrator authentication.");
#endif
            if(server.arg("confirm")!=group)return server.send(422,"text/plain","Confirmation required.");
            if(group=="clear")SettingsManager::clearAllSettings();
            server.send(200,"text/plain","Panel restarting. Reload after it reconnects.");
            delay(300);
            ESP.restart();
            return;
        }
        if(group=="export"){
            if(server.arg("confirm")!="export")return server.send(422,"text/plain","Confirmation required.");
            bool ok=SettingsManager::exportSettings();
            return server.send(ok?200:500,"text/plain",ok?"Saved /fluidtouch_settings.json on Display SD.":"Backup failed. Check Display SD.");
        }
        std::unique_ptr<PanelOptions> data(new PanelOptions);
        if(!data->read())return server.send(503,"text/plain","Machine settings unavailable.");
        if(data->revision()!=server.arg("revision"))return server.send(409,"text/plain","Settings changed. Reload settings before saving.");
        JsonDocument input;
        String payload=server.arg("values");
        if(payload.length()>4096 || deserializeJson(input,payload) || !input.is<JsonObject>())
            return server.send(422,"text/plain","Invalid settings.");
        if(const char *error=data->save(group,input.as<JsonObject>()))
            return server.send(422,"text/plain",error);
        server.send(200,"text/plain","Saved. Restart the panel to refresh all touchscreen controls.");
    });
}
