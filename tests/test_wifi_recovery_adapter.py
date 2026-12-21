"""Exercise the production ESP adapter and main-loop service with fake radio events."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "services/espconnect.cpp").read_text()
adapter = source[source.index("namespace {\nwifi_recovery::Recovery station_recovery;"):
                 source.rindex("#endif\n#endif")]
source = (ROOT / "main.cpp").read_text()
service = source[source.index("static void service_managed_wifi() {"):
                 source.index("#endif\n#if defined(ESP8266)", source.index("static void service_managed_wifi() {"))]
source = (ROOT / "OpenSprinkler.cpp").read_text()
http_start = source.index("int8_t OpenSprinkler::send_http_request(const char* server,")
http_guard = source[http_start:source.index("#if defined(ESP8266)", http_start)] + r'''
 (void)p;(void)callback;(void)usessl;(void)timeout;++http_attempts;return 1;
}
'''
source = (ROOT / "services/mqtt.cpp").read_text()
mqtt_guard = source[source.index("static bool mqtt_network_ready() {"):
                    source.index("#define OS_MQTT_KEEPALIVE")]
assert source.count("!mqtt_network_ready()") == 4
stub = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "services/wifi_recovery.h"
#define F(x) x
#define DEBUG_PRINTLN(x) ((void)0)
enum {WIFI_STA=1,WIFI_OFF=0,WL_DISCONNECTED=0,WL_CONNECTED=3,WL_NO_SSID_AVAIL=4,
      WL_CONNECT_FAILED=5,WL_WRONG_PASSWORD=6,IOPT_USE_DHCP=0,SOPT_STA_BSSID_CHL=1,
      OS_STATE_INITIAL=0,OS_STATE_CONNECTING=1,OS_STATE_CONNECTED=2,LED_SLOW_BLINK=100,LOW=0};
enum {OS_WIFI_MODE_STA=42,OS_WIFI_MODE_AP=169,HTTP_RQT_CONNECT_ERR=-1};
bool useEth=false;int http_attempts=0;
uint32_t tick;
uint32_t millis(){return tick;}
struct IPAddress {
 uint8_t bytes[4]={};
 explicit operator bool() const {return bytes[0]||bytes[1]||bytes[2]||bytes[3];}
 uint8_t operator[](size_t i)const{return bytes[i];}
};
std::vector<std::string> actions;
struct Radio {
 int wifi_mode=WIFI_OFF,link=WL_DISCONNECTED,begins=0,cancels=0;
 bool automatic=true;
 struct Association {Radio *radio;bool connected(){return radio->link==WL_CONNECTED||radio->associated;}} STA{this};
 bool associated=false;
 IPAddress ip;
 int getMode(){return wifi_mode;}
 void mode(int value){wifi_mode=value;actions.push_back("mode");}
 void setAutoReconnect(bool value){automatic=value;}
 void disconnect(bool off,bool erase){assert(!off&&!erase&&!automatic);++cancels;link=WL_DISCONNECTED;associated=false;ip={};}
 void setSleep(bool value){assert(!value);}
 void setOutputPower(double value){assert(value==20.5);}
 int status(){return link;}
 IPAddress localIP(){return ip;}
 void begin(const char* ssid,const char* pw,int channel,const uint8_t* bssid){
   assert(std::string(ssid)=="saved"&&std::string(pw)=="password"&&!automatic);
   assert(channel==(bssid?6:0));++begins;actions.push_back(bssid?"hint":"plain");
 }
} WiFi;
void hostname_apply_wifi(){actions.push_back("hostname");}
int led_blink_ms,listener_starts,local_polls,cloud_polls,ip_saves;
bool station_ip_ready();
struct LCD {
 void setCursor(int,int){} void print(const char*){} void print(const std::string&){} void clear(){}
};
struct OpenSprinkler {
 static int iopts[1];static int wifi_testmode,wifi_channel;
 static std::string wifi_ssid,wifi_pass;static uint8_t wifi_bssid[6];
 static std::string sopt_load(int){return "saved-hint";}
 static void config_ip(){actions.push_back("ip");}
 int state=OS_STATE_INITIAL,mode=OS_WIFI_MODE_STA;LCD lcd;
 struct {int network_fails=0;} status;
 int get_wifi_mode(){return mode;}
 void set_screen_led(int){} void save_network_ip(){++ip_saves;}
 bool network_connected(){return state==OS_STATE_CONNECTED&&station_ip_ready();}
 int8_t send_http_request(const char*,uint16_t,char*,void(*)(char*),bool,uint16_t);
} os;
int OpenSprinkler::iopts[1]={1},OpenSprinkler::wifi_testmode=0,OpenSprinkler::wifi_channel=6;
std::string OpenSprinkler::wifi_ssid="saved",OpenSprinkler::wifi_pass="password";
uint8_t OpenSprinkler::wifi_bssid[6]={1,2,3,4,5,6};
enum class FirmwareUpdatePhase {Idle,Success};
struct Update {bool busy(){return false;}FirmwareUpdatePhase phase(){return FirmwareUpdatePhase::Idle;}} firmware_update;
struct Server {void handleClient(){++local_polls;}} server,*update_server=&server;
struct Otf {bool active=false;bool cloudTransportActive(){return active;}void pauseCloud(){active=false;}} cloud,*otf=&cloud;
void start_server_client(){++listener_starts;}
void loop_otf(bool online){assert(online);++cloud_polls;cloud.active=true;}
'''
runner = r'''
int main(){
 service_managed_wifi();assert(WiFi.cancels==1&&WiFi.begins==0&&!WiFi.automatic);
 tick=99;service_managed_wifi();assert(WiFi.begins==0);
 tick=100;service_managed_wifi();assert(WiFi.begins==1&&listener_starts==0);
#ifdef ESP8266
 assert(actions[actions.size()-2]=="hint"&&actions.back()=="ip");
#else
 assert(actions[actions.size()-2]=="ip"&&actions.back()=="hint");
#endif
 WiFi.link=WL_CONNECT_FAILED;tick=1000;service_managed_wifi();assert(WiFi.cancels==1);
 tick=10100;service_managed_wifi();assert(WiFi.cancels==2&&WiFi.begins==1);
 tick=15100;service_managed_wifi();assert(WiFi.begins==2);
#ifdef ESP32
 // ESP32's network-interface association bit precedes GOT_IP/status update.
 WiFi.associated=true;WiFi.link=WL_CONNECT_FAILED;tick=25100;service_managed_wifi();
 assert(WiFi.cancels==2&&listener_starts==0);
#endif
 WiFi.link=WL_CONNECTED;WiFi.ip.bytes[0]=169;WiFi.ip.bytes[1]=254;
 tick=26000;service_managed_wifi();assert(listener_starts==0&&cloud_polls==0);
 WiFi.ip.bytes[0]=192;WiFi.ip.bytes[1]=168;tick=26100;service_managed_wifi();
 assert(listener_starts==1&&local_polls==1&&cloud_polls==1&&ip_saves==1);
 tick+=30000;service_managed_wifi();assert(WiFi.begins==2);
 for(int i=0;i<10;i++){
   WiFi.link=WL_DISCONNECTED;WiFi.ip={};++tick;service_managed_wifi();
   const int begins=WiFi.begins,polls=local_polls;
   assert(os.state==OS_STATE_CONNECTING);
   assert(!mqtt_network_ready());
   assert(os.send_http_request("remote",80,nullptr,nullptr,false,5)==HTTP_RQT_CONNECT_ERR);
   assert(http_attempts==0);
#ifdef OTF_ESP32_WSS
   assert(!cloud.active);
#endif
   tick+=4999;service_managed_wifi();assert(WiFi.begins==begins&&local_polls==polls);
   ++tick;service_managed_wifi();assert(WiFi.begins==begins+1);
   WiFi.link=WL_CONNECTED;WiFi.ip.bytes[0]=192;++tick;service_managed_wifi();
   assert(listener_starts==1&&local_polls==polls+1);
   tick+=30000;service_managed_wifi();
 }
 assert(ip_saves==11&&station_recovery_status().connections()==11);
 assert(!station_recovery_status().hint_allowed());
 assert(mqtt_network_ready());
 assert(os.send_http_request("remote",80,nullptr,nullptr,false,5)==1);
 os.state=OS_STATE_CONNECTING;useEth=true;assert(mqtt_network_ready());
 assert(os.send_http_request("remote",80,nullptr,nullptr,false,5)==1);
 useEth=false;os.mode=OS_WIFI_MODE_AP;assert(mqtt_network_ready());
 assert(os.send_http_request("remote",80,nullptr,nullptr,false,5)==1);
 os.status.network_fails=1;assert(!mqtt_network_ready());
 assert(http_attempts==3);
 puts("Adapter: exact non-erasing cancel, IP order, hint fallback, DHCP/AutoIP, WSS pause and one listener start PASS");
}
'''

with tempfile.TemporaryDirectory() as directory:
    for flags in (["-DESP8266"], ["-DESP32", "-DOTF_ESP32_WSS"]):
        binary = Path(directory) / flags[0][2:]
        subprocess.run(["g++", "-std=c++14", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
                        "-DARDUINO", "-DOS_WIFI_RECOVERY", *flags, "-x", "c++", "-", "-o", str(binary)],
                       input=stub + adapter + service + http_guard + mqtt_guard + runner, text=True, check=True)
        subprocess.run([str(binary)], check=True)
