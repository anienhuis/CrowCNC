// Offline fixture. The runner supplies the production Wi-Fi function without device headers.
#include <cstdint>
#include <cstdlib>
#include <cctype>
#include <string>
#include <cassert>
#include <cstring>
#include <cstdio>
using StringBase=std::string;
struct String:std::string {
 using std::string::string;
 String(const std::string&s):std::string(s){}
 bool isEmpty()const{return empty();}
 int indexOf(char c)const{return (int)find(c);}
 String substring(int i,int j=-1)const{return substr(i,j-i);}
};
uint32_t t=0;
auto millis(){return t;}
void delay(unsigned d){t+=d;}
unsigned esp_random(){static unsigned r=8;return ++r;}
String store,token,oldValue;
bool sendForm,good,ap,sta;
int click;
struct Preferences {
 bool legacy=false;
 bool begin(const char* name,bool ro){legacy=std::string(name)=="pendant-wifi";assert(!legacy || ro);return true;}
 void end(){}
 String getString(const char*,const char* = ""){return legacy?oldValue:store;}
 size_t putString(const char*,String s){assert(!legacy);store=s;return s.size();}
};
enum {WIFI_OFF,WIFI_AP,WIFI_STA,WL_CONNECTED,HTTP_GET,HTTP_POST,LV_ALIGN_CENTER,LV_ALIGN_BOTTOM_MID,LV_EVENT_CLICKED,LV_TEXT_ALIGN_CENTER}; int lv_font_montserrat_20;
struct Address{String toString(){return "local";}};
struct Net{
 void persistent(bool){}
 void mode(int m){ap=m==WIFI_AP;sta=m==WIFI_STA;}
 void setAutoReconnect(bool){}
 void begin(const char*,const char*){assert(!ap&&sta);}
 int status(){return good&&sta?WL_CONNECTED:0;}
 bool softAP(String n,String p,int,bool,int){assert(!sta&&n.size()==13&&p.size()==14);return true;}
 Address softAPIP(){return {};}
 Address localIP(){return {};}
 void softAPdisconnect(bool){ap=false;}
}WiFi;
#include <functional>
struct WebServer{
 WebServer(int){}
 std::function<void()> get,post;
 void on(String path,int m,std::function<void()> fn){assert(path=="/"||path=="/save");(m==HTTP_GET?get:post)=fn;}
 void sendHeader(String,String){}
 void send(int code,String,String s){
 assert(code==200);
 auto i=s.find("value=\"");
 if(i!=s.npos) token=s.substr(i+7,26);
 }
 String arg(String key){return key=="token"?token:String(11,'x');}
 void handleClient(){assert(ap&&!sta);if(sendForm){get();post();sendForm=false;}}
 void begin(){}
 void stop(){}
};
using lv_obj_t=int;
using lv_event_t=void;
int obj;
auto lv_screen_active(){return &obj;}
auto lv_label_create(int*){return &obj;}
auto lv_obj_create(int*){return &obj;}
auto lv_button_create(int*){return &obj;}
void* lv_event_get_user_data(void*p){return p;}
#define NOTHING(name) template<class...T>void name(T...){}
NOTHING(lv_obj_set_size) NOTHING(lv_obj_align) NOTHING(lv_obj_center)
NOTHING(lv_obj_set_style_text_font) NOTHING(lv_label_set_text_fmt)
NOTHING(lv_label_set_text) NOTHING(lv_obj_set_style_text_align) NOTHING(lv_obj_clean)
NOTHING(lv_obj_delete) NOTHING(lv_tick_inc) NOTHING(lv_timer_handler)
void lv_obj_add_event_cb(int*,void(*fn)(void*),int,void*p){if(click&&!--click)fn(p);}
namespace LanJobs{bool connectSavedBenchNetwork();}
#include "wifi_under_test.inc"
int main(){
 using LanJobs::connectSavedBenchNetwork;
 assert(!connectSavedBenchNetwork()&&t>=300000&&!ap&&!sta&&store.empty());
 click=1;assert(!connectSavedBenchNetwork()&&store=="offline"&&!ap&&!sta);
 t=0;assert(!connectSavedBenchNetwork()&&t==4000&&!ap&&!sta);
 click=1;sendForm=true;good=false;
 assert(!connectSavedBenchNetwork()&&store=="offline"&&!ap&&!sta);
 click=1;sendForm=true;good=true;
 assert(connectSavedBenchNetwork()&&!ap&&sta&&store.size()==23);
 assert(connectSavedBenchNetwork()&&!ap&&sta);
 click=2;assert(!connectSavedBenchNetwork()&&store=="offline"&&!ap&&!sta);

 store.clear();
#ifdef CROWCNC_OWNER_BUILD
 oldValue="bad-value";
 assert(legacyNetwork().isEmpty());
 oldValue="412042 3031323334353637";
 String original=oldValue;
 assert(legacyNetwork().size()==12);
 assert(connectSavedBenchNetwork()&&!ap&&sta&&store.empty()&&oldValue==original);
 click=1;sendForm=true;good=false;
 assert(!connectSavedBenchNetwork()&&store.empty()&&oldValue==original);
 good=true;assert(connectSavedBenchNetwork()&&!ap&&sta&&oldValue==original);
 click=1;sendForm=true;
 assert(connectSavedBenchNetwork()&&store.size()==23&&oldValue==original);
 click=2;
 assert(!connectSavedBenchNetwork()&&store=="offline"&&oldValue==original);
#else
 oldValue="412042 3031323334353637";
 assert(!connectSavedBenchNetwork()&&store.empty()&&!sta&&!ap);
#endif
 puts("PASS: setup, timeout, offline, saved join, failed replacement and legacy preservation");
}
