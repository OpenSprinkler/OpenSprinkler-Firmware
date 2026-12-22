/* ESPConnect header file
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
#pragma once

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#elif defined(ESP32)
#include <WiFi.h>
#endif
#include <WiFiUdp.h>
#include "time.h"
#include "../defines.h"
#include "html/htmls.h"

String scan_network_results(int count);
bool start_network_ap(const char *ssid, const char *pass);
void start_network_sta(const char *ssid, const char *pass, int32_t channel=0, const unsigned char *mac=NULL);
void start_network_sta_with_ap(const char *ssid, const char *pass, int32_t channel=0, const unsigned char *mac=NULL);

#ifdef OS_WIFI_RECOVERY
#include "services/wifi_recovery.h"
bool station_ip_ready();
void start_station_recovery();
void service_station_recovery(bool blocked);
const wifi_recovery::Recovery &station_recovery_status();
#ifdef OS_WIFI_AP_SELECTION
struct StationSelectionStatus { bool enabled, scan_disabled; uint32_t scans, timeouts; };
StationSelectionStatus station_selection_status();
#endif
#endif
