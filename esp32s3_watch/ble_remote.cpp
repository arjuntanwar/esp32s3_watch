#include "ble_remote.h"
#include "config.h"
#include "utils.h"
#include "icons.h"
#include "menu.h"
#include "pins.h"

#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>
#include <WiFi.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLESecurity.h>      // ← Core 2.0.9 Bluedroid security
#include <BleCombo.h>

extern U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2;

// ============================================================
// BLE COMBO OBJECT
// ============================================================

BleCombo bleCombo("ESP32 Remote");

// ============================================================
// SYSTEM MODES
// ============================================================

enum SystemMode {
    MODE_MENU,
    MODE_AIR_MOUSE,
    MODE_KEYBOARD
};

SystemMode currentMode = MODE_MENU;

// ============================================================
// BLE CONNECTION TRACKING (with 2 s settle debounce)
// ============================================================

static bool          lastBleState          = false;   // last *settled* state
static bool          pendingBleState       = false;   // last *raw* state
static unsigned long pendingBleStateStart  = 0;
static unsigned long lastBleStatusCheck    = 0;

static const unsigned long BLE_STATUS_POLL_MS  = 1000;  // poll every 1 s
static const unsigned long BLE_STATE_SETTLE_MS = 2000;  // popup after 2 s stable

// 3-state status string
static const char* bleStatusText() {
    if (bleCombo.isConnected()) return "● BLE";
    return "○ BLE";
}

// ============================================================
// BUTTON STATE
// ============================================================

bool lastButtonState[4] = {HIGH, HIGH, HIGH, HIGH};
bool buttonState[4] = {HIGH, HIGH, HIGH, HIGH};
unsigned long lastDebounceTime[4] = {0, 0, 0, 0};
const unsigned long debounceDelay = 50;
unsigned long buttonPressStart[4] = {0, 0, 0, 0};
bool buttonHeld[4] = {false, false, false, false};

// ============================================================
// BLE-LOCAL MENU ITEM
// ============================================================

struct BleMenuItem {
    const char* name;
    void (*action)();
};

// ============================================================
// MENU SYSTEM CLASS
// ============================================================

class MenuSystem {
private:
    U8G2_SSD1306_128X64_NONAME_F_HW_I2C* display;

    const BleMenuItem* currentItems;
    int currentItemCount;
    int currentSelection;
    int menuTop;
    const char* menuTitle;

    void (*onUp)();
    void (*onDown)();
    void (*onSelect)();
    void (*onBack)();

    int offsetY;
    int boxX, boxY, boxW, boxH, cornerRadius;
    bool showStatus;
    const char* statusText;

    void drawRoundedBox(int x, int y, int w, int h, int r) {
        if (w < 2 * r) r = w / 2;
        if (h < 2 * r) r = h / 2;

        display->drawHLine(x + r, y, w - 2 * r);
        display->drawHLine(x + r, y + h - 1, w - 2 * r);
        display->drawVLine(x, y + r, h - 2 * r);
        display->drawVLine(x + w - 1, y + r, h - 2 * r);

        display->drawCircle(x + r, y + r, r, U8G2_DRAW_UPPER_LEFT);
        display->drawCircle(x + w - r - 1, y + r, r, U8G2_DRAW_UPPER_RIGHT);
        display->drawCircle(x + r, y + h - r - 1, r, U8G2_DRAW_LOWER_LEFT);
        display->drawCircle(x + w - r - 1, y + h - r - 1, r, U8G2_DRAW_LOWER_RIGHT);
    }

    void drawFilledRoundedBox(int x, int y, int w, int h, int r) {
        if (w < 2 * r) r = w / 2;
        if (h < 2 * r) r = h / 2;

        display->drawBox(x + r, y, w - 2 * r, h);
        display->drawBox(x, y + r, w, h - 2 * r);

        display->drawDisc(x + r, y + r, r, U8G2_DRAW_ALL);
        display->drawDisc(x + w - r - 1, y + r, r, U8G2_DRAW_ALL);
        display->drawDisc(x + r, y + h - r - 1, r, U8G2_DRAW_ALL);
        display->drawDisc(x + w - r - 1, y + h - r - 1, r, U8G2_DRAW_ALL);
    }

public:
    MenuSystem(U8G2_SSD1306_128X64_NONAME_F_HW_I2C* disp) {
        display = disp;
        currentItems = nullptr;
        currentItemCount = 0;
        currentSelection = 0;
        menuTop = 0;
        menuTitle = "Menu";

        onUp = nullptr;
        onDown = nullptr;
        onSelect = nullptr;
        onBack = nullptr;

        offsetY = 4;
        boxX = 4;
        boxY = 22;
        boxW = 120;
        boxH = 36;
        cornerRadius = 8;
        showStatus = true;
        statusText = "";
    }

    void begin() {}

    void setCallbacks(void (*up)(), void (*down)(), void (*select)(), void (*back)()) {
        onUp = up;
        onDown = down;
        onSelect = select;
        onBack = back;
    }

    void setDisplaySettings(int offset, int x, int y, int w, int h, int radius) {
        offsetY = offset;
        boxX = x;
        boxY = y;
        boxW = w;
        boxH = h;
        cornerRadius = radius;
    }

    void setStatus(const char* text) {
        statusText = text;
        showStatus = true;
    }

    void hideStatus() { showStatus = false; }

    void setMenu(const BleMenuItem* items, int count, const char* title) {
        currentItems = items;
        currentItemCount = count;
        menuTitle = title;
        currentSelection = 0;
        menuTop = 0;
    }

    void setCurrentSelection(int index) {
        if (index >= 0 && index < currentItemCount) currentSelection = index;
    }

    int getCurrentSelection() { return currentSelection; }
    int getItemCount() { return currentItemCount; }

    void resetSelection() { currentSelection = 0; menuTop = 0; }

    void moveUp() {
        if (currentItemCount <= 0) return;
        currentSelection = (currentSelection - 1 + currentItemCount) % currentItemCount;
        updateScrollCentered();
        showMenu();
        if (onUp) onUp();
    }

    void moveDown() {
        if (currentItemCount <= 0) return;
        currentSelection = (currentSelection + 1) % currentItemCount;
        updateScrollCentered();
        showMenu();
        if (onDown) onDown();
    }

    void selectItem() {
        if (currentItemCount <= 0) return;
        if (onSelect) onSelect();
        if (currentItems && currentItems[currentSelection].action) {
            currentItems[currentSelection].action();
        }
    }

    void goBack() {
        if (onBack) onBack();
    }

    void updateScrollCentered() {
        if (currentItemCount <= 0) return;
        const int visibleItems = 4;
        const int centerPos = 1;
        menuTop = currentSelection - centerPos;
        if (menuTop < 0) menuTop = 0;
        else if (menuTop + visibleItems > currentItemCount) {
            menuTop = currentItemCount - visibleItems;
            if (menuTop < 0) menuTop = 0;
        }
    }

    void showMenu() {
        if (currentItemCount <= 0 || !currentItems) return;

        display->clearBuffer();
        display->setDrawColor(1);

        if (showStatus && statusText) {
            display->setFont(u8g2_font_5x8_tr);
            display->setCursor(2, offsetY + 8);
            display->print(statusText);
        }

        display->setFont(u8g2_font_6x13_tr);
        int titleWidth = display->getStrWidth(menuTitle);
        int titleX = (128 - titleWidth) / 2;
        display->setCursor(titleX, offsetY + 14);
        display->print(menuTitle);

        drawRoundedBox(boxX, boxY, boxW, boxH, cornerRadius);

        const int visibleItems = 4;
        if (menuTop < 0) menuTop = 0;
        if (menuTop + visibleItems > currentItemCount) {
            menuTop = currentItemCount - visibleItems;
            if (menuTop < 0) menuTop = 0;
        }

        int startItem = menuTop;
        int endItem = startItem + visibleItems;
        if (endItem > currentItemCount) endItem = currentItemCount;

        int itemHeight = 9;
        int totalItems = endItem - startItem;
        int totalHeight = totalItems * itemHeight;
        int startY = boxY + (boxH - totalHeight) / 2 + 7;

        for (int i = startItem; i < endItem; i++) {
            int posInList = i - startItem;
            int yPos = startY + posInList * itemHeight;
            int textWidth = display->getStrWidth(currentItems[i].name);
            int textX = boxX + (boxW - textWidth) / 2;

            display->setDrawColor(1);

            if (i == currentSelection) {
                int itemBoxX = boxX + 4;
                int itemBoxW = boxW - 8;
                int itemBoxY = yPos - 7;
                int itemBoxH = 9;

                drawFilledRoundedBox(itemBoxX, itemBoxY, itemBoxW, itemBoxH, 4);

                display->setDrawColor(0);
                display->setFont(u8g2_font_6x10_tr);
                display->setCursor(textX, yPos);
                display->print(currentItems[i].name);
                display->setDrawColor(1);
            } else {
                display->setFont(u8g2_font_6x10_tr);
                display->setCursor(textX, yPos);
                display->print(currentItems[i].name);
            }
        }

        display->setDrawColor(1);
        if (menuTop > 0) {
            display->setCursor(boxX + 54, boxY + 4);
            display->print("^");
        }
        if (menuTop + visibleItems < currentItemCount) {
            display->setCursor(boxX + 54, boxY + boxH - 4);
            display->print("v");
        }

        display->sendBuffer();
    }
};

// ============================================================
// MENU SYSTEM INSTANCE
// ============================================================

MenuSystem menuSystem(&u8g2);

// ============================================================
// AIR MOUSE / KEYBOARD STATE
// ============================================================

bool dragMode = false;
int cursorSpeedValues[] = {4, 8, 14, 20};
bool movingUp = false;
bool movingDown = false;
bool movingLeft = false;
bool movingRight = false;
unsigned long lastMoveUpdate = 0;
const unsigned long moveInterval = 15;

unsigned long lastKeyPress = 0;
const unsigned long keyRepeatDelay = 150;
const unsigned long keyRepeatInterval = 50;

int sensitivity = 1;
const char* unlockPassword = "7067";

// ============================================================
// FORWARD DECLARATIONS
// ============================================================

void displayAirMouse();
void displayKeyboardMode();
void displayUnlockMenu();

void actionMenuMouse();
void actionMenuKeyboard();
void actionMenuMedia();
void actionMenuApps();
void actionMenuCamera();
void actionMenuSystem();
void actionMenuUnlock();
void actionMenuSettings();
void actionMenuSensitivity();

void actionBackToMain();
void actionExitModule();

void handleButtons();
void handleSingleButton(int pin, int index);
void handleButtonPress(int index);
void handleLongPress(int index);
void handleAirMousePress(int index);
void handleAirMouseRelease(int index);
void handleKeyboardPress(int index);
void updateAirMouse();
void handleKeyboardNavigation();
void enterAirMouse();
void enterKeyboardMode();
void exitMode();
void runCommand(const char* command);
void showMPUStatus();
void showBluetoothStatus();

// ============================================================
// ACTION FORWARD DECLARATIONS
// ============================================================

// Mouse
void actionMouseAir();
void actionMouseRight();
void actionMouseLeft();
void actionMouseUp();
void actionMouseDown();
void actionMouseLeftClick();
void actionMouseRightClick();
void actionMouseMiddleClick();
void actionScrollUp();
void actionScrollDown();
void actionDragToggle();

// Keyboard
void actionKbMode();
void actionKbCopy();
void actionKbPaste();
void actionKbCut();
void actionKbUndo();
void actionKbRedo();
void actionKbAltTab();
void actionKbWinD();
void actionKbWinE();
void actionKbWinR();
void actionKbScreenshot();
void actionKbTaskMgr();

// Media
void actionMediaPlayPause();
void actionMediaNext();
void actionMediaPrev();
void actionMediaVolUp();
void actionMediaVolDown();
void actionMediaMute();
void actionMediaStop();

// Apps
void actionAppChrome();
void actionAppBrave();
void actionAppVLC();
void actionAppCalc();
void actionAppExplorer();
void actionAppTaskMgr();

// Camera
void actionCamWindows();
void actionCamOBS();
void actionCamScreenshot();
void actionCamVideo();

// System
void actionSysLock();
void actionSysSleep();
void actionSysRestart();
void actionSysShutdown();
void actionSysDesktop();
void actionSysVolUp();
void actionSysVolDown();
void actionSysMute();

// Unlock
void actionUnlockSend();

// Settings
void actionSetSensVerySlow();
void actionSetSensSlow();
void actionSetSensMedium();
void actionSetSensFast();
void actionShowMPU();
void actionShowBT();
void actionRefreshOLED();

// ============================================================
// MENU ITEMS
// ============================================================

BleMenuItem mainMenuItems[] = {
    {"Mouse",          actionMenuMouse},
    {"Keyboard",       actionMenuKeyboard},
    {"Media",          actionMenuMedia},
    {"Applications",   actionMenuApps},
    {"Camera",         actionMenuCamera},
    {"System",         actionMenuSystem},
    {"Unlock Laptop",  actionMenuUnlock},
    {"Settings",       actionMenuSettings}
};
const int mainMenuCount = sizeof(mainMenuItems) / sizeof(mainMenuItems[0]);

BleMenuItem mouseMenuItems[] = {
    {"Air Mouse",     actionMouseAir},
    {"Move Right",    actionMouseRight},
    {"Move Left",     actionMouseLeft},
    {"Move Up",       actionMouseUp},
    {"Move Down",     actionMouseDown},
    {"Left Click",    actionMouseLeftClick},
    {"Right Click",   actionMouseRightClick},
    {"Middle Click",  actionMouseMiddleClick},
    {"Scroll Up",     actionScrollUp},
    {"Scroll Down",   actionScrollDown},
    {"Drag Mode",     actionDragToggle},
    {"< Back",        actionBackToMain}
};
const int mouseMenuCount = sizeof(mouseMenuItems) / sizeof(mouseMenuItems[0]);

BleMenuItem keyboardMenuItems[] = {
    {"Keyboard Mode", actionKbMode},
    {"Copy",          actionKbCopy},
    {"Paste",         actionKbPaste},
    {"Cut",           actionKbCut},
    {"Undo",          actionKbUndo},
    {"Redo",          actionKbRedo},
    {"Alt Tab",       actionKbAltTab},
    {"Win D",         actionKbWinD},
    {"Win E",         actionKbWinE},
    {"Win R",         actionKbWinR},
    {"Screenshot",    actionKbScreenshot},
    {"Task Manager",  actionKbTaskMgr},
    {"< Back",        actionBackToMain}
};
const int keyboardMenuCount = sizeof(keyboardMenuItems) / sizeof(keyboardMenuItems[0]);

BleMenuItem mediaMenuItems[] = {
    {"Play/Pause",     actionMediaPlayPause},
    {"Next Track",     actionMediaNext},
    {"Previous Track", actionMediaPrev},
    {"Volume Up",      actionMediaVolUp},
    {"Volume Down",    actionMediaVolDown},
    {"Mute",           actionMediaMute},
    {"Stop",           actionMediaStop},
    {"< Back",         actionBackToMain}
};
const int mediaMenuCount = sizeof(mediaMenuItems) / sizeof(mediaMenuItems[0]);

BleMenuItem appMenuItems[] = {
    {"Chrome",        actionAppChrome},
    {"Brave",         actionAppBrave},
    {"VLC",           actionAppVLC},
    {"Calculator",    actionAppCalc},
    {"File Explorer", actionAppExplorer},
    {"Task Manager",  actionAppTaskMgr},
    {"< Back",        actionBackToMain}
};
const int appMenuCount = sizeof(appMenuItems) / sizeof(appMenuItems[0]);

BleMenuItem cameraMenuItems[] = {
    {"Windows Camera",   actionCamWindows},
    {"OBS",              actionCamOBS},
    {"Screenshot",       actionCamScreenshot},
    {"Start/Stop Video", actionCamVideo},
    {"< Back",           actionBackToMain}
};
const int cameraMenuCount = sizeof(cameraMenuItems) / sizeof(cameraMenuItems[0]);

BleMenuItem systemMenuItems[] = {
    {"Lock PC",     actionSysLock},
    {"Sleep",       actionSysSleep},
    {"Restart",     actionSysRestart},
    {"Shutdown",    actionSysShutdown},
    {"Desktop",     actionSysDesktop},
    {"Volume Up",   actionSysVolUp},
    {"Volume Down", actionSysVolDown},
    {"Mute",        actionSysMute},
    {"< Back",      actionBackToMain}
};
const int systemMenuCount = sizeof(systemMenuItems) / sizeof(systemMenuItems[0]);

BleMenuItem settingsMenuItems[] = {
    {"Sensitivity",      actionMenuSensitivity},
    {"MPU6050 Status",   actionShowMPU},
    {"Bluetooth Status", actionShowBT},
    {"OLED Refresh",     actionRefreshOLED},
    {"< Back",           actionBackToMain}
};
const int settingsMenuCount = sizeof(settingsMenuItems) / sizeof(settingsMenuItems[0]);

BleMenuItem sensitivityMenuItems[] = {
    {"Very Slow", actionSetSensVerySlow},
    {"Slow",      actionSetSensSlow},
    {"Medium",    actionSetSensMedium},
    {"Fast",      actionSetSensFast},
    {"< Back",    actionBackToMain}
};
const int sensitivityMenuCount = sizeof(sensitivityMenuItems) / sizeof(sensitivityMenuItems[0]);

BleMenuItem unlockMenuItems[] = {
    {"Send Password", actionUnlockSend},
    {"< Back",        actionBackToMain}
};
const int unlockMenuCount = sizeof(unlockMenuItems) / sizeof(unlockMenuItems[0]);

// ============================================================
// NAVIGATION CALLBACKS
// ============================================================

void onMenuUp()     { Serial.println("↑"); }
void onMenuDown()   { Serial.println("↓"); }
void onMenuSelect() { Serial.println("SELECT"); }
void onMenuBack()   { Serial.println("BACK"); actionBackToMain(); }

// ============================================================
// MENU NAVIGATION ACTIONS
// ============================================================

void actionMenuMouse() {
    menuSystem.setMenu(mouseMenuItems, mouseMenuCount, "Mouse");
    menuSystem.showMenu();
}

void actionMenuKeyboard() {
    menuSystem.setMenu(keyboardMenuItems, keyboardMenuCount, "Keyboard");
    menuSystem.showMenu();
}

void actionMenuMedia() {
    menuSystem.setMenu(mediaMenuItems, mediaMenuCount, "Media");
    menuSystem.showMenu();
}

void actionMenuApps() {
    menuSystem.setMenu(appMenuItems, appMenuCount, "Apps");
    menuSystem.showMenu();
}

void actionMenuCamera() {
    menuSystem.setMenu(cameraMenuItems, cameraMenuCount, "Camera");
    menuSystem.showMenu();
}

void actionMenuSystem() {
    menuSystem.setMenu(systemMenuItems, systemMenuCount, "System");
    menuSystem.showMenu();
}

void actionMenuUnlock() {
    menuSystem.setMenu(unlockMenuItems, unlockMenuCount, "Unlock");
    menuSystem.showMenu();
}

void actionMenuSettings() {
    menuSystem.setMenu(settingsMenuItems, settingsMenuCount, "Settings");
    menuSystem.showMenu();
}

void actionMenuSensitivity() {
    menuSystem.setMenu(sensitivityMenuItems, sensitivityMenuCount, "Sensitivity");
    menuSystem.showMenu();
}

void actionBackToMain() {
    menuSystem.setMenu(mainMenuItems, mainMenuCount, "BLE Remote");
    menuSystem.resetSelection();
    menuSystem.showMenu();
}

void actionExitModule() {
    bleRemoteCleanup();
    exitModule();
}

// ============================================================
// MOUSE ACTIONS
// ============================================================

void actionMouseAir() { enterAirMouse(); }

void actionMouseRight() {
    if (bleCombo.isConnected()) bleCombo.move(30, 0);
    menuSystem.showMenu();
}

void actionMouseLeft() {
    if (bleCombo.isConnected()) bleCombo.move(-30, 0);
    menuSystem.showMenu();
}

void actionMouseUp() {
    if (bleCombo.isConnected()) bleCombo.move(0, -30);
    menuSystem.showMenu();
}

void actionMouseDown() {
    if (bleCombo.isConnected()) bleCombo.move(0, 30);
    menuSystem.showMenu();
}

void actionMouseLeftClick() {
    if (bleCombo.isConnected()) bleCombo.click(MOUSE_LEFT);
    menuSystem.showMenu();
}

void actionMouseRightClick() {
    if (bleCombo.isConnected()) bleCombo.click(MOUSE_RIGHT);
    menuSystem.showMenu();
}

void actionMouseMiddleClick() {
    if (bleCombo.isConnected()) bleCombo.click(MOUSE_MIDDLE);
    menuSystem.showMenu();
}

void actionScrollUp() {
    if (bleCombo.isConnected()) bleCombo.move(0, 0, 3);
    menuSystem.showMenu();
}

void actionScrollDown() {
    if (bleCombo.isConnected()) bleCombo.move(0, 0, -3);
    menuSystem.showMenu();
}

void actionDragToggle() {
    dragMode = !dragMode;
    showPopupMessage(dragMode ? "Drag ON" : "Drag OFF", "", "");
    delay(500);
    menuSystem.showMenu();
}

// ============================================================
// KEYBOARD ACTIONS
// ============================================================

void actionKbMode() { enterKeyboardMode(); }

void actionKbCopy() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.write('c');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbPaste() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.write('v');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbCut() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.write('x');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbUndo() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.write('z');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbRedo() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.write('y');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbAltTab() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_ALT);
        bleCombo.press(KEY_TAB);
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbWinD() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write('d');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbWinE() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write('e');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbWinR() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write('r');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbScreenshot() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write(KEY_PRTSC);
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionKbTaskMgr() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.press(KEY_LEFT_SHIFT);
        bleCombo.write(KEY_ESC);
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

// ============================================================
// MEDIA ACTIONS
// ============================================================

void actionMediaPlayPause() { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_PLAY_PAUSE); menuSystem.showMenu(); }
void actionMediaNext()      { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_NEXT_TRACK); menuSystem.showMenu(); }
void actionMediaPrev()      { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_PREVIOUS_TRACK); menuSystem.showMenu(); }
void actionMediaVolUp()     { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_VOLUME_UP); menuSystem.showMenu(); }
void actionMediaVolDown()   { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_VOLUME_DOWN); menuSystem.showMenu(); }
void actionMediaMute()      { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_MUTE); menuSystem.showMenu(); }
void actionMediaStop()      { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_STOP); menuSystem.showMenu(); }

// ============================================================
// APPLICATION ACTIONS
// ============================================================

void actionAppChrome()   { runCommand("chrome");   menuSystem.showMenu(); }
void actionAppBrave()    { runCommand("brave");    menuSystem.showMenu(); }
void actionAppVLC()      { runCommand("vlc");      menuSystem.showMenu(); }
void actionAppCalc()     { runCommand("calc");     menuSystem.showMenu(); }
void actionAppExplorer() { runCommand("explorer"); menuSystem.showMenu(); }

void actionAppTaskMgr() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_CTRL);
        bleCombo.press(KEY_LEFT_SHIFT);
        bleCombo.write(KEY_ESC);
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

// ============================================================
// CAMERA ACTIONS
// ============================================================

void actionCamWindows() { runCommand("microsoft.windows.camera:"); menuSystem.showMenu(); }
void actionCamOBS()     { runCommand("C:\\Program Files\\obs-studio\\bin\\64bit\\obs64.exe"); menuSystem.showMenu(); }

void actionCamScreenshot() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write(KEY_PRTSC);
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionCamVideo() {
    if (bleCombo.isConnected()) bleCombo.write(' ');
    menuSystem.showMenu();
}

// ============================================================
// SYSTEM ACTIONS
// ============================================================

void actionSysLock() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write('l');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionSysSleep()    { runCommand("rundll32.exe powrprof.dll,SetSuspendState 0,1,0"); menuSystem.showMenu(); }
void actionSysRestart()  { runCommand("shutdown /r /t 0"); menuSystem.showMenu(); }
void actionSysShutdown() { runCommand("shutdown /s /t 0"); menuSystem.showMenu(); }

void actionSysDesktop() {
    if (bleCombo.isConnected()) {
        bleCombo.press(KEY_LEFT_GUI);
        bleCombo.write('d');
        bleCombo.releaseAll();
    }
    menuSystem.showMenu();
}

void actionSysVolUp()   { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_VOLUME_UP); menuSystem.showMenu(); }
void actionSysVolDown() { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_VOLUME_DOWN); menuSystem.showMenu(); }
void actionSysMute()    { if (bleCombo.isConnected()) bleCombo.write(KEY_MEDIA_MUTE); menuSystem.showMenu(); }

// ============================================================
// UNLOCK ACTION
// ============================================================

void actionUnlockSend() {
    if (!bleCombo.isConnected()) {
        showPopupMessage("Not Connected!", "", "");
        delay(600);
        menuSystem.showMenu();
        return;
    }
    bleCombo.print(unlockPassword);
    bleCombo.write(KEY_RETURN);
    showPopupMessage("Unlocked!", "Password sent", "");
    delay(700);
    actionBackToMain();
}

// ============================================================
// SETTINGS ACTIONS
// ============================================================

void actionSetSensVerySlow() { sensitivity = 0; showPopupMessage("Sensitivity", "Very Slow", ""); delay(600); actionMenuSettings(); }
void actionSetSensSlow()     { sensitivity = 1; showPopupMessage("Sensitivity", "Slow", "");      delay(600); actionMenuSettings(); }
void actionSetSensMedium()   { sensitivity = 2; showPopupMessage("Sensitivity", "Medium", "");    delay(600); actionMenuSettings(); }
void actionSetSensFast()     { sensitivity = 3; showPopupMessage("Sensitivity", "Fast", "");      delay(600); actionMenuSettings(); }

void actionShowMPU() { showMPUStatus(); }
void actionShowBT()  { showBluetoothStatus(); }

void actionRefreshOLED() {
    showPopupMessage("OLED", "Refreshed", "");
    delay(500);
    menuSystem.showMenu();
}

// ============================================================
// BLE SETUP — bonding enabled via BLESecurity (Core 2.0.9)
// ============================================================

void bleRemoteSetup() {
    Serial.println();
    Serial.println("================================");
    Serial.println("ESP32 BLE REMOTE (BleCombo)");
    Serial.println("================================");

    currentMode = MODE_MENU;

    // ───────────────────────────────────────────────────────
    // 1. Init the BLE stack with the device name
    //    (idempotent if BleCombo calls it again with same name)
    // ───────────────────────────────────────────────────────
    BLEDevice::init("ESP32 Remote");

    // ───────────────────────────────────────────────────────
    // 2. Configure security using BLESecurity (Core 2.0.9)
    //    Enabled BEFORE bleCombo.begin() so the HID service
    //    inherits these settings.
    // ───────────────────────────────────────────────────────
    BLESecurity *pSecurity = new BLESecurity();

    // Secure Connections + MITM + Bonding
    pSecurity->setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);

    // No input / no output — Just Works pairing with bonding
    pSecurity->setCapability(ESP_IO_CAP_NONE);

    // Distribute encryption and identity keys in both directions
    pSecurity->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
    pSecurity->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

    Serial.println("🔐 BLE bonding + MITM + SC enabled (BLESecurity)");

    // ───────────────────────────────────────────────────────
    // 3. Start the combo (registers HID service)
    // ───────────────────────────────────────────────────────
    bleCombo.begin();
    delay(300);

    clearPopup();

    // Reset connection-tracking state
    lastBleState         = bleCombo.isConnected();
    pendingBleState      = lastBleState;
    pendingBleStateStart = millis();
    lastBleStatusCheck   = millis();

    menuSystem.begin();
    menuSystem.setCallbacks(onMenuUp, onMenuDown, onMenuSelect, onMenuBack);
    menuSystem.setDisplaySettings(4, 4, 22, 120, 36, 8);
    menuSystem.setStatus(bleStatusText());
    menuSystem.setMenu(mainMenuItems, mainMenuCount, "BLE Remote");
    menuSystem.showMenu();

    showPopupMessage("BLE Remote", "Pair with", "ESP32 Remote");
    delay(1500);

    menuSystem.showMenu();
}

// ============================================================
// BLE LOOP — poll, debounce, redraw only on settled change
// ============================================================

void bleRemoteLoop() {
    if (drawPopupIfActive()) {
        delay(20);
        return;
    }

    if (millis() - lastBleStatusCheck > BLE_STATUS_POLL_MS) {
        lastBleStatusCheck = millis();

        bool nowConnected = bleCombo.isConnected();

        // Track pending state + when it started
        if (nowConnected != pendingBleState) {
            pendingBleState      = nowConnected;
            pendingBleStateStart = millis();
        }

        // Commit only after SETTLE_MS of stability
        if (pendingBleState != lastBleState &&
            millis() - pendingBleStateStart >= BLE_STATE_SETTLE_MS) {

            lastBleState = pendingBleState;
            Serial.printf("🔵 BLE %s (stable)\n",
                          lastBleState ? "CONNECTED" : "DISCONNECTED");

            // Lost BLE while in a streamed mode → kick back to menu
            if (!lastBleState &&
                (currentMode == MODE_AIR_MOUSE || currentMode == MODE_KEYBOARD)) {
                if (dragMode) {
                    bleCombo.release(MOUSE_LEFT);
                    dragMode = false;
                }
                currentMode = MODE_MENU;
                actionBackToMain();
                showPopupMessage("❌ BLE Lost", "Back to menu", "");
            } else {
                // One-shot popup on the settled state change
                if (currentMode == MODE_MENU) {
                    showPopupMessage(lastBleState ? "✅ BLE Connected"
                                                  : "❌ BLE Disconnected",
                                     lastBleState ? "ESP32 Remote" : "Waiting for host",
                                     "");
                }
                // Force-redraw whichever screen is showing
                if (currentMode == MODE_MENU) {
                    menuSystem.showMenu();
                } else if (currentMode == MODE_AIR_MOUSE) {
                    displayAirMouse();
                } else if (currentMode == MODE_KEYBOARD) {
                    displayKeyboardMode();
                }
            }
        }
    }

    // Keep the in-menu status string fresh
    if (currentMode == MODE_MENU) {
        menuSystem.setStatus(bleStatusText());
    }

    handleButtons();

    switch (currentMode) {
        case MODE_AIR_MOUSE: updateAirMouse(); break;
        case MODE_KEYBOARD:  handleKeyboardNavigation(); break;
        default: break;
    }

    delay(1);
}

// ============================================================
// BUTTON HANDLER
// ============================================================

void handleButtons() {
    handleSingleButton(BTN_SELECT, 0);
    handleSingleButton(BTN_UP, 1);
    handleSingleButton(BTN_DOWN, 2);
    handleSingleButton(BTN_BACK, 3);
}

void handleSingleButton(int pin, int index) {
    bool reading = (digitalRead(pin) == LOW);

    if (reading != lastButtonState[index]) {
        lastDebounceTime[index] = millis();
    }

    if ((millis() - lastDebounceTime[index]) > debounceDelay) {
        if (reading != buttonState[index]) {
            buttonState[index] = reading;

            if (buttonState[index] == LOW) {
                buttonPressStart[index] = millis();
                buttonHeld[index] = true;
                handleButtonPress(index);
            } else {
                unsigned long duration = millis() - buttonPressStart[index];
                buttonHeld[index] = false;

                if (currentMode == MODE_AIR_MOUSE) {
                    handleAirMouseRelease(index);
                }

                if (duration >= 800) {
                    handleLongPress(index);
                }
            }
        }
    }

    lastButtonState[index] = reading;
}

void handleButtonPress(int index) {
    switch (currentMode) {
        case MODE_MENU:
            switch (index) {
                case 0: menuSystem.selectItem(); break;
                case 1: menuSystem.moveUp(); break;
                case 2: menuSystem.moveDown(); break;
                case 3: menuSystem.goBack(); break;
            }
            break;
        case MODE_AIR_MOUSE:
            handleAirMousePress(index);
            break;
        case MODE_KEYBOARD:
            handleKeyboardPress(index);
            break;
    }
}

void handleLongPress(int index) {
    if (index == 3) {
        Serial.println("🔙 Long-press BACK → exiting BLE Remote module");
        if (currentMode == MODE_AIR_MOUSE || currentMode == MODE_KEYBOARD) {
            exitMode();
        }
        bleRemoteCleanup();
        exitModule();
    }
}

// ============================================================
// AIR MOUSE
// ============================================================

void handleAirMousePress(int index) {
    if (index == 3) { exitMode(); return; }

    if (!bleCombo.isConnected()) {
        showPopupMessage("Disconnected!", "", "");
        delay(600);
        displayAirMouse();
        return;
    }

    switch (index) {
        case 1: movingUp = true; break;
        case 2: movingDown = true; break;
        case 0:
            if (dragMode) {
                bleCombo.press(MOUSE_LEFT);
                Serial.println("Mouse: Drag Start");
            } else {
                bleCombo.click(MOUSE_LEFT);
                Serial.println("Mouse: Left Click");
            }
            break;
    }
}

void handleAirMouseRelease(int index) {
    if (index == 1) movingUp = false;
    if (index == 2) movingDown = false;
    if (index == 0 && dragMode) {
        bleCombo.release(MOUSE_LEFT);
        Serial.println("Mouse: Drag Stop");
    }
}

void enterAirMouse() {
    Serial.println("Entering Air Mouse Mode");
    currentMode = MODE_AIR_MOUSE;
    movingUp = false;
    movingDown = false;
    movingLeft = false;
    movingRight = false;
    lastMoveUpdate = millis();

    showPopupMessage("Air Mouse", "UP/DN: Move", "SEL: Click");
    delay(800);
    displayAirMouse();
}

void updateAirMouse() {
    if (currentMode != MODE_AIR_MOUSE) return;
    if (!bleCombo.isConnected()) return;

    if (millis() - lastMoveUpdate < moveInterval) return;
    lastMoveUpdate = millis();

    int moveX = 0, moveY = 0;
    int speed = cursorSpeedValues[sensitivity];

    if (movingRight) moveX += speed;
    if (movingLeft) moveX -= speed;
    if (movingDown) moveY += speed;
    if (movingUp) moveY -= speed;

    if (moveX != 0 || moveY != 0) {
        bleCombo.move(moveX, moveY);
    }
}

// ============================================================
// KEYBOARD MODE
// ============================================================

void handleKeyboardPress(int index) {
    if (index == 3) { exitMode(); return; }

    if (!bleCombo.isConnected()) {
        showPopupMessage("Disconnected!", "", "");
        delay(600);
        displayKeyboardMode();
        return;
    }

    switch (index) {
        case 1:
            bleCombo.write(KEY_UP_ARROW);
            Serial.println("Keyboard: Up");
            break;
        case 2:
            bleCombo.write(KEY_DOWN_ARROW);
            Serial.println("Keyboard: Down");
            break;
        case 0:
            bleCombo.write(KEY_RETURN);
            Serial.println("Keyboard: Enter");
            break;
    }
}

void handleKeyboardNavigation() {
    if (currentMode != MODE_KEYBOARD) return;
    if (!bleCombo.isConnected()) return;

    unsigned long now = millis();
    if (now - lastKeyPress < keyRepeatDelay) return;

    for (int i = 1; i <= 2; i++) {
        if (buttonHeld[i]) {
            handleKeyboardPress(i);
            lastKeyPress = now;
            break;
        }
    }
}

void enterKeyboardMode() {
    Serial.println("Entering Keyboard Mode");
    currentMode = MODE_KEYBOARD;
    lastKeyPress = millis();
    showPopupMessage("Keyboard Mode", "UP/DN: Arrows", "SELECT: Enter");
    delay(800);
    displayKeyboardMode();
}

void exitMode() {
    Serial.println("Exiting Mode");
    if (dragMode && bleCombo.isConnected()) {
        bleCombo.release(MOUSE_LEFT);
        dragMode = false;
    }
    currentMode = MODE_MENU;
    actionBackToMain();
}

// ============================================================
// DISPLAY FUNCTIONS
// ============================================================

void displayAirMouse() {
    u8g2.clearBuffer();
    u8g2.setDrawColor(1);

    bool conn = bleCombo.isConnected();

    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.setCursor(4, 13);
    u8g2.print(conn ? "●" : "○");
    u8g2.print(" AM");
    if (!conn) {
        u8g2.setCursor(46, 13);
        u8g2.print("NO BLE");
    }

    u8g2.setFont(u8g2_font_6x13_tr);
    int w = u8g2.getStrWidth("Air Mouse");
    u8g2.setCursor((128 - w) / 2, 14);
    u8g2.print("Air Mouse");

    u8g2.drawRFrame(4, 22, 120, 36, 8);

    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.setCursor(20, 37);
    u8g2.print("Speed: ");
    u8g2.print(sensitivity == 0 ? "Very Slow" :
               sensitivity == 1 ? "Slow" :
               sensitivity == 2 ? "Medium" : "Fast");

    u8g2.setCursor(20, 51);
    u8g2.print(dragMode ? "DRAG MODE ON" : "DRAG MODE OFF");

    u8g2.sendBuffer();
}

void displayKeyboardMode() {
    u8g2.clearBuffer();
    u8g2.setDrawColor(1);

    bool conn = bleCombo.isConnected();

    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.setCursor(4, 13);
    u8g2.print(conn ? "●" : "○");
    u8g2.print(" KB");
    if (!conn) {
        u8g2.setCursor(46, 13);
        u8g2.print("NO BLE");
    }

    u8g2.setFont(u8g2_font_6x13_tr);
    int w = u8g2.getStrWidth("Keyboard");
    u8g2.setCursor((128 - w) / 2, 14);
    u8g2.print("Keyboard");

    u8g2.drawRFrame(4, 22, 120, 36, 8);

    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.setCursor(20, 37);
    u8g2.print("UP/DN = Arrows");
    u8g2.setCursor(20, 51);
    u8g2.print("SEL=Enter  BACK=Exit");

    u8g2.sendBuffer();
}

void displayUnlockMenu() {
    u8g2.clearBuffer();
    u8g2.setDrawColor(1);

    u8g2.setFont(u8g2_font_5x8_tr);
    u8g2.setCursor(4, 13);
    u8g2.print(bleCombo.isConnected() ? "●" : "○");

    u8g2.setFont(u8g2_font_6x13_tr);
    int w = u8g2.getStrWidth("Unlock");
    u8g2.setCursor((128 - w) / 2, 14);
    u8g2.print("Unlock");

    u8g2.drawRFrame(4, 22, 120, 36, 8);

    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.setCursor(32, 46);
    u8g2.print("Press SELECT");

    u8g2.sendBuffer();
}

// ============================================================
// HELPERS
// ============================================================

void runCommand(const char* command) {
    if (!bleCombo.isConnected()) return;

    bleCombo.press(KEY_LEFT_GUI);
    bleCombo.write('r');
    bleCombo.releaseAll();
    delay(400);
    bleCombo.print(command);
    delay(100);
    bleCombo.write(KEY_RETURN);
}

void showMPUStatus() {
    u8g2.clearBuffer();
    u8g2.setDrawColor(1);
    u8g2.setFont(u8g2_font_6x10_tr);
    CenteredStr(16, "MPU6050 STATUS");
    CenteredStr(32, "Not Available");
    u8g2.setCursor(0, 48);
    u8g2.print("Air Mouse: ");
    u8g2.print(currentMode == MODE_AIR_MOUSE ? "ON" : "OFF");
    CenteredStr(63, "BACK to exit");
    u8g2.sendBuffer();
    delay(1500);
    menuSystem.showMenu();
}

void showBluetoothStatus() {
    u8g2.clearBuffer();
    u8g2.setDrawColor(1);
    u8g2.setFont(u8g2_font_6x10_tr);
    CenteredStr(14, "BLUETOOTH STATUS");
    CenteredStr(30, bleCombo.isConnected() ? "CONNECTED" : "WAITING...");
    CenteredStr(46, "ESP32 Remote");
    CenteredStr(62, "BACK to exit");
    u8g2.sendBuffer();
    delay(1500);
    menuSystem.showMenu();
}

// ============================================================
// CLEANUP
// ============================================================

void bleRemoteCleanup() {
    Serial.println("BLE Remote cleanup...");
    unsigned long startTime = millis();

    if (currentMode == MODE_AIR_MOUSE || currentMode == MODE_KEYBOARD) {
        exitMode();
        delay(50);
    }

    bleCombo.end();

    currentMode = MODE_MENU;
    movingUp = false;
    movingDown = false;
    movingLeft = false;
    movingRight = false;
    dragMode = false;

    // Reset connection tracking so a reconnect triggers a redraw
    lastBleState         = false;
    pendingBleState      = false;
    pendingBleStateStart = 0;
    lastBleStatusCheck   = 0;

    clearPopup();

    for (int i = 0; i < 4; i++) {
        lastButtonState[i] = HIGH;
        buttonState[i] = HIGH;
        buttonHeld[i] = false;
        buttonPressStart[i] = 0;
        lastDebounceTime[i] = 0;
    }

    Serial.printf("BLE Remote cleanup complete (%lu ms)\n", millis() - startTime);
}