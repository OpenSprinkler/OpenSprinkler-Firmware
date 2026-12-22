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
#include "services/wifi_setup_json.h"
#ifdef OS_WIFI_RECOVERY
#include "OpenSprinkler.h"
#ifdef OS_WIFI_AP_SELECTION
#include "services/wifi_ap_selection.h"
#endif
#endif

String scan_network_results(int n) {
	String json;
	if (n<0) n = 0;
	if (n>40) n = 40; // limit to 40 ssids max
	// Both legacy arrays contain each name. Bound the escaped cache on v3.
	size_t capacity = 32;
	for (int i = 0; i < n; ++i) {
		const size_t entry = 2 * wifi_json_string_size(WiFi.SSID(i).c_str()) + 48;
		if (capacity + entry > 6000) { n = i; break; }
		capacity += entry;
	}
	if (!json.reserve(capacity)) {
		WiFi.scanDelete();
		return "{\"ssids\":[],\"scanned\":[]}";
	}
	// maintain old format of wireless network JSON for mobile app compat
	json = "{\"ssids\":[";
	for(int i=0;i<n;i++) {
		append_wifi_json_string(json, WiFi.SSID(i).c_str());
		if(i<n-1) json += ",";
	}
	json += "],";
	// scanned contains complete wireless info including bssid and channel
	json += "\"scanned\":[";
	for(int i=0;i<n;i++) {
		json += '[';
		append_wifi_json_string(json, WiFi.SSID(i).c_str());
		json += ',';
		json += "\"" + WiFi.BSSIDstr(i) + "\",";
		json += String(WiFi.RSSI(i))+",",
		json += String(WiFi.channel(i))+"]";
		if(i<n-1) json += ",";
	}
	json += "]}";
	WiFi.scanDelete();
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
	#endif
	WiFi.setAutoReconnect(false);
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
using Action = wifi_recovery::Recovery::Action;
using Selection = wifi_recovery::Recovery::Selection;

#ifdef OS_WIFI_AP_SELECTION
bool selection_enabled = false;
uint32_t scan_count = 0, scan_timeouts = 0;
bool scan_broken = false;
#if defined(ESP8266)
wifi_recovery::CandidateSelector selector;
wifi_recovery::Candidate selected;
uint32_t scan_started = 0, selected_at = 0;

void begin_selection_scan(uint32_t now) {
	selector.begin();
	selected = {};
	scan_started = now;
	++scan_count;
	WiFi.scanNetworks(true, true, 0,
		reinterpret_cast<uint8_t *>(const_cast<char *>(OpenSprinkler::wifi_ssid.c_str())));
}

void service_selection_scan(uint32_t now) {
	const int count = WiFi.scanComplete();
	if (count == WIFI_SCAN_RUNNING && uint32_t(now - scan_started) < 10000) return;
	if (count == WIFI_SCAN_RUNNING) {
		// scanDelete() cannot cancel an in-progress scan in core 3.1.2.
		// Recover the offline radio once, then use plain SSID for this boot.
		++scan_timeouts;
		scan_broken = true;
		WiFi.mode(WIFI_OFF);
		WiFi.mode(WIFI_STA);
		hostname_apply_wifi();
		WiFi.setAutoReconnect(false);
		WiFi.disconnect(false, false);
		WiFi.setSleep(false);
		WiFi.setOutputPower(20.5);
		OpenSprinkler::config_ip();
	} else if (WiFi.status() != WL_CONNECTED) {
		const bool secured = OpenSprinkler::wifi_pass.length() != 0;
		for (int i = 0; i < count; ++i) {
			const auto *entry = WiFi.getScanInfoByIndex(i);
			if (!entry || !wifi_recovery::matching_ssid(OpenSprinkler::wifi_ssid.c_str(), entry->ssid, sizeof(entry->ssid))) continue;
			const uint8_t enc = WiFi.encryptionType(i);
			if (secured ? (enc != ENC_TYPE_CCMP && enc != ENC_TYPE_TKIP && enc != ENC_TYPE_AUTO) : enc != ENC_TYPE_NONE) continue;
			selector.offer(now, entry->bssid, entry->channel, entry->rssi);
		}
		selected = selector.best();
	}
	WiFi.scanDelete();
	selected_at = now;
	station_recovery.scan_finished(now, selected.valid);
}
#endif
#endif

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

void begin_station_attempt(Action attempt) {
	if (WiFi.getMode() != WIFI_STA) WiFi.mode(WIFI_STA);
	hostname_apply_wifi();
	WiFi.setSleep(false);
	WiFi.setAutoReconnect(false);
#if defined(ESP8266)
	WiFi.setOutputPower(20.5);
#else
	OpenSprinkler::config_ip();
#ifdef OS_WIFI_AP_SELECTION
	WiFi.setScanMethod(attempt == Action::ConnectRanked ? WIFI_ALL_CHANNEL_SCAN : WIFI_FAST_SCAN);
	WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
#endif
#endif
	const uint8_t *bssid = attempt == Action::ConnectHint ? OpenSprinkler::wifi_bssid : nullptr;
	int32_t channel = bssid ? OpenSprinkler::wifi_channel : 0;
#if defined(OS_WIFI_AP_SELECTION) && defined(ESP8266)
	if (attempt == Action::ConnectSelected && selected.valid) {
		bssid = selected.bssid;
		channel = selected.channel;
	}
#endif
	WiFi.begin(OpenSprinkler::wifi_ssid.c_str(), OpenSprinkler::wifi_pass.c_str(), channel, bssid);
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
	bool hint = !OpenSprinkler::wifi_testmode && OpenSprinkler::wifi_channel < 255 &&
		OpenSprinkler::sopt_load(SOPT_STA_BSSID_CHL).length() > 0;
#ifdef OS_WIFI_AP_SELECTION
	selection_enabled = !OpenSprinkler::wifi_testmode && OpenSprinkler::iopts[IOPT_WIFI_AP_SELECTION] == 1;
	// Automatic uses attempt-scoped selection; Off uses ordinary SSID association.
	hint = false;
#endif
	station_recovery.start(millis(), hint);
}

void service_station_recovery(bool blocked) {
	const uint32_t now = millis();
	Selection selection = Selection::Off;
#ifdef OS_WIFI_AP_SELECTION
#if defined(ESP8266)
	if (station_recovery.state() == wifi_recovery::Recovery::State::Scanning) {
		service_selection_scan(now);
		return;
	}
	if (scan_broken && WiFi.scanComplete() >= 0) WiFi.scanDelete();
	if (station_recovery.state() == wifi_recovery::Recovery::State::Waiting && selected.valid && uint32_t(now - selected_at) >= 15000) {
		selected = {};
		station_recovery.discard_scan_target();
	}
	if (selection_enabled && !scan_broken) selection = Selection::Scan;
	const auto previous_state = station_recovery.state();
	const bool short_connection = station_recovery.online_age_ms(now) < wifi_recovery::Recovery::stable_ms;
#else
	if (selection_enabled) selection = Selection::Native;
#endif
#endif
	const Action action = station_recovery.step(now, station_ip_ready(), station_linked(), station_failed(), blocked, selection);
	switch (action) {
	case Action::ConnectHint: case Action::ConnectPlain: case Action::ConnectSelected: case Action::ConnectRanked:
		begin_station_attempt(action); break;
	case Action::Scan:
#if defined(OS_WIFI_AP_SELECTION) && defined(ESP8266)
		begin_selection_scan(now);
#else
		station_recovery.scan_finished(now, false);
#endif
		break;
	case Action::Cancel:
#if defined(OS_WIFI_AP_SELECTION) && defined(ESP8266)
		if (station_recovery.current_attempt() == Action::ConnectSelected &&
			(previous_state == wifi_recovery::Recovery::State::Connecting ||
			 (previous_state == wifi_recovery::Recovery::State::Online && short_connection))) selector.failed(now, selected);
		selected = {};
		station_recovery.discard_scan_target();
#endif
		cancel_station_attempt(); break;
	case Action::None: break;
	}
}

const wifi_recovery::Recovery &station_recovery_status() { return station_recovery; }
#ifdef OS_WIFI_AP_SELECTION
StationSelectionStatus station_selection_status() { return {selection_enabled, scan_broken, scan_count, scan_timeouts}; }
#endif
#endif
#endif
