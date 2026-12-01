#include "about.h"
#include "utils.h"
#include "icons.h"
#include "menu.h"
#include "config.h"
#include <U8g2lib.h>
#include "pins.h"
#include <WiFi.h>
#include <SPIFFS.h>

extern U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2;

// =================================================
// YOUR IDENTITY — BOTH ADMIN & OWNER
// =================================================
#define ADMIN_USERNAME  "Arjun_Tanwar3337"
#define ADMIN_OWNER     "Arjun_Tanwar3337"
#define ADMIN_DEVICE    "ESP32 Multi-Tool"
#define ADMIN_VERSION   "v3.0"

// =================================================
// ABOUT STATE
// =================================================
#define ABOUT_PAGES 2
int aboutPage = 0;

// =================================================
// HELPERS
// =================================================
static void drawAboutHeader(const char* title) {
    u8g2.drawXBMP(2, 1, 10, 10, icon_about);
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.setCursor(16, 10);
    u8g2.print(title);
    u8g2.drawLine(0, 13, 128, 13);
}

static void drawPageIndicator(int page) {
    char pageStr[8];
    sprintf(pageStr, "%d/%d", page + 1, ABOUT_PAGES);
    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.setCursor(0, 63);
    u8g2.print(pageStr);
    u8g2.setCursor(92, 63);
    u8g2.print("SEL:Next");
}

// =================================================
// PAGE 0 — YOUR DETAILS (ADMIN = OWNER = YOU)
// =================================================
static void drawAdminPage() {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);

    drawAboutHeader("My Info");

    int y = 24;
    u8g2.setCursor(2, y);  u8g2.print("Me: ");       u8g2.print(ADMIN_OWNER);     y += 10;
    u8g2.setCursor(2, y);  u8g2.print("Adm: ");      u8g2.print(ADMIN_USERNAME);  y += 10;
    u8g2.setCursor(2, y);  u8g2.print("Device: ");   u8g2.print(ADMIN_DEVICE);    y += 10;
    u8g2.setCursor(2, y);  u8g2.print("Version: ");  u8g2.print(ADMIN_VERSION);   y += 10;

    u8g2.setCursor(2, y);
    u8g2.print("Built: ");
    u8g2.print(__DATE__);

    drawPageIndicator(0);
    u8g2.sendBuffer();
}

// =================================================
// PAGE 1 — STORAGE USAGE
// =================================================
static void drawStoragePage() {
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);

    drawAboutHeader("Storage");

    char buf[32];
    int y = 24;

    // -------- FLASH --------
    uint32_t flashSize = ESP.getFlashChipSize();
    uint32_t flashUsed = ESP.getSketchSize();
    float flashPct = ((float)flashUsed / flashSize) * 100.0f;

    sprintf(buf, "Flash: %d/%d MB",
            flashUsed / (1024 * 1024),
            flashSize / (1024 * 1024));
    u8g2.setCursor(2, y); u8g2.print(buf); y += 9;

    sprintf(buf, "Used: %.1f%%", flashPct);
    u8g2.setCursor(2, y); u8g2.print(buf);
    u8g2.drawFrame(70, y - 7, 56, 7);
    u8g2.drawBox(72, y - 5, (int)(flashPct * 0.52f), 3);
    y += 10;

    // -------- RAM --------
    uint32_t heapTotal = ESP.getHeapSize();
    uint32_t heapFree  = ESP.getFreeHeap();
    uint32_t heapUsed  = heapTotal - heapFree;
    float heapPct = ((float)heapUsed / heapTotal) * 100.0f;

    sprintf(buf, "RAM: %d/%d KB", heapUsed / 1024, heapTotal / 1024);
    u8g2.setCursor(2, y); u8g2.print(buf); y += 9;

    sprintf(buf, "Used: %.1f%%", heapPct);
    u8g2.setCursor(2, y); u8g2.print(buf);
    u8g2.drawFrame(70, y - 7, 56, 7);
    u8g2.drawBox(72, y - 5, (int)(heapPct * 0.52f), 3);
    y += 10;

    // -------- SPIFFS --------
    if (SPIFFS.begin(true)) {
        size_t spiffsTotal = SPIFFS.totalBytes();
        size_t spiffsUsed  = SPIFFS.usedBytes();
        float spiffsPct = ((float)spiffsUsed / spiffsTotal) * 100.0f;

        sprintf(buf, "FS: %d/%d KB", spiffsUsed / 1024, spiffsTotal / 1024);
        u8g2.setCursor(2, y); u8g2.print(buf); y += 9;

        sprintf(buf, "Used: %.1f%%", spiffsPct);
        u8g2.setCursor(2, y); u8g2.print(buf);
        u8g2.drawFrame(70, y - 7, 56, 7);
        u8g2.drawBox(72, y - 5, (int)(spiffsPct * 0.52f), 3);

        SPIFFS.end();
    } else {
        u8g2.setCursor(2, y);
        u8g2.print("FS: unavailable");
    }

    drawPageIndicator(1);
    u8g2.sendBuffer();
}

// =================================================
// SETUP
// =================================================
void aboutSetup() {
    aboutPage = 0;
    clearPopup();

    // Splash
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawXBMP(56, 5, 16, 16, icon_about);
    CenteredStr(25, "About");
    CenteredStr(40, ADMIN_OWNER);
    CenteredStr(55, "SELECT: Next");
    u8g2.sendBuffer();
    delay(1000);

    drawAdminPage();
}

// =================================================
// LOOP
// =================================================
void aboutLoop() {
    if (drawPopupIfActive()) {
        delay(50);
        return;
    }

    if (isButtonPressed(BTN_BACK)) {
        exitModule();
        return;
    }

    if (isButtonPressed(BTN_SELECT)) {
        aboutPage = (aboutPage + 1) % ABOUT_PAGES;
        if (aboutPage == 0) drawAdminPage();
        else                drawStoragePage();
        delay(150);
    }

    delay(20);
}