/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * Main loop
 * Feb 2015 @ OpenSprinkler.com
 *
 * This file is part of the OpenSprinkler Firmware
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

#include <limits.h>

#include "types.h"
#include "OpenSprinkler.h"
#include "services/ownership.h"
#include "core/bundle.h"
#include "core/program.h"
#include "platform/clock.h"
#include "platform/wss_probe.h"
#include "platform/loop_stats.h"
#include "services/weather.h"
#include "api/server.h"
#include "services/mqtt.h"
#include "core/scheduler.h"
#include "storage/logging.h"
#include "services/notifier.h"
#include "services/firmware_update.h"
#if defined(ARDUINO)
#include "platform/ntp_sync.h"
#endif
#include "sensors/flow_rate.h"
#include "sensors/flow_rate_window.h"

#if defined(ESP8266)
	#include <Arduino.h>
	ESP8266WebServer *update_server = NULL;
	DNSServer *dns = NULL;
	bool useEth = false; // tracks whether we are using WiFi or wired Ether connection
#elif defined(ESP32)
	#include <Arduino.h>
	#include "platform/update_server.h"
	WebServer *update_server = NULL;
	DNSServer *dns = NULL;
	bool useEth = false;
#else // header and defs for RPI/Linux
	#include <cerrno>
	#include <dirent.h>
	#include <fcntl.h>
	#include <getopt.h>
	#include <sys/file.h>
	#include <unistd.h>
	bool useEth = false;
#endif

OTF::OpenThingsFramework *otf = NULL;

#if defined(ARDUINO)
static constexpr uint32_t OTC_BOOT_CONNECTION_DELAY_MS = 25000UL;
static constexpr uint32_t WIFI_BSSID_CONNECT_TIMEOUT_MS = 15000UL;
static constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 30000UL;
static uint16_t led_blink_ms = LED_FAST_BLINK;
#else
static uint16_t led_blink_ms = 0;
#endif

static inline bool firmware_update_display_active() {
#if defined(ARDUINO)
	return firmware_update.display_active();
#else
	return false;
#endif
}

#if defined(ARDUINO)
static bool otc_boot_delay_elapsed() {
	static bool elapsed = false;
	if (!elapsed && millis() >= OTC_BOOT_CONNECTION_DELAY_MS) elapsed = true;
	return elapsed;
}

static inline void loop_otf(bool network_available = true) {
#ifdef OTF_ESP32_WSS
	network_available = network_available && !cloud_update_hold() &&
		!firmware_update.busy() && firmware_update.phase() != FirmwareUpdatePhase::Success;
#endif
	if (otf) otf->loop(network_available && otc_boot_delay_elapsed());
}
#endif

#define STRINGIFY(x) #x
#define TOSTRING(x) STRINGIFY(x)

const char *user_agent_string = "OpenSprinkler/" TOSTRING(OS_FW_VERSION) "#" TOSTRING(OS_FW_MINOR);

// Small variations have been added to the timing values below
// to minimize conflicting events
#define CHECK_NETWORK_INTERVAL  601     // Network checking timeout (in seconds)
#define CHECK_WEATHER_TIMEOUT   21613L  // Weather check interval (in seconds)
#define LCD_BACKLIGHT_TIMEOUT     15    // LCD backlight timeout (in seconds))
#define PING_TIMEOUT              200   // Ping test timeout (in ms)
#define UI_STATE_MACHINE_INTERVAL 50    // how often does ui_state_machine run (in ms)
#define CLIENT_READ_TIMEOUT       5     // client read timeout (in seconds)
#define DHCP_CHECKLEASE_INTERVAL  3600L // DHCP check lease interval (in seconds)
#define FLOWPOLL_INTERVAL         5     // flow poll interval (in milli-seconds)
#define CURRPOLL_INTERVAL         20    // current poll interval (in milli-seconds)
#define SENSORPOLL_INTERVAL       5000  // sensor poll interval (in milli-seconds)
// Define buffers: need them to be sufficiently large to cover string option reading
char ether_buffer[ETHER_BUFFER_ALLOC_SIZE]; // HTTP client send/receive buffer
char tmp_buffer[TMP_BUFFER_ALLOC_SIZE];     // scratch buffer

// ====== Object defines ======
OpenSprinkler os; // OpenSprinkler object
ProgramData pd;   // ProgramdData object
NotifQueue notif; // NotifQueue object

/* ====== Robert Hillman (RAH)'s implementation of flow sensor ======
 * flow_start - first pulse of the station run
 * flow_begin - first pulse after the 90-second settling period
 * flow_stop - last falling edge pulse detected before the valve turns off
 * flow_gallons - one sentinel plus pulses collected after the warm-up
 * flow_last_gpm - last flow rate measured (averaged over flow_gallons) from last valve stopped (used to write to log file). */
uint32_t flow_begin, flow_start, flow_stop, flow_gallons;
uint32_t flow_count = 0;
unsigned char prev_flow_state = HIGH;
float flow_last_gpm = 0;
static FlowRateWindow flow_rate_window;
uint32_t reboot_timer = 0;
unsigned char curr_alert_sid = 0;

void flow_poll() {
	uint32_t curr = monotonic_millis();

	#if defined(ESP8266)
	if(os.hw_rev>=2) {
		pinMode(PIN_SENSOR1, INPUT); // Work-around for PIN_SENSOR1 on OS3.2 and above
		pinMode(PIN_SENSOR1, INPUT_PULLUP);
	}
	#endif


	unsigned char curr_flow_state = digitalReadExt(PIN_SENSOR1);
	if((!prev_flow_state) || curr_flow_state) { // only record on falling edge
		prev_flow_state = curr_flow_state;
		os.flowcount_rt = flow_rate_window.update(curr, flow_count, FLOWCOUNT_RT_WINDOW);
		return;
	}
	prev_flow_state = curr_flow_state;
	flow_count++;

	/* RAH implementation of flow sensor */
	if (flow_start == 0) {
		flow_gallons = 0;
		flow_start = curr;
	} // if first pulse, record time

	if ((curr-flow_start)<90000) {
		flow_gallons=0;
	} // wait 90 seconds before recording flow_begin
	else {
		if (flow_gallons==1) {
			flow_begin = curr;
		}
	}

	flow_stop = curr; // get time in ms for stop
	flow_gallons++;  // increment gallon count for each poll
	/* End of RAH implementation of flow sensor */
	os.flowcount_rt = flow_rate_window.update(curr, flow_count, FLOWCOUNT_RT_WINDOW);
}

#if defined(USE_DISPLAY)
// ====== UI defines ======
static char ui_anim_chars[3] = {'.', 'o', 'O'};

#define UI_STATE_DEFAULT   0
#define UI_STATE_DISP_IP   1
#define UI_STATE_DISP_GW   2
#define UI_STATE_RUNPROG   3

static unsigned char ui_state = UI_STATE_DEFAULT;
static unsigned char ui_state_runprog = 0;

void ui_state_machine() {
	// to avoid ui_state_machine taking too much computation time
	// we run it only every UI_STATE_MACHINE_INTERVAL ms
	static uint32_t last_usm = 0;
	if(millis() - last_usm <= UI_STATE_MACHINE_INTERVAL) { return; }
	last_usm = millis();

	// process screen led
	static uint32_t led_toggle_prev = 0;
	if(led_blink_ms) {
		uint32_t tm = millis();
		if(tm - led_toggle_prev > led_blink_ms) { // overflow proof timeout
			os.toggle_screen_led();
			led_toggle_prev = tm;
		}
	}

	if (!os.button_timeout) {
		if (!ownership::pending() && !ownership::ap_code()[0]) os.lcd_set_brightness(0);
		ui_state = UI_STATE_DEFAULT;  // also recover to default state
	}

	// read button, if something is pressed, wait till release
	unsigned char button = os.button_read(BUTTON_WAIT_HOLD);

	if (button & BUTTON_FLAG_DOWN) {  // repond only to button down events
		os.button_timeout = LCD_BACKLIGHT_TIMEOUT;
		os.lcd_set_brightness(1);
	} else {
		return;
	}

	switch(ui_state) {
	case UI_STATE_DEFAULT:
		switch (button & BUTTON_MASK) {
		case BUTTON_1:
			if (button & BUTTON_FLAG_HOLD) {  // holding B1
				if (digitalReadExt(PIN_BUTTON_3)==0) { // if B3 is pressed while holding B1, run a short test (internal test)
					if(!os.ui_confirm(PSTR("Start 2s test?"))) {ui_state = UI_STATE_DEFAULT; break;}
					manual_start_program(255, 0, QUEUE_OPTION_REPLACE);
				} else if (digitalReadExt(PIN_BUTTON_2)==0) { // if B2 is pressed while holding B1, display gateway IP
					os.lcd.setAutoDisplay(false);
					os.lcd.clear(0, 1);
					os.lcd.setCursor(0, 0);
					#if defined(ARDUINO)
						if (useEth) { os.lcd.print(eth.gatewayIP()); }
						else { os.lcd.print(WiFi.gatewayIP()); }
					#else
						route_t route = get_route();
						char str[INET_ADDRSTRLEN];

						inet_ntop(AF_INET, &(route.gateway), str, INET_ADDRSTRLEN);
						os.lcd.print(str);
					#endif
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(gwip)"));
					ui_state = UI_STATE_DISP_IP;
					os.lcd.display();
					os.lcd.setAutoDisplay(true);
				} else {  // if no other button is clicked, stop all zones
					if(!os.ui_confirm(PSTR("Stop all zones?"))) {ui_state = UI_STATE_DEFAULT; break;}
					reset_all_stations();
				}
			} else {  // clicking B1: display device IP and port
				os.lcd.setAutoDisplay(false);
				os.lcd.clear(0, 1);
				os.lcd.setCursor(0, 0);
				#if defined(ARDUINO)
					if (useEth) { os.lcd.print(eth.localIP()); }
					else { os.lcd.print(WiFi.localIP()); }
				#else
					route_t route = get_route();
					char str[INET_ADDRSTRLEN];
					in_addr_t ip = get_ip_address(route.iface);

					inet_ntop(AF_INET, &ip, str, INET_ADDRSTRLEN);
					os.lcd.print(str);
				#endif
				os.lcd.setCursor(0, 1);
				os.lcd_print_pgm(PSTR(":"));
				uint16_t httpport = (uint16_t)(os.iopts[IOPT_HTTPPORT_1]<<8) + (uint16_t)os.iopts[IOPT_HTTPPORT_0];
				os.lcd.print(httpport);
				os.lcd_print_pgm(PSTR(" (ip:port)"));
				os.lcd.setCursor(0, 2);
				os.lcd_print_pgm(PSTR("OTC:"));
				switch(otf->getCloudStatus()) {
					case OTF::NOT_ENABLED:
						os.lcd_print_pgm(PSTR(" not enabled"));
						break;
					case OTF::UNABLE_TO_CONNECT:
						os.lcd_print_pgm(PSTR("connecting.."));
						break;
					case OTF::DISCONNECTED:
						os.lcd_print_pgm(PSTR("disconnected"));
						break;
					case OTF::CONNECTED:
						os.lcd_print_pgm(PSTR(" Connected"));
						break;
				}

				ui_state = UI_STATE_DISP_IP;
				os.lcd.display();
				os.lcd.setAutoDisplay(true);
			}
			break;
		case BUTTON_2:
			if (button & BUTTON_FLAG_HOLD) {  // holding B2
				if (digitalReadExt(PIN_BUTTON_1)==0) { // if B1 is pressed while holding B2, display external IP
					os.lcd_print_ip((unsigned char*)(&os.nvdata.external_ip), 1);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(eip)"));
					ui_state = UI_STATE_DISP_IP;
				} else if (digitalReadExt(PIN_BUTTON_3)==0) {  // if B3 is pressed while holding B2, display last successful weather call
					//os.lcd.clear(0, 1);
					os.lcd_print_time(os.checkwt_success_lasttime);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(lswc)"));
					ui_state = UI_STATE_DISP_IP;
				} else {  // if no other button is clicked, reboot
					if(!os.ui_confirm(PSTR("Reboot device?"))) {ui_state = UI_STATE_DEFAULT; break;}
					os.reboot_dev(REBOOT_CAUSE_BUTTON);
				}
			} else {  // clicking B2: display MAC
				os.lcd.clear(0, 1);
				unsigned char mac[6];
				os.load_hardware_mac(mac, useEth);
				os.lcd_print_mac(mac);
				ui_state = UI_STATE_DISP_GW;
			}
			break;
		case BUTTON_3:
			if (button & BUTTON_FLAG_HOLD) {  // holding B3
				if (digitalReadExt(PIN_BUTTON_1)==0) {  // if B1 is pressed while holding B3, display up time
					os.lcd_print_time(os.powerup_lasttime);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(lupt) cause:"));
					os.lcd.print(os.last_reboot_cause);
					ui_state = UI_STATE_DISP_IP;
				} else if(digitalReadExt(PIN_BUTTON_2)==0) {  // if B2 is pressed while holding B3, reset to AP and reboot
					#if defined(ARDUINO)
					if(!os.ui_confirm(PSTR("Reset to AP?"))) {ui_state = UI_STATE_DEFAULT; break;}
					os.reset_to_ap();
					#endif
				} else {  // if no other button is clicked, go to Run Program main menu
					os.lcd_print_line_clear_pgm(PSTR("Run a Program:"), 0);
					os.lcd_print_line_clear_pgm(PSTR("Click B3 to list"), 1);
					ui_state = UI_STATE_RUNPROG;
				}
			} else {  // clicking B3: switch board display (cycle through master and all extension boards)
				os.status.display_board = (os.status.display_board + 1) % (os.nboards);
			}
			break;
		}
		break;
	case UI_STATE_DISP_IP:
	case UI_STATE_DISP_GW:
		ui_state = UI_STATE_DEFAULT;
		break;
	case UI_STATE_RUNPROG:
		if ((button & BUTTON_MASK)==BUTTON_3) {
			if (button & BUTTON_FLAG_HOLD) {
				// start
				manual_start_program(ui_state_runprog, 0, QUEUE_OPTION_INSERT_FRONT);
				ui_state = UI_STATE_DEFAULT;
			} else {
				ui_state_runprog = (ui_state_runprog+1) % (pd.nprograms+1);
				os.lcd_print_line_clear_pgm(PSTR("Hold B3 to start"), 0);
				if(ui_state_runprog > 0) {
					ProgramStruct prog;
					pd.read(ui_state_runprog-1, &prog);
					os.lcd_print_line_clear_pgm(PSTR(" "), 1);
					os.lcd.setCursor(0, 1);
					os.lcd.print((int)ui_state_runprog);
					os.lcd_print_pgm(PSTR(". "));
					os.lcd.print(prog.name);
				} else {
					os.lcd_print_line_clear_pgm(PSTR("0. Test (1 min)"), 1);
				}
			}
		}
		break;
	}
}
#endif


// ======================
// Setup Function
// ======================
#if defined(ARDUINO)
void do_setup() {
	/* Clear WDT reset flag. */
	WiFi.persistent(false);
	led_blink_ms = LED_FAST_BLINK;

	DEBUG_BEGIN(115200);
	DEBUG_PRINTLN(F("started"));

	os.begin();          // OpenSprinkler init
	os.options_setup();  // Setup options
#if defined(ARDUINO)
	os.setup_pd_voltage();
#endif

#if defined(USE_DISPLAY)
	os.lcd.clear();
	os.lcd.setCursor(0, 0);
	os.lcd_print_pgm(PSTR("Init sensors..."));
#endif
	Sensor::load_all();

	pd.init();           // ProgramData init

	// set time using RTC if it exists
	if(RTC.exists())	setTime(RTC.get());
	os.lcd_print_time(os.now_tz());  // display time to LCD
	os.powerup_lasttime = os.now_tz();

	if (os.start_network()) {  // initialize network
		os.status.network_fails = 0;
	} else {
		os.status.network_fails = 1;
	}

	os.status.req_network = 0;
	os.status.req_ntpsync = 1;

	os.mqtt.init();
	os.status.req_mqtt_restart = true;

	os.apply_all_station_bits(); // reset station bits

	// because at reboot we don't know if special stations
	// are in OFF state, here we explicitly turn them off
	for(unsigned char sid=0;sid<os.nstations;sid++) {
		os.switch_special_station(sid, 0);
	}

	os.button_timeout = LCD_BACKLIGHT_TIMEOUT;
}

#else
void initialize_otf();

void do_setup() {
	initialiseEpoch();   // initialize the Linux microsecond clock reference
	os.begin();          // OpenSprinkler init
	os.options_setup();  // Setup options

	Sensor::load_all();

	pd.init();           // ProgramData init

	if (os.start_network()) {  // initialize network
		DEBUG_PRINTLN("network established.");
		os.status.network_fails = 0;
	} else {
		DEBUG_PRINTLN("network failed.");
		os.status.network_fails = 1;
	}
	os.status.req_network = 0;

	// because at reboot we don't know if special stations
	// are in OFF state, here we explicitly turn them off
	for(unsigned char sid=0;sid<os.nstations;sid++) {
		os.switch_special_station(sid, 0);
	}

	os.mqtt.init();
	os.status.req_mqtt_restart = true;

	initialize_otf();
}

#endif

static void check_network();
void check_weather();
static bool process_special_program_command(const char*, uint32_t curr_time);
static void perform_ntp_sync();
#if defined(ESP8266)
static void service_w5500_recovery();
#endif

#if defined(ARDUINO)
bool start_server_ap();
void service_ap_setup();
void start_server_client();
#ifdef OS_WIFI_RECOVERY
static void service_managed_wifi() {
	static bool started = false;
	static bool listeners_started = false;
	if (!started) {
		start_station_recovery();
		started = true;
		led_blink_ms = LED_SLOW_BLINK;
		os.lcd.setCursor(0, -1);
		os.lcd.print(F("Connecting to..."));
		os.lcd.setCursor(0, 2);
		os.lcd.print(os.wifi_ssid);
	}
	const bool was_online = os.state == OS_STATE_CONNECTED;
	service_station_recovery(firmware_update.busy() || firmware_update.phase() == FirmwareUpdatePhase::Success);
	if (station_recovery_status().state() == wifi_recovery::Recovery::State::Online) {
		os.state = OS_STATE_CONNECTED;
		if (!was_online) {
			if (!listeners_started) {
				led_blink_ms = 0;
				os.set_screen_led(LOW);
				os.lcd.clear();
				start_server_client();
				listeners_started = true;
			}
			os.save_network_ip();
		}
		if (update_server) update_server->handleClient();
		loop_otf(os.network_connected());
	} else {
		os.state = OS_STATE_CONNECTING;
#ifdef OTF_ESP32_WSS
		if (otf && otf->cloudTransportActive()) otf->pauseCloud();
#endif
	}
}
#endif
#if defined(ESP8266)
static Ticker reboot_ticker;
#else
static uint32_t reboot_deadline = 0;
#endif

void reboot_in(uint32_t ms) {
	if(os.state != OS_STATE_WAIT_REBOOT) {
		os.state = OS_STATE_WAIT_REBOOT;
		DEBUG_PRINTLN(F("Prepare to restart..."));
		#if defined(ESP8266)
		reboot_ticker.once_ms(ms, ESP.restart);
		#else
		reboot_deadline = millis() + ms;
		#endif
	}
}
#else
void handle_web_request(char *p);
#endif

uint32_t currpoll_timeout = 0;
#if defined(ARDUINO)
static unsigned char pending_overcurrent_sid = 0;
static uint16_t pending_overcurrent_value = 0;
#endif

void overcurrent_monitor() {
#if defined(ARDUINO)
	// If a zone is turning on, do immediate overcurrent monitoring here for ~50ms
	if (curr_alert_sid) {
		int16_t imax = os.get_imax();
		if(imax > 0) { // disable overcurrent checking if imax==0
			imax += OVERCURRENT_INRUSH_EXTRA; // extra margin for inrush current
			for(unsigned char i = 0; i < 10; i++) {
				uint16_t curr = os.read_current();
				if(curr > (uint16_t)imax) {
					pending_overcurrent_sid = curr_alert_sid;
					pending_overcurrent_value = curr;
					os.set_output_rise_blocked(true);
					break;
				} else {
					delay(5);
				}
			}
		}
		curr_alert_sid = 0;
	}
#endif
}

#if defined(ARDUINO)
static void stop_output_owner(unsigned char sid, time_os_t curr_time) {
	unsigned char qid = pd.station_qid[sid];
	if (qid < pd.nqueue) turn_off_running_station_immediate(sid, curr_time);
	os.set_station_bit(sid, 0);
	// A queued second request must not re-energize an overcurrent owner.
	for (int i = pd.nqueue; i-- > 0;) {
		if (pd.queue[i].sid == sid) pd.dequeue(i);
	}
	scheduler_rebuild_reservations(curr_time);
	scheduler_select_jobs();
}

#if defined(ESP8266)
#define W5500_RECOVERY_WINDOW_MS   600000UL // recoveries are counted over 10 minutes
#define W5500_MAX_RECOVERIES       3        // recoveries allowed within that window
#define W5500_HEALTHY_QUALIFY_MS   60000UL  // uninterrupted healthy time that re-arms rebooting

/* Schedule a controlled reboot after W5500 recovery has failed or repeated too
 * often. Returns false when the reboot is deliberately suppressed.
 *
 * The first network-failure reboot is always allowed. After one, another is
 * permitted only if this boot subsequently maintained a healthy connection for
 * W5500_HEALTHY_QUALIFY_MS. A time-based cooldown would merely pace an endless
 * reboot cycle on permanently faulty hardware; requiring a proven-healthy
 * interval ends it, because a W5500 that never comes up can never re-arm the
 * reboot. Such a controller keeps retrying the raw reset indefinitely instead,
 * which costs nothing and leaves watering untouched.
 */
static bool request_w5500_reboot(bool network_was_healthy) {
	if (os.last_reboot_cause == REBOOT_CAUSE_NETWORK_FAIL && !network_was_healthy)
		return false;
	os.nvdata.reboot_cause = REBOOT_CAUSE_NETWORK_FAIL;
	os.status.safe_reboot = 1;
	reboot_timer = os.now_tz();
	#if defined(USE_DISPLAY)
	if (!ui_state) {
		os.lcd_print_line_clear_pgm(PSTR("Ethernet failed"), 1);
		os.lcd_print_line_clear_pgm(PSTR("Reboot pending"), 2);
	}
	#endif
	return true;
}

static void service_w5500_recovery() {
	if (!useEth || !eth.is_w5500()) return;
	static uint32_t next_health_check = 0;
	static uint32_t recovery_window_started = 0;
	static uint8_t recovery_attempts = 0;
	static bool reboot_scheduled = false;
	static uint32_t healthy_since = 0;
	static bool sustained_healthy = false;
	uint32_t now = millis();

	if (!eth.fault_pending() && static_cast<int32_t>(now - next_health_check) >= 0) {
		next_health_check = now + 1000UL;
		if (eth.health_check() && eth.connected()) {
			os.status.network_fails = 0;
			// Track uninterrupted health so a fault later in this boot can
			// still escalate to a reboot. The flag latches: once this boot has
			// proven the interface works, a reboot remains a sane response.
			if (!healthy_since) healthy_since = now ? now : 1;
			else if (now - healthy_since >= W5500_HEALTHY_QUALIFY_MS) sustained_healthy = true;
		} else {
			healthy_since = 0;
		}
	}
	if (!eth.fault_pending() || reboot_scheduled) return;

	os.status.network_fails = 3;

	// Escalate to a reboot once too many recoveries land inside one window. If
	// the boot-loop guard suppresses that reboot, fall through to waiting the
	// window out and retrying the raw reset rather than giving up entirely.
	if (recovery_window_started && now - recovery_window_started < W5500_RECOVERY_WINDOW_MS &&
		recovery_attempts >= W5500_MAX_RECOVERIES) {
		reboot_scheduled = request_w5500_reboot(sustained_healthy);
		return;
	}
	if (!recovery_window_started || now - recovery_window_started >= W5500_RECOVERY_WINDOW_MS) {
		recovery_window_started = now;
		recovery_attempts = 0;
	}
	recovery_attempts++;

	#if defined(USE_DISPLAY)
	if (!ui_state) {
		os.lcd_print_line_clear_pgm(PSTR("Ethernet recovery"), 1);
		os.lcd_print_line_clear_pgm(PSTR("Please wait..."), 2);
	}
	#endif

	if (eth.raw_reinit()) {
		os.status.network_fails = eth.connected() ? 0 : 1;
		os.status.req_mqtt_restart = true;
		next_health_check = now + 1000UL;
		#if defined(USE_DISPLAY)
		if (!ui_state) {
			os.lcd_print_line_clear_pgm(PSTR("Ethernet restored"), 1);
			os.lcd_print_line_clear_pgm(PSTR(""), 2);
		}
		#endif
		return;
	}

	reboot_scheduled = request_w5500_reboot(sustained_healthy);
}
#endif
#endif

static void process_pending_overcurrent() {
#if defined(ARDUINO)
	if (!pending_overcurrent_sid) return;
	const unsigned char physical_sid = pending_overcurrent_sid - 1;
	const uint16_t current = pending_overcurrent_value;
	const time_os_t curr_time = os.now_tz();
	pending_overcurrent_sid = 0;
	pending_overcurrent_value = 0;

	bool owner_found = false;
	if (os.is_master_station(physical_sid)) {
		reset_all_stations_immediate();
		owner_found = true;
	} else {
		if (os.is_running(physical_sid)) {
			owner_found = true;
			stop_output_owner(physical_sid, curr_time);
		}
		for (unsigned char leader = 0; leader < os.nstations; leader++) {
			if (!os.is_running(leader) || !bundle_claims_station(leader, physical_sid)) continue;
			owner_found = true;
			stop_output_owner(leader, curr_time);
		}
	}

	if (!owner_found) reset_all_stations_immediate();
	notif.add(NOTIFY_CURR_ALERT, physical_sid, current, CURR_ALERT_TYPE_OVER_STATION);
	os.status.overcurrent_sid = physical_sid + 1;
	currpoll_timeout += 1000;
	os.apply_all_station_bits();
	os.set_output_rise_blocked(false);
#endif
}

// Release the per-station scratch array before the loop enters networking or
// output handling. Inlining would put it back on every do_loop call path.
static __attribute__((noinline)) RunAdmission admit_scheduled_program(
	const ProgramStruct& prog, uint8_t wl, float sensor_adj,
	const unsigned char* order, unsigned char queue_pid) {
	uint32_t durations[MAX_NUM_STATIONS];
	prepare_program_run(prog, wl, sensor_adj, true, durations);
	return scheduler_enqueue_run(durations, order, queue_pid, false);
}

/** Main Loop */
LoopStats loop_stats;

void do_loop()
{
	loop_stats.begin(monotonic_millis());
	static uint32_t flowpoll_timeout = 0;
	static bool flow_was_enabled = false;
	bool flow_enabled = os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW;
	if (flow_enabled != flow_was_enabled) {
		flow_rate_window.reset();
		os.flowcount_rt = 0;
		prev_flow_state = digitalReadExt(PIN_SENSOR1);
		flow_was_enabled = flow_enabled;
	}
	if(flow_enabled) {
	// handle flow sensor using polling. Maximum freq is 1/(2*FLOWPOLL_INTERVAL)
	// e.g. if FLOWPOLL_INTERVAL is 3ms, maximum freq is 166Hz
		uint32_t tm = monotonic_millis();
		if((int32_t)(tm-flowpoll_timeout) > 0) { // overflow proof timeout
			flowpoll_timeout = tm+FLOWPOLL_INTERVAL;
			flow_poll();
		}
	}

	{
		static uint32_t sensorpoll_timeout = 0;
		uint32_t tm = millis();
		if((int32_t)(tm-sensorpoll_timeout) > 0) {
			sensorpoll_timeout = tm + SENSORPOLL_INTERVAL;
			os.poll_sensors();
		}
	}

	#if defined(ARDUINO)
	{
		uint32_t tn = millis();
		if((int32_t)(tn-currpoll_timeout) > 0) { // overflow proof timeout
			int16_t curr = (int16_t)os.read_current();
			int16_t imax = os.get_imax();
			if((imax > 0) && (curr > imax)) {
				reset_all_stations_immediate(true);
				notif.add(NOTIFY_CURR_ALERT, 0, curr, CURR_ALERT_TYPE_OVER_SYSTEM);
				os.status.overcurrent_sid = 255; // 255 indicates system overcurrent
				currpoll_timeout = tn+1000; // pause currpoll for a second to give time for solenoids to reset
			} else {
				currpoll_timeout = tn+CURRPOLL_INTERVAL;
			}
		}
	}
#endif

	static time_os_t last_time = 0;
	static uint32_t last_minute = 0;

	unsigned char pid;
	ProgramStruct prog;

	os.status.mas = os.iopts[IOPT_MASTER_STATION];
	os.status.mas2= os.iopts[IOPT_MASTER_STATION_2];
	os.status.mas3= os.iopts[IOPT_MASTER_STATION_3];
	os.status.mas4= os.iopts[IOPT_MASTER_STATION_4];
	bool clock_valid;
	time_os_t curr_time = os.now_tz(clock_valid);

	#if defined(ESP8266)
	service_w5500_recovery();
	if (useEth && eth.service_ch390()) os.status.req_mqtt_restart = true;
	#endif
	#if defined(ESP32) && defined(OS_ETH_DIAGNOSTICS)
	eth.diagnostic_poll();
	#endif

	// ====== Process Ethernet packets ======
	#if defined(ARDUINO)	// Process Ethernet packets for Arduino
	static uint32_t connecting_timeout;
	static bool wifi_bssid_attempt_enabled = true;
	static bool wifi_bssid_configured = false;
	static bool connecting_with_bssid = false;
	#if defined(ESP8266)
	static uint32_t wifi_bssid_fallback_at = 0;
	#endif
#ifdef OS_WIFI_RECOVERY
	// AP provisioning may temporarily set STA mode just before its reboot.
	// Only the station path chosen at boot owns the recovery manager.
	static const bool managed_sta_boot = !useEth && os.get_wifi_mode() == OS_WIFI_MODE_STA;
	if (managed_sta_boot && os.state != OS_STATE_WAIT_REBOOT && os.get_wifi_mode() == OS_WIFI_MODE_STA) {
		service_managed_wifi();
	} else
#endif
	switch(os.state) {
	case OS_STATE_INITIAL:
		if(useEth) {
			connecting_with_bssid = false;
			led_blink_ms = 0;
			os.set_screen_led(LOW);
			os.lcd.clear();
			os.save_network_ip();
			start_server_client();
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else if(os.get_wifi_mode()==OS_WIFI_MODE_AP) {
			connecting_with_bssid = false;
			static uint32_t ap_retry_at = 0;
			if (ap_retry_at && int32_t(millis() - ap_retry_at) < 0) break;
			if (!start_server_ap()) {
				ap_retry_at = millis() + 5000;
				break;
			}
			ap_retry_at = 0;
			dns->setErrorReplyCode(DNSReplyCode::NoError);
			dns->start(53, "*", WiFi.softAPIP());
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else {
			led_blink_ms = LED_SLOW_BLINK;
			#if defined(ESP32)
			if(WiFi.getMode()!=WIFI_STA) WiFi.mode(WIFI_STA);
			os.config_ip();
			#endif
			wifi_bssid_configured = os.sopt_load(SOPT_STA_BSSID_CHL).length()>0 &&
				os.wifi_channel<255;
			connecting_with_bssid = wifi_bssid_attempt_enabled && wifi_bssid_configured;
			if(connecting_with_bssid) {
				start_network_sta(os.wifi_ssid.c_str(), os.wifi_pass.c_str(), (int32_t)os.wifi_channel, os.wifi_bssid);
			}
			else
				start_network_sta(os.wifi_ssid.c_str(), os.wifi_pass.c_str());
			#if defined(ESP8266)
			os.config_ip();
			#endif
			os.state = OS_STATE_CONNECTING;
			connecting_timeout = millis() +
				(connecting_with_bssid ? WIFI_BSSID_CONNECT_TIMEOUT_MS : WIFI_CONNECT_TIMEOUT_MS);
			os.lcd.setCursor(0, -1);
			os.lcd.print(F("Connecting to..."));
			os.lcd.setCursor(0, 2);
			os.lcd.print(os.wifi_ssid);
		}
		break;

	case OS_STATE_TRY_CONNECT:
		led_blink_ms = LED_SLOW_BLINK;
		#if defined(ESP32)
		if(WiFi.getMode()!=WIFI_AP_STA) WiFi.mode(WIFI_AP_STA);
		os.config_ip();
		#endif
		if(os.wifi_channel<255) {
			start_network_sta_with_ap(os.wifi_ssid.c_str(), os.wifi_pass.c_str(), (int32_t)os.wifi_channel, os.wifi_bssid);
		}
		else
			start_network_sta_with_ap(os.wifi_ssid.c_str(), os.wifi_pass.c_str());
		#if defined(ESP8266)
		os.config_ip();
		#endif
		os.state = OS_STATE_CONNECTED;
		break;

	case OS_STATE_CONNECTING:
		if(WiFi.status() == WL_CONNECTED) {
			connecting_with_bssid = false;
			#if defined(ESP8266)
			wifi_bssid_fallback_at = 0;
			#endif
			led_blink_ms = 0;
			os.set_screen_led(LOW);
			os.lcd.clear();
			os.save_network_ip();
			start_server_client();
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else {
			if((int32_t)((uint32_t)millis()-connecting_timeout)>0) {
				if(connecting_with_bssid) {
					// A saved BSSID is only a fast-connect target. Fall back to
					// an unrestricted SSID scan for the rest of this boot.
					wifi_bssid_attempt_enabled = false;
				}
				connecting_with_bssid = false;
				os.state = OS_STATE_INITIAL;
				#if defined(ESP32)
				WiFi.disconnect(false, false);
				#else
				WiFi.disconnect(true);
				#endif
				DEBUG_PRINTLN(F("timeout"));
			}
		}
		break;

	case OS_STATE_WAIT_REBOOT:
		if(dns) dns->processNextRequest();
		loop_otf();
		if(update_server) update_server->handleClient();
		#if defined(ESP32)
		if(reboot_deadline && (int32_t)((uint32_t)millis() - reboot_deadline) >= 0) ESP.restart();
		#endif
		break;

	case OS_STATE_CONNECTED:
		if(os.get_wifi_mode() == OS_WIFI_MODE_AP) {
			service_ap_setup();
			dns->processNextRequest();
			if(update_server) update_server->handleClient();
			loop_otf(false); // Test the LAN connection without opening the cloud tunnel.
			connecting_timeout = 0;
			if(os.get_wifi_mode()==OS_WIFI_MODE_STA) {
				// already in STA mode, waiting to reboot
				break;
			}
			if(WiFi.status()==WL_CONNECTED && WiFi.localIP() && reboot_timer!=0) {
				DEBUG_PRINTLN(F("STA connected, set up reboot timer"));
				reboot_timer = os.now_tz() + 10;
				//os.reboot_dev(REBOOT_CAUSE_WIFIDONE);
			}
		} else {
			if(useEth || WiFi.status() == WL_CONNECTED) {
				if(update_server) update_server->handleClient();
				loop_otf(os.network_connected());
				connecting_timeout = 0;
				#if defined(ESP8266)
				wifi_bssid_fallback_at = 0;
				#endif
			} else {
				#if defined(ESP32)
					#ifdef OTF_ESP32_WSS
					// Discard pending setup even when this branch skips loop_otf().
					if (otf && otf->cloudTransportActive()) otf->pauseCloud();
					#endif
					static uint32_t reconnect_at = 0;
					if ((int32_t)((uint32_t)millis() - reconnect_at) >= 0) {
						reconnect_at = millis() + 30000UL;
						os.state = OS_STATE_INITIAL;
					}
				#else
					// The ESP8266 core normally handles reconnection. A configured
					// BSSID can prevent failover, so retry without it after 30 seconds.
					if(wifi_bssid_configured) {
						if(!wifi_bssid_fallback_at) {
							wifi_bssid_fallback_at = millis() + WIFI_CONNECT_TIMEOUT_MS;
						} else if((int32_t)((uint32_t)millis() - wifi_bssid_fallback_at) >= 0) {
							wifi_bssid_attempt_enabled = false;
							wifi_bssid_fallback_at = 0;
							os.state = OS_STATE_INITIAL;
						}
					}
				#endif
			}
		}
		break;
	}

	firmware_update.loop();
	ownership::poll_serial();
	if (!firmware_update_display_active())
		ui_state_machine();

#else // Process Ethernet packets for RPI/LINUX
	if(otf) otf->loop();
#if defined(USE_DISPLAY)
	ui_state_machine();
#endif
#endif	// Process Ethernet packets

	// Start up MQTT when we have a network connection
	loop_stats.finish(loop_stats.network_ms, monotonic_millis());
	if (os.status.req_mqtt_restart && os.network_connected()) {
		DEBUG_PRINTLN(F("req_mqtt_restart"));
		os.mqtt.begin();
		os.status.req_mqtt_restart = false;
		os.mqtt.subscribe();
	}
	os.mqtt.loop();
	loop_stats.finish(loop_stats.mqtt_ms, monotonic_millis());
	os.apply_all_station_bits(overcurrent_monitor);
	process_pending_overcurrent();

	// The main control loop runs once every second
	if (curr_time != last_time) {
		#if defined(ARDUINO)
		// DHCP renewal need not disconnect either interface. Save only changes,
		// here in the main loop rather than in a network-stack event callback.
		os.save_network_ip();
		#endif

		#if defined(ESP8266)
		if(os.hw_rev>=2) {
			pinMode(PIN_SENSOR1, INPUT_PULLUP); // this seems necessary for OS 3.2
			pinMode(PIN_SENSOR2, INPUT_PULLUP);
		}
		#endif

		last_time = curr_time;
		if (os.button_timeout) os.button_timeout--;

#if defined(USE_DISPLAY)
		if (!ui_state && !firmware_update_display_active()) {
			if (ownership::pending() || ownership::ap_code()[0]) {
				os.lcd.setAutoDisplay(false);
				os.lcd_print_line_clear_pgm(ownership::pending() ? PSTR("Set password") : PSTR("WiFi setup"), 0);
				os.lcd.setCursor(0, 1);
				os.lcd.print(F("Code: "));
				os.lcd.print(ownership::pending() ? ownership::setup_code() : ownership::ap_code());
				os.lcd.print(F("  "));
				os.lcd.clear(2, 2);
				os.lcd.setCursor(0, 2);
#if defined(ARDUINO)
				const IPAddress address = useEth ? eth.localIP() :
					(os.get_wifi_mode() == OS_WIFI_MODE_AP ? WiFi.softAPIP() : WiFi.localIP());
				if (address) os.lcd.print(address);
				else os.lcd.print(F("Waiting for IP"));
#else
				route_t route = get_route();
				in_addr_t ip = get_ip_address(route.iface);
				char address[INET_ADDRSTRLEN];
				if (ip && inet_ntop(AF_INET, &ip, address, sizeof(address))) os.lcd.print(address);
				else os.lcd.print(F("Waiting for IP"));
#endif
				os.lcd.display();
				os.lcd.setAutoDisplay(true);
			} else os.lcd_print_time(curr_time);
		}
#endif

		// ====== Check raindelay status ======
		if (os.status.rain_delayed) {
			if (curr_time >= os.nvdata.rd_stop_time) {  // rain delay is over
				os.raindelay_stop();
			}
		} else {
			if (os.nvdata.rd_stop_time > curr_time) {  // rain delay starts now
				os.raindelay_start();
			}
		}

		// ====== Check controller status changes and write log ======
		if (os.old_status.rain_delayed != os.status.rain_delayed) {
			if (os.status.rain_delayed) {
				// rain delay started, record time
				os.raindelay_on_lasttime = curr_time;
				notif.add(NOTIFY_RAINDELAY, LOGDATA_RAINDELAY, 1);

			} else {
				// rain delay stopped, write log
				write_log(LOGDATA_RAINDELAY, curr_time);
				notif.add(NOTIFY_RAINDELAY, LOGDATA_RAINDELAY, 0);
			}
			os.old_status.rain_delayed = os.status.rain_delayed;
		}

		// ====== Check binary (i.e. rain or soil) sensor status ======
		os.detect_binarysensor_status(curr_time);

		// Sensor active-state change → log + notify, driven by lookup tables
		// instead of 4 duplicated blocks. Each sensor tracks its own
		// prev_active so we don't need a parallel old_status copy.
		for (uint8_t i = 0; i < NUM_SENSORS; i++) {
			if (!sensor_available(i)) continue;
			if (os.sn_sensors[i].prev_active == os.sn_sensors[i].active) continue;
			if (os.sn_sensors[i].active) {
				os.sn_sensors[i].active_lasttime = curr_time;
				notif.add(sensor_notif_bits[i], sensor_log_codes[i], 1);
			} else {
				write_log(sensor_log_codes[i], curr_time);
				notif.add(sensor_notif_bits[i], sensor_log_codes[i], 0);
			}
			os.sn_sensors[i].prev_active = os.sn_sensors[i].active;
		}

		// ===== Check program switch status =====
		unsigned char pswitch = os.detect_programswitch_status(curr_time);
		bool switch_replaced = false;
		for (uint8_t i = 0; i < NUM_SENSORS; i++) {
			if (!os.iopts[IOPT_REMOTE_EXT_MODE] && (pswitch & (1 << i)) && pd.nprograms > i) {
				const auto result = manual_start_program(i + 1, 0,
					switch_replaced ? QUEUE_OPTION_INSERT_FRONT : QUEUE_OPTION_REPLACE);
				if (result == RunAdmission::Accepted) switch_replaced = true;
			}
		}

		// ====== Schedule program data ======
		uint32_t curr_minute = curr_time / 60;
		boolean match_found = false;
		RuntimeQueueStruct *q;
		// since the granularity of start time is minute
		// we only need to check once every minute
		if (clock_valid && curr_minute != last_minute) {
			last_minute = curr_minute;

			apply_monthly_adjustment(curr_time); // check and apply monthly adjustment here, if it's selected

			// Keep IDs stable for all events in this minute. Remove expired
			// entries in reverse order after taking the notification snapshots.
			uint8_t expired[(MAX_NUM_PROGRAMS + 7) / 8] = {};
			for(pid=0; pid<pd.nprograms; ++pid) {
				pd.read(pid, &prog);	// todo future: reduce load time
				bool will_delete = false;
				unsigned char runcount = prog.check_match(curr_time, &will_delete);
				if(runcount>0) {
					// RE suppresses automatic watering, not scheduled maintenance.
					if(process_special_program_command(prog.name, curr_time)) continue;
					if(os.iopts[IOPT_REMOTE_EXT_MODE]) continue;
					const bool repeated_runonce =
						strncmp_P(prog.name, PSTR(RUNONCE_REPEAT_PREFIX), sizeof(RUNONCE_REPEAT_PREFIX) - 1) == 0;
					// Match the scheduler's manual / Run-Once exemption. A disabled
					// schedule is neither an admitted nor a weather-skipped event.
					if (will_delete) expired[pid / 8] |= 1U << (pid % 8);
					if (!os.status.enabled && !repeated_runonce) continue;
					const unsigned char queue_pid = repeated_runonce ? RUNONCE_PID : pid + 1;
					const unsigned char notif_pid = repeated_runonce ? RUNONCE_PID : pid;
					// program match found
					unsigned char wl = get_program_water_percent(prog);
					float sensor_adj = get_program_sensor_adj(pid);

					// get station ordering
					unsigned char order[os.nstations];
					prog.gen_station_runorder(runcount, order);

					const auto admission = admit_scheduled_program(prog, wl, sensor_adj, order, queue_pid);
					if(admission == RunAdmission::Accepted) {
						match_found = true;
						notif.add(NOTIFY_PROGRAM_SCHED, notif_pid, prog.use_weather?wl:100, 0, sensor_adj, prog.name);
					} else if (admission == RunAdmission::Empty) {
						// program being skipped e.g. due to 0% watering level
						notif.add(NOTIFY_PROGRAM_SCHED, notif_pid, -1,
							weather_response_is_current(monotonic_millis()) ? wt_restricted : 0, 0.f, prog.name);
					}
				}// if check_match
			}// for pid
			while (pid) {
				--pid;
				if (expired[pid / 8] & (1U << (pid % 8))) pd.del(pid);
			}

			// calculate start and end time
			if (match_found) {
				schedule_all_stations(curr_time);
			}
		}//if_check_current_minute

		// ====== Run program data ======
		// Check if a program is running currently
		// If so, do station run-time keeping
		if (os.status.program_busy){
			scheduler_tick_stations(curr_time);

			// finally, go through the queue again and clear up elements marked for removal
			int qi;
			for(qi=pd.nqueue-1;qi>=0;qi--) {
				q=pd.queue+qi;
				if(scheduler_queue_expired(*q, curr_time)) {
					pd.dequeue(qi);
				}
			}

			// process dynamic events
			process_dynamic_events(curr_time);

			scheduler_rebuild_reservations(curr_time);

			// if the runtime queue is empty
			// reset all stations
			if (!pd.nqueue) {
				// turn off all stations
				os.clear_all_station_bits();
				os.apply_all_station_bits();
				pd.reset_runtime(false); // retain station cooldown after the final cycle
				os.status.program_busy = 0; // reset program busy bit
				pd.clear_pause(); // TODO: what if pause hasn't expired and a new program is scheduled to run?

				// log flow sensor reading if flow sensor is used
				if(os.iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_FLOW) {
					write_log(LOGDATA_FLOWSENSE, curr_time);
					notif.add(NOTIFY_FLOWSENSOR, flow_pulses_since(os.flowcount_log_start, flow_count));
				}

				// in case some options have changed while executing the program
				os.status.mas = os.iopts[IOPT_MASTER_STATION]; // update master station
				os.status.mas2= os.iopts[IOPT_MASTER_STATION_2]; // update master2 station
				os.status.mas3= os.iopts[IOPT_MASTER_STATION_3]; // update master3 station
				os.status.mas4= os.iopts[IOPT_MASTER_STATION_4]; // update master4 station
			}
		}//if_some_program_is_running

		// handle master
		for (unsigned char mas = MASTER_1; mas < NUM_MASTER_ZONES; mas++) {

			unsigned char mas_id = os.masters[mas][MASOPT_SID];

			if (mas_id) { // if this master station is set
				os.set_station_bit(mas_id - 1, scheduler_master_active(mas, curr_time));
			}
		}

		if (os.status.pause_state) {
			if (os.pause_timer > 0) {
				os.pause_timer--;
			}
			if (os.pause_timer == 0) {
				os.clear_all_station_bits();
				if (scheduler_has_cycles()) pd.resume_stations();
				else pd.clear_pause();
			}
		}
		// process dynamic events
		process_dynamic_events(curr_time);

		// handle master on / off notif events
		for (unsigned char mas = MASTER_1; mas < NUM_MASTER_ZONES; mas++) {
			unsigned char mas_id = os.masters[mas][MASOPT_SID];
			if (mas_id) { // if this master station is defined
				time_os_t laston = os.masters_last_on[mas];
				unsigned char masbit = os.get_station_bit(mas_id - 1);
				if(!laston && masbit) { // master is about to turn on
					notif.add(NOTIFY_STATION_ON, mas_id - 1, 0);
					os.masters_last_on[mas] = curr_time;
				}
				if(laston > 0 && !masbit) { // master is about to turn off
					notif.add(NOTIFY_STATION_OFF, mas_id - 1,
						(curr_time>laston) ? (curr_time-laston) : 0, 0, flow_last_gpm);
					os.masters_last_on[mas] = 0;
				}
			}
		}

		// activate/deactivate valves
		os.apply_all_station_bits(overcurrent_monitor);
		process_pending_overcurrent();

#if defined(USE_DISPLAY)
		// process LCD display
		if (!ui_state && !firmware_update_display_active() && !ownership::pending() && !ownership::ap_code()[0]) {
			os.lcd_print_screen(ui_anim_chars[(uint32_t)curr_time%3]);
		}
#endif

		// handle reboot request
		// check safe_reboot condition
		if (os.status.safe_reboot && (curr_time > reboot_timer)) {
			// if no program is running at the moment
			if (!os.status.program_busy) {
				// and if no program is scheduled to run in the next minute
				bool willrun = false;
				bool will_delete = false;
				// Suppressed watering schedules must not postpone an RE reboot.
				for(pid=0; !os.iopts[IOPT_REMOTE_EXT_MODE] && pid<pd.nprograms; pid++) {
					pd.read(pid, &prog);
					if(prog.check_match(curr_time+60, &will_delete)) {
						willrun = true;
						break;
					}
				}
				if (!willrun) {
					os.reboot_dev(os.nvdata.reboot_cause);
				}
			}
		} else if(reboot_timer && (curr_time > reboot_timer)) {
			os.reboot_dev(REBOOT_CAUSE_TIMER);
		}

		// perform ntp sync
		loop_stats.finish(loop_stats.watering_ms, monotonic_millis());
		perform_ntp_sync();

		// check network connection
		if (curr_time && (curr_time % CHECK_NETWORK_INTERVAL==0))  os.status.req_network = 1;
		check_network();
		loop_stats.finish(loop_stats.sync_ms, monotonic_millis());

		// check weather
		check_weather();
		loop_stats.finish(loop_stats.weather_ms, monotonic_millis());

		// process notifier events
		if(os.network_connected()) {
			notif.run();
			loop_stats.finish(loop_stats.notify_ms, monotonic_millis());
		}

		if(os.weather_update_flag & WEATHER_UPDATE_WL) {
			// at the moment, we only send notification if water level changed
			// the other changes, such as sunrise, sunset changes are ignored for notification
			notif.add(NOTIFY_WEATHER_UPDATE, 0, os.iopts[IOPT_WATER_PERCENTAGE]);
			os.weather_update_flag = 0;
		}
		static unsigned char reboot_notification = 1;
		if(reboot_notification) {
			reboot_notification = 0;
			notif.add(NOTIFY_REBOOT);
		}
	}

		#if !defined(ARDUINO)
		delay(1); // For OSPI/LINUX, sleep 1 ms to minimize CPU usage
	#endif
}

/** Check and process special program command */
static bool process_special_program_command(const char* pname, uint32_t curr_time) {
	if(pname[0]==':') {	// special command start with :
		if(strncmp(pname, ":>reboot_now", 12) == 0) {
			os.status.safe_reboot = 0; // reboot regardless of program status
			reboot_timer = curr_time + 65; // set a timer to reboot in 65 seconds
			// this is to avoid the same command being executed again right after reboot
			return true;
		} else if(strncmp(pname, ":>reboot", 8) == 0) {
			os.status.safe_reboot = 1; // by default reboot should only happen when controller is idle
			reboot_timer = curr_time + 65; // set a timer to reboot in 65 seconds
			// this is to avoid the same command being executed again right after reboot
			return true;
		}
	}
	return false;
}

/** Make weather query */
void check_weather() {
	// Cache expiration is local state maintenance and must not depend on the
	// network or on whether a program is currently running.
	MaintainWeatherSensors();
	bool can_query = os.status.network_fails == 0 &&
		!os.iopts[IOPT_REMOTE_EXT_MODE] && !os.status.program_busy &&
		os.network_connected();
	if (can_query) {
		CheckWeatherSensors();

		time_os_t ntz = os.now_tz();
		if (!os.checkwt_lasttime || (ntz > os.checkwt_lasttime + CHECK_WEATHER_TIMEOUT)) {
			os.checkwt_lasttime = ntz;
			#if defined(USE_DISPLAY)
			if (!ui_state) {
				os.lcd_print_line_clear_pgm(PSTR("Check Weather..."),1);
			}
			#endif
			GetWeather();
		}
	}

	// A query gets the first chance to refresh the response. If that did not
	// happen, converge stale persisted/UI state without depending on connectivity.
	// Defer configuration writes while watering; consumers already use the safe
	// effective value even when this cleanup has not run yet.
	if (!os.status.program_busy) weather_converge_stale_state(monotonic_millis());
}

/** Refresh the network status used by scheduled network services.
 *
 * Deliberately limited to the ESP8266 W5500 path. This runs only once every
 * CHECK_NETWORK_INTERVAL seconds, and network_fails suppresses MQTT publishes
 * and weather queries. Raising it here for WiFi, ESP32, or ENC28J60 would let a
 * momentary disconnect sampled at this instant keep those services suppressed
 * for a further full interval after connectivity had already returned. Only the
 * W5500 path has the one-second health check in service_w5500_recovery() to
 * clear the counter again promptly, so only it can afford to raise it here.
 */
static void check_network() {
	if (!os.status.req_network) return;
	os.status.req_network = 0;
	#if defined(ESP8266)
	if (!useEth || !eth.is_w5500()) return;
	if (eth.fault_pending()) os.status.network_fails = 3;
	else if (eth.connected()) os.status.network_fails = 0;
	else if (os.status.network_fails < 3) os.status.network_fails++;
	#endif
}

static void perform_ntp_sync() {
#if defined(ARDUINO)
	const bool requested = os.status.req_ntpsync;
	os.status.req_ntpsync = 0;
	const uint32_t utc = poll_ntp(os.iopts[IOPT_USE_NTP], requested, os.network_connected(),
		os.status.program_busy, &os.iopts[IOPT_NTP_IP1]);
	if (utc) {
		setTime(utc);
		RTC.set(utc);
	}
#endif
}

	#if !defined(ARDUINO) // main function for RPI/LINUX
int main(int argc, char *argv[]) {
	// Disable buffering to work with systemctl journal
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("Starting OpenSprinkler\n");

	bool reset_password = false;
	static const option long_options[] = {{"reset-password", no_argument, nullptr, 'P'}, {nullptr, 0, nullptr, 0}};
	int opt;
	while(-1 != (opt = getopt_long(argc, argv, "d:", long_options, nullptr))) {
		switch(opt) {
		case 'P':
			reset_password = true;
			break;
		case 'd':
			set_data_dir(optarg);
			break;
		default:
			// ignore options we don't understand
			break;
		}
	}
	// Recovery is an offline operation on the same data directory. Lock the
	// directory for the service lifetime so two (8) processes cannot race it.
	int lock = open(get_data_dir(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0) {
		const int error = errno;
		const bool busy = lock >= 0 && error == EWOULDBLOCK;
		if (lock >= 0) close(lock);
		lock = -1;
		if (busy) {
			fprintf(stderr, "OpenSprinkler data directory is in use; stop the running service first\n");
			return 1;
		}
		fprintf(stderr, "Cannot lock OpenSprinkler data directory: %s%s\n", strerror(error),
			reset_password ? "; password recovery refused" : "; continuing without a directory lock");
		if (reset_password) return 1;
	}
	if (reset_password) {
		const bool ok = file_exists(DONE_FILENAME) &&
			file_read_byte(IOPTS_FILENAME, IOPT_FW_VERSION) == OS_FW_VERSION && ownership::reset_password();
		printf("%s\n", ok ? "Password reset. Restart OpenSprinkler and read the setup code from its log." : "Password reset failed.");
		close(lock);
		return ok ? 0 : 1;
	}

	do_setup();

	while(true) {
		do_loop();
	}
	return 0;
}
#endif
