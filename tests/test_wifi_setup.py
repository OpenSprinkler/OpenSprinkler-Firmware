"""Exercise the real AP setup handlers against a fake radio and storage."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'api/server.cpp').read_text()
setup = source[source.index('static String scanned_ssids;'):source.index('void on_ap_home(')]
setup += source[source.index('void on_ap_scan('):source.index('\n#endif\n', source.index('void on_ap_try_connect('))]
radio = (ROOT / 'services/espconnect.cpp').read_text()
setup = radio[radio.index('String scan_network_results('):radio.index('bool start_network_ap(')] + setup
stub = r'''
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "services/wifi_setup_json.h"
struct String : std::string {
 using std::string::string;using std::string::operator=;using std::string::operator+=;
 String(const std::string&s):std::string(s){} String(int n):std::string(std::to_string(n)){}
 bool reserve(size_t n){std::string::reserve(n);return true;}
 String& operator+=(uint32_t n){append(std::to_string(n));return *this;}
 bool endsWith(const char*s)const{return !empty()&&back()==*s;}
};
#define F(x) x
#define DEBUG_PRINTLN(x) ((void)0)
enum {WIFI_SCAN_RUNNING=-1,WIFI_SCAN_FAILED=-2,WL_CONNECTED=3,WL_NO_SSID_AVAIL=4,
 WL_CONNECT_FAILED=5,WL_WRONG_PASSWORD=6,WL_DISCONNECTED=7,WIFI_AP=2,WIFI_AP_STA=3,
 OS_WIFI_MODE_AP=0,OS_WIFI_MODE_STA=1,OS_STATE_TRY_CONNECT=3,IOPT_WIFI_MODE=0,
 SOPT_STA_SSID=0,SOPT_STA_PASS=1,SOPT_STA_BSSID_CHL=2,CT_JSON=0,
 HTML_SUCCESS=1,HTML_UNAUTHORIZED=2,HTML_DATA_MISSING=16,HTML_DATA_OUTOFBOUND=17,
 HTML_DATA_FORMATERROR=18,HTML_NOT_PERMITTED=48,HTML_INTERNAL_ERROR=80};
uint32_t tick;uint32_t millis(){return tick;}
struct IP {uint32_t value=0;operator uint32_t()const{return value;}int operator[](int i)const{return (value>>(8*i))&255;}};
struct Radio {
 int scan=WIFI_SCAN_FAILED,status_value=WL_DISCONNECTED,scans=0,disconnects=0,mode_value=WIFI_AP_STA;
 struct {bool value=false;bool connected(){return value;}} STA;
 IP ip; std::vector<String> names;
 bool automatic=false;
 void setAutoReconnect(bool value){automatic=value;}
 void disconnect(bool off,bool erase){assert(!off&&!erase&&!automatic);++disconnects;ip={};status_value=WL_DISCONNECTED;STA.value=false;}
 void mode(int value){mode_value=value;}
 void scanNetworks(bool async){assert(async);++scans;scan=WIFI_SCAN_RUNNING;}
 int scanComplete(){return scan;}void scanDelete(){if(scan!=WIFI_SCAN_RUNNING)scan=WIFI_SCAN_FAILED;}
 String SSID(int i){return names.at(i);}String BSSIDstr(int){return "02:11:22:33:44:55";}int RSSI(int){return -50;}int channel(int){return 6;}
 int status(){return status_value;}IP localIP(){return ip;}
} WiFi;
void hostname_apply_wifi(){}
bool isValidMAC(const char*){return true;}void str2mac(const char*,unsigned char*){}
struct Controller {
 int iopts[1]={OS_WIFI_MODE_AP},state=0,wifi_channel=255;unsigned char wifi_bssid[6]={};
 String wifi_ssid,wifi_pass;std::map<int,std::string> storage;int saves=0;bool fail=false;
 bool sopt_save(int i,const char*s){if(fail)return false;storage[i]=s;return true;}
 bool iopts_save(){if(fail)return false;++saves;return true;}
 int get_wifi_mode(){return iopts[0];}
 struct {void setCursor(int,int){}void print(const char*){}} lcd;
} os;
namespace ownership {bool pending(){return false;}const char* ap_code(){return "ABCDEFGH";}
 bool ap_authorized(const char*code){return code&&!strcmp(code,ap_code());}}
struct Request {
 std::map<std::string,std::string> args;bool cloud=false,body=true;
 bool isCloudRequest()const{return cloud;}size_t getBodyLength()const{return body?1:0;}
 char*getQueryParameter(const char*k)const{auto it=args.find(k);return it==args.end()?nullptr:const_cast<char*>(it->second.c_str());}
};
struct Response {int result=0;std::string body;size_t length=0;
 void writeBodyData(const char*s,size_t n){body.append(s,n);}
 void writeBodyChunk(char*,const char*s){body+=s;}
};
#define OTF_PARAMS_DEF const Request&req,Response&res
#define OTF_PARAMS req,res
void otf_send_result(OTF_PARAMS_DEF,int result,const char* =nullptr){(void)req;res.result=result;}
#define handle_return(x) {otf_send_result(req,res,x);return;}
void print_header(OTF_PARAMS_DEF,int,size_t length){(void)req;res.length=length;}
int reboots=0;void reboot_in(uint32_t){++reboots;}
'''
runner = r'''
int main(){
 Request good;good.args={{"code","ABCDEFGH"},{"ssid","Mesh"},{"pass","password"}};
 Request bad=good;bad.args["code"]="wrong";
 begin_ap_scan();Response r;on_ap_change_config(good,r);assert(r.result==HTML_NOT_PERMITTED);
 WiFi.names={"Bob\"s WiFi","slash\\control\n"};WiFi.scan=2;service_ap_setup();
 r={};on_ap_scan(good,r);assert(r.body.size()==r.length&&r.body.find("Bob\\\"s WiFi")!=std::string::npos&&r.body.find("\\u000a")!=std::string::npos);
 Request refresh=bad;refresh.args["refresh"]="1";r={};on_ap_scan(refresh,r);assert(r.result==HTML_UNAUTHORIZED&&WiFi.scans==1);
 refresh.args["code"]="ABCDEFGH";r={};on_ap_scan(refresh,r);assert(WiFi.scans==2&&ap_scanning);
 tick=15000;service_ap_setup();assert(!ap_scanning&&ap_scan_disabled&&WiFi.mode_value==WIFI_AP_STA);
 r={};on_ap_change_config(bad,r);assert(r.result==HTML_UNAUTHORIZED&&os.storage.empty());
 r={};on_ap_change_config(good,r);assert(r.result==HTML_SUCCESS&&os.storage.empty());
 WiFi.status_value=WL_NO_SSID_AVAIL;tick+=10000;service_ap_setup();assert(!ap_trial);
 r={};on_ap_try_connect(good,r);assert(r.body.find("network_not_found")!=std::string::npos&&os.storage.empty());
 r={};on_ap_change_config(good,r);assert(r.result==HTML_SUCCESS&&ap_trial);
 WiFi.status_value=WL_CONNECTED;WiFi.ip.value=0x0000fea9;tick+=30000;service_ap_setup();assert(!ap_trial&&!os.saves);
 r={};on_ap_change_config(good,r);assert(r.result==HTML_SUCCESS);
 WiFi.status_value=WL_CONNECTED;WiFi.ip.value=0x0201a8c0;
 Request poll=good;poll.args["poll"]="1";r={};on_ap_try_connect(poll,r);assert(r.body.find("33663168")!=std::string::npos&&os.storage.empty()&&!reboots);
 os.fail=true;r={};on_ap_try_connect(good,r);assert(r.result==HTML_INTERNAL_ERROR&&!reboots&&os.get_wifi_mode()==OS_WIFI_MODE_AP);
 os.fail=false;r={};on_ap_try_connect(good,r);assert(os.storage[0]=="Mesh"&&os.storage[1]=="password"&&os.saves==1&&reboots==1);
}
'''
with tempfile.TemporaryDirectory() as directory:
    for chip in ('ESP8266', 'ESP32'):
        binary = Path(directory) / chip
        subprocess.run(['g++', '-std=c++14', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT),
                        '-D'+chip, '-x', 'c++', '-', '-o', str(binary)],
                       input=stub + setup + runner, text=True, check=True)
        subprocess.run([str(binary)], check=True)
print('PASS AP scan escaping, authorization, asynchronous timeout, retry, no flash before Finish, storage failure and legacy completion')
