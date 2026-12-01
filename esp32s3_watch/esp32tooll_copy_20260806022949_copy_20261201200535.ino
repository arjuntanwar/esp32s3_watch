// ESP32_Multi_Tool.ino
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <EEPROM.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SPIFFS.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <DNSServer.h>
//#include <IRremoteESP8266.h>
//#include <IRsend.h>
//#include <IRrecv.h>
//#include <IRutils.h>
#include <ArduinoJson.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <time.h>
#include <sys/time.h>
#include "esp_sntp.h" // Direct ESP-IDF SNTP API

// ============================================================
// COMPATIBILITY WRAPPERS FOR ARDUINO ESP32 CORE 2.0.x
// ============================================================
#ifndef esp_sntp_enabled
  #define esp_sntp_enabled sntp_enabled
#endif
#ifndef esp_sntp_stop
  #define esp_sntp_stop sntp_stop
#endif
#ifndef esp_sntp_setoperatingmode
  #define esp_sntp_setoperatingmode sntp_setoperatingmode
#endif
#ifndef ESP_SNTP_OPMODE_POLL
  #define ESP_SNTP_OPMODE_POLL SNTP_OPMODE_POLL
#endif
#ifndef esp_sntp_setservername
  #define esp_sntp_setservername sntp_setservername
#endif
#ifndef esp_sntp_init
  #define esp_sntp_init sntp_init
#endif
#ifndef esp_sntp_get_system_time
  #define esp_sntp_get_system_time sntp_get_system_time
#endif
#ifndef esp_sntp_get_sync_status
  #define esp_sntp_get_sync_status sntp_get_sync_status
#endif

// Include all headers
#include "pins.h"
#include "config.h"
#include "icons.h"
#include "utils.h"
#include "menu.h"
#include "chat.h"
#include "rogue_ap.h"
#include "phishing_pages.h"
#include "credentials.h"
#include "wifi_scanner.h"
#include "settings.h"
#include "about.h"
#include "deauther.h"
#include "marauder_ble.h"
#include "wifi_brute.h"
#include "wifi_beacon_flood.h"
#include "file_manager.h"
#include "packet_monitor.h"
//#include "network_mapper.h"
#include "handshake_capture.h"
//#include "ir_tools.h"
#include "ota.h"
#include "ble_remote.h"

// =================================================
// GLOBAL OBJECTS
// =================================================
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R2, U8X8_PIN_NONE);

WebServer webServer(80);
WebSocketsServer webSocket = WebSocketsServer(WS_PORT);
DNSServer dnsServer;

//IRsend irsend(IR_SEND_PIN);
//IRrecv irrecv(IR_RECV_PIN);
//decode_results irResults;

uint8_t oledBrightness = 128;
bool wifiAPActive = false;
String currentAPSSID = "";

// Battery variables
int batteryLevel = 85;
int batteryVoltage = 0;

// ============================================================
// WATCH MODE
// ============================================================
bool watchModeActive = true;

// ============================================================
// TIME VARIABLES
// ============================================================
uint64_t rtc_unixTime       = 1704067200ULL;
uint64_t rtc_timeSet        = false;
uint64_t rtc_timeSynced     = false;
uint64_t rtc_bootCount      = 0ULL;

int hours = 12, minutes = 0, seconds = 0;
int day = 1, month = 1, year = 2024;
int weekDay = 3;
unsigned long lastTick = 0;
unsigned long lastActivityTime = 0;

// Lower bound timestamp validation for 2026+
const uint64_t FALLBACK_UNIX  = 1704067200ULL;
const uint64_t MIN_VALID_UNIX = 1767225600ULL; // Jan 1, 2026

// ============================================================
// HARDCODED WIFI CREDENTIALS (used only for background time sync)
// ============================================================
const char* WIFI_SYNC_SSID = "FPV_CAM";
const char* WIFI_SYNC_PASS = "12345678";

// ============================================================
// NTP SERVERS
// ============================================================
const char* ntpServers[] = {
    "pool.ntp.org",
    "time.google.com",
    "time.cloudflare.com"
};
const int ntpServerCount = 3;

// ============================================================
// BACKGROUND WIFI + NTP SYNC STATE MACHINE
// ============================================================
enum WiFiSyncState {
    WSYNC_IDLE = 0,
    WSYNC_CONNECTING,
    WSYNC_WAITING_NTP,
    WSYNC_DONE,
    WSYNC_FAILED
};

WiFiSyncState wifiSyncState = WSYNC_IDLE;
unsigned long wifiSyncStateStart  = 0;
unsigned long wifiSyncLastAttempt = 0;
unsigned long wifiSyncCooldown    = 0;
uint8_t       wifiSyncFailCount   = 0;

const unsigned long WSYNC_COOLDOWN_SUCCESS = 6UL * 3600UL * 1000UL;  // 6 hours
const unsigned long WSYNC_COOLDOWN_MIN     = 60UL * 1000UL;          // 60 s
const unsigned long WSYNC_COOLDOWN_MAX     = 3600UL * 1000UL;        // 1 hour
const unsigned long WSYNC_CONNECT_TIMEOUT  = 8000UL;                 // 8 s
const unsigned long WSYNC_NTP_TIMEOUT      = 30000UL;                // 30 s timeout

// ============================================================
// FUNCTION PROTOTYPES
// ============================================================
void displayWatchFace();
void updateTimeCounter();
void convertUnixToTime(uint64_t unixTime);
String getWeekday();
int getDaysInMonth(int month, int year);
void updateTimeFromUnix();
bool wifiSyncTick();
bool fetchTimeHTTP();

// ============================================================
// MODULE MANAGER — method implementations
// ============================================================

extern bool watchModeActive;
extern int currentScreen;
void displayWatchFace();

void ModuleManager::saveWiFiState() {
    _savedWiFiMode = WiFi.getMode();
    _savedWiFiState = (_savedWiFiMode != WIFI_OFF);
    if (_savedWiFiState) {
        if (_savedWiFiMode & WIFI_STA) {
            _savedSSID = WiFi.SSID();
            _savedPassword = WiFi.psk();
            _savedWiFiChannel = WiFi.channel();
        }
    }
}

void ModuleManager::restoreWiFiState() {
    Serial.println("🔄 Restoring WiFi state...");
    WiFi.disconnect(true);
    delay(50);
    esp_wifi_stop();
    delay(50);

    if (_savedWiFiState) {
        WiFi.mode(_savedWiFiMode);
        if (_savedWiFiMode & WIFI_AP) {
            WiFi.softAP(_savedSSID.c_str(), _savedPassword.c_str(), _savedWiFiChannel);
        }
        if (_savedWiFiMode & WIFI_STA) {
            WiFi.begin(_savedSSID.c_str(), _savedPassword.c_str());
        }
    } else {
        WiFi.mode(WIFI_OFF);
    }
    delay(50);
    Serial.println("✅ WiFi state restored");
}

void ModuleManager::forceCleanup() {
    Serial.println("⚠️ Force cleanup initiated...");
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    SPIFFS.end();
    delay(50);
    SPIFFS.begin(true);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(100);
    Serial.println("✅ Force cleanup complete");
}

ModuleManager::ModuleManager() {
    _currentState = MODULE_UNINITIALIZED;
    _activeModuleIndex = -1;
    _moduleActive = false;
    _moduleStartTime = 0;
    _exiting = false;
    _exitStartTime = 0;
    _savedWiFiMode = WIFI_OFF;
    _savedWiFiState = false;
    _savedWiFiChannel = 6;
    _wasBLEActive = false;
    _wasIRActive = false;
}

bool ModuleManager::enterModule(int index) {
    if (index < 0 || index >= itemCount) return false;
    if (menuItems[index].setupFunc == nullptr) return false;

    // Abort background sync if a module takes control
    if (wifiSyncState == WSYNC_CONNECTING || wifiSyncState == WSYNC_WAITING_NTP) {
        Serial.println("⚠️ Aborting background WiFi sync — module taking over");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        if (esp_sntp_enabled()) esp_sntp_stop();
        wifiSyncState = WSYNC_IDLE;
        wifiSyncLastAttempt = millis();
        wifiSyncCooldown = WSYNC_COOLDOWN_MIN;
    }

    watchModeActive = false;

    saveWiFiState();
    _activeModuleIndex = index;
    _moduleActive = true;
    _moduleStartTime = millis();
    currentScreen = 1;
    _currentState = MODULE_INITIALIZED;
    _exiting = false;

    menuItems[index].setupFunc();
    menuItems[index].isRunning = true;
    menuItems[index].entryTime = millis();
    _currentState = MODULE_RUNNING;

    Serial.printf("✅ Module entered: %s\n", menuItems[index].name);
    return true;
}

void ModuleManager::exitModule() {
    if (!_moduleActive || _exiting) return;
    _exiting = true;
    _exitStartTime = millis();
    int index = _activeModuleIndex;

    Serial.printf("🧹 Exiting module: %s\n", menuItems[index].name);

    if (index >= 0 && index < itemCount) {
        _currentState = MODULE_STOPPING;
        if (menuItems[index].cleanupFunc != nullptr) {
            menuItems[index].cleanupFunc();
            Serial.printf("  ✅ Module cleanup done\n");
        } else {
            Serial.printf("  ⚠️ No cleanup function\n");
        }
        menuItems[index].isRunning = false;
        menuItems[index].exitTime = millis();
    }

    performSystemCleanup();
    restoreWiFiState();

    _moduleActive = false;
    _activeModuleIndex = -1;
    currentScreen = 0;
    _currentState = MODULE_UNINITIALIZED;
    _exiting = false;

    watchModeActive = true;
    displayWatchFace();
    Serial.println("✅ Module exit complete - returned to watch mode");
}

void ModuleManager::performSystemCleanup() {
    Serial.println("  🔄 System cleanup...");
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    SPIFFS.end();
    delay(50);
    if (!SPIFFS.begin(true)) {
        Serial.println("  ⚠️ SPIFFS restart failed");
    }
    Serial.println("  ✅ System cleanup done");
}

void ModuleManager::emergencyExit() {
    Serial.println("🚨 EMERGENCY EXIT!");
    forceCleanup();
    _moduleActive = false;
    _activeModuleIndex = -1;
    currentScreen = 0;
    _currentState = MODULE_UNINITIALIZED;
    _exiting = false;
    watchModeActive = true;
    displayWatchFace();
}

bool ModuleManager::isModuleActive() { return _moduleActive; }
bool ModuleManager::isExiting() { return _exiting; }
int ModuleManager::getActiveModuleIndex() { return _activeModuleIndex; }
uint32_t ModuleManager::getModuleUptime() {
    return _moduleActive ? (millis() - _moduleStartTime) : 0;
}
ModuleState ModuleManager::getState() { return _currentState; }

// Global instance
ModuleManager moduleManager;

// ============================================================
// TIME FUNCTIONS
// ============================================================
int getDaysInMonth(int month, int year) {
    if (month == 2) {
        if ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)) return 29;
        return 28;
    }
    if (month == 4 || month == 6 || month == 9 || month == 11) return 30;
    return 31;
}

void convertUnixToTime(uint64_t unixTime) {
    const uint64_t TZ_OFFSET = 19800ULL;   // IST +5:30
    uint64_t localTime = unixTime + TZ_OFFSET;

    seconds = localTime % 60;
    uint64_t totalMinutes = localTime / 60;
    minutes = totalMinutes % 60;
    uint64_t totalHours = totalMinutes / 60;
    hours = totalHours % 24;

    uint64_t days = totalHours / 24;
    year = 1970;

    while (true) {
        int daysInYear = ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)) ? 366 : 365;
        if (days >= (uint64_t)daysInYear) {
            days -= daysInYear;
            year++;
        } else {
            break;
        }
    }

    month = 1;
    while (true) {
        int dim = getDaysInMonth(month, year);
        if (days >= (uint64_t)dim) {
            days -= dim;
            month++;
        } else {
            break;
        }
    }

    day = days + 1;
    uint64_t totalDaysSince1970 = totalHours / 24;
    weekDay = (4 + totalDaysSince1970) % 7;   // Jan 1 1970 = Thursday
}

void updateTimeFromUnix() {
    convertUnixToTime(rtc_unixTime);
}

String getWeekday() {
    static const char* days[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    return String(days[weekDay % 7]);
}

uint64_t getCurrentUnixTime() {
    return rtc_unixTime + ((millis() - lastTick) / 1000);
}

void updateTimeCounter() {
    unsigned long now = millis();
    unsigned long elapsed = now - lastTick;

    if (elapsed >= 1000) {
        uint32_t deltaSeconds = elapsed / 1000;
        rtc_unixTime += deltaSeconds;
        lastTick += deltaSeconds * 1000;

        updateTimeFromUnix();

        if (watchModeActive && currentScreen == 0) {
            displayWatchFace();
        }
    }
}

// ============================================================
// HTTPS TIME FALLBACK (HTTPS / Certificate Bypass)
// ============================================================
bool fetchTimeHTTP() {
    WiFiClientSecure client;
    client.setInsecure(); // Skip certificate verification for time fetching

    HTTPClient http;
    Serial.println("🌐 Attempting HTTPS Time Fallback...");

    http.begin(client, "https://worldtimeapi.org/api/timezone/Asia/Kolkata");
    http.setTimeout(5000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    int httpCode = http.GET();
    if (httpCode == HTTP_CODE_OK) {
        String payload = http.getString();
        int idx = payload.indexOf("\"unixtime\":");
        if (idx > 0) {
            int start = idx + 11;
            int end = payload.indexOf(",", start);
            String ts = payload.substring(start, end);
            uint64_t parsedUnix = strtoull(ts.c_str(), NULL, 10);

            if (parsedUnix > MIN_VALID_UNIX) {
                rtc_unixTime    = parsedUnix;
                rtc_timeSet     = true;
                rtc_timeSynced  = true;
                lastTick        = millis();
                updateTimeFromUnix();

                struct timeval set_tv;
                set_tv.tv_sec  = (time_t)parsedUnix;
                set_tv.tv_usec = 0;
                settimeofday(&set_tv, NULL);

                Serial.printf("✅ [HTTP] Sync success (UTC): %llu\n", rtc_unixTime);
                Serial.printf("   Local IST: %02d:%02d:%02d %02d/%02d/%04d\n",
                              hours, minutes, seconds, day, month, year);
                http.end();
                return true;
            } else {
                Serial.println("❌ [HTTP] Timestamp prior to minimum threshold");
            }
        } else {
            Serial.println("❌ [HTTP] No unixtime field in payload");
        }
    } else {
        Serial.printf("❌ [HTTP] Request failed, code: %d\n", httpCode);
    }

    http.end();
    return false;
}

// ============================================================
// BACKGROUND WIFI + NTP SYNC STATE MACHINE
// ============================================================
bool wifiSyncTick() {
    unsigned long now = millis();

    // Do not alter WiFi while in interactive UI modules
    if (currentScreen != 0) return false;

    switch (wifiSyncState) {

        // ─────────────────────────────────────────
        case WSYNC_IDLE: {
            bool needSync = !rtc_timeSynced;

            if (!needSync) {
                if (now - wifiSyncLastAttempt < wifiSyncCooldown) return false;
                needSync = true;
            }

            if (wifiSyncFailCount > 0 && now - wifiSyncLastAttempt < wifiSyncCooldown) {
                return false;
            }

            Serial.println("🕐 [bg] Starting WiFi for NTP sync...");
            Serial.printf("   SSID: %s\n", WIFI_SYNC_SSID);
            WiFi.mode(WIFI_STA);
            WiFi.begin(WIFI_SYNC_SSID, WIFI_SYNC_PASS);
            wifiSyncState = WSYNC_CONNECTING;
            wifiSyncStateStart = now;
            return false;
        }

        // ─────────────────────────────────────────
        case WSYNC_CONNECTING: {
            if (WiFi.status() == WL_CONNECTED) {
                Serial.println("✅ [bg] WiFi connected - starting SNTP...");
                Serial.printf("   IP: %s\n", WiFi.localIP().toString().c_str());

                if (esp_sntp_enabled()) {
                    esp_sntp_stop();
                    delay(100);
                }

                esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
                esp_sntp_setservername(0, (char*)ntpServers[0]);
                esp_sntp_setservername(1, (char*)ntpServers[1]);
                esp_sntp_setservername(2, (char*)ntpServers[2]);
                esp_sntp_init();

                Serial.println("   ✅ SNTP client started");

                wifiSyncState = WSYNC_WAITING_NTP;
                wifiSyncStateStart = now;
                return false;
            }

            if (now - wifiSyncStateStart > WSYNC_CONNECT_TIMEOUT) {
                Serial.println("❌ [bg] WiFi connect timeout");
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                wifiSyncState = WSYNC_FAILED;
                wifiSyncStateStart = now;
                return false;
            }
            return false;
        }

        // ─────────────────────────────────────────
        case WSYNC_WAITING_NTP: {
            uint32_t sntpSec = 0;
            uint32_t sntpFrac = 0;
            esp_sntp_get_system_time(&sntpSec, &sntpFrac);

            time_t sysTime = time(nullptr);
            sntp_sync_status_t sntpStatus = esp_sntp_get_sync_status();

            static unsigned long lastDebug = 0;
            if (now - lastDebug > 2000) {
                lastDebug = now;
                Serial.printf("🔍 NTP: status=%d, sntp=%lu, sys=%ld (%.1fs)\n",
                              (int)sntpStatus,
                              (unsigned long)sntpSec,
                              (long)sysTime,
                              (now - wifiSyncStateStart) / 1000.0);
            }

            // Reject fallbacks explicitly
            uint64_t validTime = 0;
            if (sntpStatus == SNTP_SYNC_STATUS_COMPLETED && (uint64_t)sntpSec > MIN_VALID_UNIX) {
                validTime = (uint64_t)sntpSec;
            } else if ((uint64_t)sysTime > MIN_VALID_UNIX && 
                       (uint64_t)sysTime != FALLBACK_UNIX && 
                       (uint64_t)sysTime != rtc_unixTime) {
                validTime = (uint64_t)sysTime;
            }

            if (validTime > 0) {
                rtc_unixTime    = validTime;
                rtc_timeSet     = true;
                rtc_timeSynced  = true;
                lastTick        = millis();
                updateTimeFromUnix();

                struct timeval set_tv;
                set_tv.tv_sec  = (time_t)validTime;
                set_tv.tv_usec = (suseconds_t)(sntpFrac / 1000);
                settimeofday(&set_tv, NULL);

                Serial.printf("✅ [bg] Time synced (UTC): %llu\n", rtc_unixTime);
                Serial.printf("   Local IST: %02d:%02d:%02d %02d/%02d/%04d\n",
                              hours, minutes, seconds, day, month, year);

                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                if (esp_sntp_enabled()) esp_sntp_stop();

                wifiSyncState       = WSYNC_DONE;
                wifiSyncStateStart  = now;
                wifiSyncLastAttempt = now;
                wifiSyncCooldown    = WSYNC_COOLDOWN_SUCCESS;
                wifiSyncFailCount   = 0;

                if (watchModeActive && currentScreen == 0) {
                    displayWatchFace();
                }
                return true;
            }

            if (now - wifiSyncStateStart > WSYNC_NTP_TIMEOUT) {
                Serial.printf("❌ [bg] NTP timeout (status=%d, sntp=%lu, sys=%ld). Testing HTTPS...\n",
                              (int)sntpStatus, (unsigned long)sntpSec, (long)sysTime);

                // Attempt HTTPS sync fallback if NTP UDP fails
                if (fetchTimeHTTP()) {
                    WiFi.disconnect(true);
                    WiFi.mode(WIFI_OFF);
                    if (esp_sntp_enabled()) esp_sntp_stop();

                    wifiSyncState       = WSYNC_DONE;
                    wifiSyncStateStart  = now;
                    wifiSyncLastAttempt = now;
                    wifiSyncCooldown    = WSYNC_COOLDOWN_SUCCESS;
                    wifiSyncFailCount   = 0;

                    if (watchModeActive && currentScreen == 0) {
                        displayWatchFace();
                    }
                    return true;
                }

                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
                if (esp_sntp_enabled()) esp_sntp_stop();
                wifiSyncState = WSYNC_FAILED;
                wifiSyncStateStart = now;
            }
            return false;
        }

        // ─────────────────────────────────────────
        case WSYNC_DONE: {
            if (now - wifiSyncLastAttempt >= wifiSyncCooldown) {
                wifiSyncState = WSYNC_IDLE;
            }
            return false;
        }

        // ─────────────────────────────────────────
        case WSYNC_FAILED: {
            wifiSyncFailCount++;
            if (wifiSyncFailCount == 1)      wifiSyncCooldown = 60UL * 1000UL;
            else if (wifiSyncFailCount == 2) wifiSyncCooldown = 120UL * 1000UL;
            else if (wifiSyncFailCount == 3) wifiSyncCooldown = 300UL * 1000UL;
            else if (wifiSyncFailCount == 4) wifiSyncCooldown = 600UL * 1000UL;
            else if (wifiSyncFailCount == 5) wifiSyncCooldown = 1800UL * 1000UL;
            else                             wifiSyncCooldown = WSYNC_COOLDOWN_MAX;

            wifiSyncLastAttempt = now;
            wifiSyncState = WSYNC_IDLE;
            Serial.printf("   Retry in %lu s\n", wifiSyncCooldown / 1000);
            return false;
        }
    }
    return false;
}

// ============================================================
// WATCH FACE
// ============================================================
void displayWatchFace() {
    u8g2.clearBuffer();

    char timeStr[10];
    sprintf(timeStr, "%02d:%02d", hours, minutes);

    char dateStr[20];
    sprintf(dateStr, "%s %02d/%02d", getWeekday().c_str(), day, month);

    char secStr[5];
    sprintf(secStr, "%02d", seconds);

    u8g2.setFont(u8g2_font_logisoso28_tr);
    int w = u8g2.getStrWidth(timeStr);
    u8g2.drawStr((128 - w) / 2, 40, timeStr);

    u8g2.setFont(u8g2_font_6x10_tf);
    w = u8g2.getStrWidth(secStr);
    u8g2.drawStr((128 - w) / 2, 50, secStr);

    u8g2.setFont(u8g2_font_6x10_tf);
    w = u8g2.getStrWidth(dateStr);
    u8g2.drawStr((128 - w) / 2, 62, dateStr);

    u8g2.setFont(u8g2_font_4x6_tf);
    char batStr[8];
    sprintf(batStr, "%d%%", batteryLevel);
    u8g2.drawStr(110, 6, batStr);

    if (rtc_timeSynced) {
        u8g2.drawBox(0, 0, 4, 4);
    }

    u8g2.sendBuffer();
}

// ============================================================
// BATTERY
// ============================================================
int readBatteryMillivolts() {
    int adcValue = analogRead(BATTERY_PIN);
    float voltage = (adcValue * 3.3) / 4095.0;
    voltage = voltage * 2.0;
    return (int)(voltage * 1000);
}

int getBatteryPercentage() {
    int mV = readBatteryMillivolts();
    if (mV >= 4200) return 100;
    if (mV <= 3000) return 0;
    int percentage = (int)((mV - 3000) / (4200.0 - 3000.0) * 100);
    if (percentage > 100) percentage = 100;
    if (percentage < 0) percentage = 0;
    return percentage;
}

// ============================================================
// SETUP
// ============================================================
void setup() {
    Serial.begin(115200);
    delay(100);

    Wire.begin(OLED_SDA, OLED_SCL);
    Wire.setClock(400000);
    u8g2.begin();

    oledBrightness = EEPROM.read(0);
    if (oledBrightness < 10 || oledBrightness > 255) oledBrightness = 128;
    u8g2.setContrast(oledBrightness);

    pinMode(OLED_POWER_PIN, OUTPUT);
    digitalWrite(OLED_POWER_PIN, HIGH);
    delay(100);

    Serial.println("\n=== ESP32 MULTI-TOOL v3.0 ===\n");

    if (!rtc_timeSet || rtc_unixTime < MIN_VALID_UNIX) {
        rtc_unixTime = FALLBACK_UNIX;
        rtc_timeSet = true;
        rtc_timeSynced = false;
    }

    struct timeval tv;
    tv.tv_sec = rtc_unixTime;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);

    updateTimeFromUnix();
    lastTick = millis();

    watchModeActive = true;
    displayWatchFace();

    if (psramFound()) {
        Serial.println("✅ PSRAM Found!");
        Serial.printf("📊 PSRAM Size: %d KB\n", ESP.getPsramSize() / 1024);
        Serial.printf("📊 Free PSRAM: %d KB\n", ESP.getFreePsram() / 1024);
    } else {
        Serial.println("⚠️ PSRAM Not Found");
    }

    analogReadResolution(12);
    EEPROM.begin(EEPROM_SIZE);

    for (int i = 0; i < 4; i++) {
        pinMode(buttonPins[i], INPUT_PULLUP);
        Serial.printf("Pin %d: %d\n", buttonPins[i], digitalRead(buttonPins[i]));
    }

    if (!SPIFFS.begin(true)) {
        Serial.println("SPIFFS Mount Failed");
    } else {
        Serial.println("SPIFFS Mounted");
    }

    loadCredentials();
    initMenu();
    Serial.printf("📊 Credentials: %d\n", credCount);
    Serial.printf("📊 Modules: %d\n", itemCount);
    printStorageInfo();

    wifiSyncState = WSYNC_IDLE;
    wifiSyncLastAttempt = 0;
    wifiSyncCooldown = 0;
    wifiSyncFailCount = 0;

    watchModeActive = true;
    displayWatchFace();

    Serial.println("✅ ALL MODULES READY!");
    Serial.printf("📊 Free Heap: %d KB\n", ESP.getFreeHeap() / 1024);
    Serial.printf("⏰ Current Time: %02d:%02d:%02d %02d/%02d/%04d\n",
                  hours, minutes, seconds, day, month, year);
    Serial.println("\n⌚ WATCH MODE - Showing time");
}

// ============================================================
// LOOP
// ============================================================
void loop() {
    updateTimeCounter();
    wifiSyncTick();

    static unsigned long lastBattery = 0;
    if (millis() - lastBattery > 5000) {
        lastBattery = millis();
        batteryLevel = getBatteryPercentage();
    }

    webServer.handleClient();

    if (watchModeActive && currentScreen == 0) {
        static unsigned long lastWatchButton = 0;
        unsigned long now = millis();

        if (now - lastWatchButton < DEBOUNCE) return;

        bool up   = digitalRead(BTN_UP)     == LOW;
        bool down = digitalRead(BTN_DOWN)   == LOW;
        bool sel  = digitalRead(BTN_SELECT) == LOW;
        bool back = digitalRead(BTN_BACK)   == LOW;

        if (up || down || sel || back) {
            lastActivityTime = now;
        }

        if (up && !down && !sel && !back) {
            lastWatchButton = now;
            Serial.println("📱 Opening Multi-Tool menu...");
            watchModeActive = false;
            drawMenu();
            return;
        }

        return;
    }

    if (currentScreen == 0) {
        if (itemCount == 0) {
            delay(50);
            return;
        }

        if (isButtonPressed(BTN_UP)) {
            selectedItem = (selectedItem - 1 + itemCount) % itemCount;
            drawMenu();
            lastActivityTime = millis();
        } else if (isButtonPressed(BTN_DOWN)) {
            selectedItem = (selectedItem + 1) % itemCount;
            drawMenu();
            lastActivityTime = millis();
        } else if (isButtonPressed(BTN_SELECT)) {
            Serial.printf("Entering module: %d\n", selectedItem);
            moduleManager.enterModule(selectedItem);
            lastActivityTime = millis();
        } else if (isButtonPressed(BTN_BACK)) {
            watchModeActive = true;
            currentScreen = 0;
            displayWatchFace();
        }
    } else {
        if (selectedItem >= 0 && selectedItem < itemCount &&
            menuItems[selectedItem].loopFunc != nullptr) {
            menuItems[selectedItem].loopFunc();
        }
    }

    delay(10);
}