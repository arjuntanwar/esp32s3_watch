#include "wifi_scanner.h"
#include "config.h"
#include "utils.h"
#include "icons.h"
#include "menu.h"
#include <WiFi.h>
#include <U8g2lib.h>
#include "pins.h"

extern U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2;

String wifiSSID[20], wifiBSSID[20];
int wifiCh[20], wifiRSSI[20], wifiCount = 0;
int wifiDetailIndex = 0;
int wifiMenuState = 0;
unsigned long wifiLastScan = 0;
bool wifiScanning = false;

// =================================================
// HELPER: Truncate SSID to fit display width
// =================================================
static String truncateSSID(const String& ssid, int maxLen) {
    if ((int)ssid.length() <= maxLen) return ssid;
    if (maxLen <= 2) return ssid.substring(0, maxLen);
    return ssid.substring(0, maxLen - 1) + "~";
}

// =================================================
// SETUP
// =================================================
void wifiScannerSetup() {
    enableWiFi();
    wifiCount = 0;
    wifiMenuState = 0;
    wifiDetailIndex = 0;
    wifiScanning = false;
    wifiLastScan = 0;

    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawXBMP(56, 5, 16, 16, icon_wifi);
    CenteredStr(25, "WiFi Scanner");
    CenteredStr(40, "SELECT: Scan");
    CenteredStr(55, "BACK: Exit");
    u8g2.sendBuffer();
}

// =================================================
// LOOP
// =================================================
void wifiScannerLoop() {
    if(isButtonPressed(BTN_BACK)) {
        exitModule();
        return;
    }

    // ============================
    // STATE 0: Scan prompt
    // ============================
    if(wifiMenuState == 0) {
        u8g2.clearBuffer();
        u8g2.setFont(u8g2_font_6x10_tr);
        u8g2.drawXBMP(56, 5, 16, 16, icon_wifi);
        CenteredStr(25, "WiFi Scanner");

        if (wifiScanning) {
            CenteredStr(40, "Scanning...");
        } else {
            CenteredStr(40, "SELECT: Scan");
        }
        CenteredStr(55, "BACK: Exit");

        if (wifiCount > 0) {
            char countStr[20];
            sprintf(countStr, "Found: %d", wifiCount);
            u8g2.setCursor(0, 63);
            u8g2.print(countStr);
        }

        u8g2.sendBuffer();

        if(isButtonPressed(BTN_SELECT) && !wifiScanning) {
            wifiScanning = true;
            u8g2.clearBuffer();
            CenteredStr(30, "Scanning...");
            u8g2.sendBuffer();

            WiFi.scanDelete();
            delay(100);
            WiFi.mode(WIFI_STA);
            delay(100);

            int n = WiFi.scanNetworks();
            wifiLastScan = millis();

            if(n > 0) {
                wifiCount = min(n, 20);
                for(int i = 0; i < wifiCount; i++) {
                    wifiSSID[i] = WiFi.SSID(i);
                    if(wifiSSID[i].length() == 0) wifiSSID[i] = "Hidden";
                    wifiBSSID[i] = WiFi.BSSIDstr(i);

                    int ch = WiFi.channel(i);
                    if (ch == 0 || ch > 13) ch = 1;

                    wifiCh[i] = ch;
                    wifiRSSI[i] = WiFi.RSSI(i);

                    Serial.printf("  %d. %s CH: %d RSSI: %d\n",
                                 i+1,
                                 wifiSSID[i].c_str(),
                                 wifiCh[i],
                                 wifiRSSI[i]);
                }
                wifiMenuState = 1;
                wifiDetailIndex = 0;
            } else {
                u8g2.clearBuffer();
                CenteredStr(30, "No Networks!");
                u8g2.sendBuffer();
                delay(1000);
                wifiMenuState = 0;
            }
            WiFi.scanDelete();
            wifiScanning = false;
        }
        return;
    }

    // ============================
    // STATE 1: Clean list — SSID names only
    // ============================
    if(wifiMenuState == 1) {
        static String displayItems[20];
        static const char* items[20];

        for(int i = 0; i < wifiCount; i++) {
            // Just the SSID, truncated to fit the box
            displayItems[i] = truncateSSID(wifiSSID[i], 18);
            items[i] = displayItems[i].c_str();
        }

        drawScrollingMenu(items, wifiCount, wifiDetailIndex, 4, "Networks", 2);

        if(isButtonPressed(BTN_UP)) {
            wifiDetailIndex = (wifiDetailIndex - 1 + wifiCount) % wifiCount;
        }
        if(isButtonPressed(BTN_DOWN)) {
            wifiDetailIndex = (wifiDetailIndex + 1) % wifiCount;
        }
        if(isButtonPressed(BTN_SELECT)) {
            wifiMenuState = 2;   // → detail view
        }
        if(isButtonPressed(BTN_BACK)) {
            wifiMenuState = 0;
        }
        return;
    }

    // ============================
    // STATE 2: Detail view (CH + RSSI + bars here)
    // ============================
    if(wifiMenuState == 2) {
        u8g2.clearBuffer();
        u8g2.setFont(u8g2_font_5x7_tf);
        u8g2.drawXBMP(56, 0, 16, 16, icon_wifi);
        u8g2.drawLine(0, 12, 128, 12);

        // SSID (full name, truncated only if truly huge)
        u8g2.setCursor(0, 22);
        u8g2.print("SSID: ");
        String ssidFull = wifiSSID[wifiDetailIndex];
        if (ssidFull.length() > 20) {
            u8g2.print(ssidFull.substring(0, 18).c_str());
            u8g2.print("..");
        } else {
            u8g2.print(ssidFull.c_str());
        }

        // BSSID
        u8g2.setCursor(0, 32);
        u8g2.print("BSSID: ");
        u8g2.print(wifiBSSID[wifiDetailIndex].c_str());

        // Channel
        u8g2.setCursor(0, 42);
        u8g2.print("Channel: ");
        u8g2.print(wifiCh[wifiDetailIndex]);

        // RSSI + signal bars
        u8g2.setCursor(0, 52);
        u8g2.print("RSSI: ");
        u8g2.print(wifiRSSI[wifiDetailIndex]);
        u8g2.print(" dBm");

        int bars = map(abs(wifiRSSI[wifiDetailIndex]), 0, 100, 1, 5);
        u8g2.setCursor(85, 52);
        for(int i = 0; i < bars; i++) u8g2.print("|");
        for(int i = bars; i < 5; i++) u8g2.print(".");

        // Footer hint
        u8g2.setCursor(0, 63);
        u8g2.print("BACK: Back  SEL: Rescan");
        u8g2.sendBuffer();

        if(isButtonPressed(BTN_BACK)) {
            wifiMenuState = 1;     // back to list
        }
        if(isButtonPressed(BTN_SELECT)) {
            wifiMenuState = 0;     // rescan
            wifiScanning = true;
        }
    }
    delay(20);
}