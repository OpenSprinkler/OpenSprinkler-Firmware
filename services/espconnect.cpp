/* ESPConnect functions
 * December 2016 @ opensprinkler.com
 *
 * This file is part of the OpenSprinkler library
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see
 * <http://www.gnu.org/licenses/>.
 */
#if defined(ARDUINO)

#include "espconnect.h"
#include "platform/hostname.h"
#ifdef OS_WIFI_RECOVERY
#include "OpenSprinkler.h"
#endif

String scan_network() {
	WiFi.mode(WIFI_STA);
	hostname_apply_wifi();
	WiFi.disconnect();
	unsigned char n = WiFi.scanNetworks();
	String json;
	if (n>40) n = 40; // limit to 40 ssids max
	// maintain old format of wireless network JSON for mobile app compat
	json = "{\"ssids\":[";
	for(int i=0;i<n;i++) {
		json += "\"";
		json += WiFi.SSID(i);
		json += "\"";
		if(i<n-1) json += ",";
	}
	json += "],";
	// scanned contains complete wireless info including bssid and channel
	json += "\"scanned\":[";
	for(int i=0;i<n;i++) {
		json += "[\"" + WiFi.SSID(i) + "\",";
		json += "\"" + WiFi.BSSIDstr(i) + "\",";
		json += String(WiFi.RSSI(i))+",",
		json += String(WiFi.channel(i))+"]";
		if(i<n-1) json += ",";
	}
	json += "]}";
	return json;
}

bool start_network_ap(const char *ssid, const char *pass) {
	if(!ssid) return false;
	WiFi.mode(WIFI_AP_STA); // start in AP_STA mode
	hostname_apply_wifi();
	#if defined(ESP32)
	WiFi.disconnect(false, false);
	WiFi.setSleep(false);
	#else
	WiFi.disconnect();	// disconnect from router
	#endif
	return pass ? WiFi.softAP(ssid, pass) : WiFi.softAP(ssid);
}

void start_network_sta_with_ap(const char *ssid, const char *pass, int32_t channel, const unsigned char *bssid) {
	if(!ssid || !pass) return;
	if(WiFi.getMode()!=WIFI_AP_STA) WiFi.mode(WIFI_AP_STA);
	hostname_apply_wifi();
	#if defined(ESP32)
	WiFi.setSleep(false);
	WiFi.setAutoReconnect(true);
	#endif
	WiFi.begin(ssid, pass, channel, bssid);
}

void start_network_sta(const char *ssid, const char *pass, int32_t channel, const unsigned char *bssid) {
	if(!ssid || !pass) return;
	#if defined(ESP32)
	WiFi.disconnect(false, false);
	delay(100);
	#endif
	if(WiFi.getMode()!=WIFI_STA) WiFi.mode(WIFI_STA);
	hostname_apply_wifi();
	WiFi.setSleep(false); // work-around for ARP issue: disable sleep mode
	#if defined(ESP8266)
	WiFi.setOutputPower(20.5);
	#endif
	WiFi.setAutoReconnect(true); // enable auto reconnect
	WiFi.begin(ssid, pass, channel, bssid);
}

#ifdef OS_WIFI_RECOVERY
namespace {
wifi_recovery::Recovery station_recovery;

bool station_failed() {
	const auto status = WiFi.status();
	return status == WL_NO_SSID_AVAIL || status == WL_CONNECT_FAILED
#if defined(ESP8266)
		|| status == WL_WRONG_PASSWORD
#endif
		;
}

bool station_linked() {
#if defined(ESP32)
	// The netif association bit can be set before DHCP has supplied an IP.
	return WiFi.STA.connected();
#else
	return WiFi.status() == WL_CONNECTED;
#endif
}

void cancel_station_attempt() {
	WiFi.setAutoReconnect(false);
	WiFi.disconnect(false, false);
}

void begin_station_attempt(bool hint) {
	if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
	hostname_apply_wifi();
	WiFi.setSleep(false);
	WiFi.setAutoReconnect(false);
#if defined(ESP8266)
	WiFi.setOutputPower(20.5);
#else
	OpenSprinkler::config_ip();
#endif
	WiFi.begin(OpenSprinkler::wifi_ssid.c_str(), OpenSprinkler::wifi_pass.c_str(),
		hint ? OpenSprinkler::wifi_channel : 0, hint ? OpenSprinkler::wifi_bssid : nullptr);
#if defined(ESP8266)
	OpenSprinkler::config_ip();
#endif
}
} // namespace

bool station_ip_ready() {
	if (WiFi.status() != WL_CONNECTED) return false;
	const IPAddress ip = WiFi.localIP();
	return ip && (!OpenSprinkler::iopts[IOPT_USE_DHCP] || ip[0] != 169 || ip[1] != 254);
}

void start_station_recovery() {
	if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
	cancel_station_attempt();
	const bool hint = !OpenSprinkler::wifi_testmode && OpenSprinkler::wifi_channel < 255 &&
		OpenSprinkler::sopt_load(SOPT_STA_BSSID_CHL).length() > 0;
	station_recovery.start(millis(), hint);
}

void service_station_recovery(bool blocked) {
	using Action = wifi_recovery::Recovery::Action;
	switch (station_recovery.step(millis(), station_ip_ready(), station_linked(),
		station_failed(), blocked)) {
	case Action::ConnectHint: begin_station_attempt(true); break;
	case Action::ConnectPlain: begin_station_attempt(false); break;
	case Action::Cancel: cancel_station_attempt(); break;
	case Action::None: break;
	}
}

const wifi_recovery::Recovery &station_recovery_status() { return station_recovery; }
#endif
#endif
