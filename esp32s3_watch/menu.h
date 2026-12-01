#ifndef MENU_H
#define MENU_H

#include <Arduino.h>
#include "config.h"
#include "ota.h"
#include <WiFi.h>
#include <SPIFFS.h>

// ============================================================
// MODULE STATE
// ============================================================
enum ModuleState {
    MODULE_UNINITIALIZED = 0,
    MODULE_INITIALIZED,
    MODULE_RUNNING,
    MODULE_PAUSED,
    MODULE_STOPPING
};

// ============================================================
// MENU ITEM
// ============================================================
struct MenuItem {
    char name[MAX_ITEM_LENGTH];
    int iconIndex;
    void (*setupFunc)();
    void (*loopFunc)();
    void (*cleanupFunc)();
    void (*pauseFunc)();
    void (*resumeFunc)();
    ModuleState state;
    bool isRunning;
    bool needsCleanup;
    uint32_t entryTime;
    uint32_t exitTime;
};

// ============================================================
// MODULE MANAGER
// ============================================================
class ModuleManager {
private:
    ModuleState _currentState;
    int _activeModuleIndex;
    bool _moduleActive;
    uint32_t _moduleStartTime;
    bool _exiting;
    unsigned long _exitStartTime;

    wifi_mode_t _savedWiFiMode;
    String _savedSSID;
    String _savedPassword;
    bool _savedWiFiState;
    uint8_t _savedWiFiChannel;
    bool _wasBLEActive;
    bool _wasIRActive;

    static const unsigned long EXIT_TIMEOUT = 3000;

    void saveWiFiState();
    void restoreWiFiState();
    void forceCleanup();

public:
    ModuleManager();

    bool enterModule(int index);
    void exitModule();
    void performSystemCleanup();
    void emergencyExit();

    bool isModuleActive();
    bool isExiting();
    int getActiveModuleIndex();
    uint32_t getModuleUptime();
    ModuleState getState();
};

// Global instance
extern ModuleManager moduleManager;

// ============================================================
// MENU FUNCTIONS
// ============================================================
void drawMenu();
void drawScrollingMenu(const char** items, int itemCount, int selected,
                       int maxVisible, const char* title, int iconIndex);

// UI helpers
void drawRoundedBox(int x, int y, int w, int h, int r);
void drawFilledRoundedBox(int x, int y, int w, int h, int r);

// Menu management
void addMenuItem(const char* name, int iconIdx,
                 void (*setup)(), void (*loop)(), void (*cleanup)() = nullptr);
void initMenu();
void enterModule(int index);
void exitModule();
void emergencyExitModule();

// Bruce icon drawing
void drawBruceIcon(int iconIdx, int x, int y);
void drawBruceEReader(int x, int y);   // ✅ NEW

// ============================================================
// GLOBAL MENU STATE
// ============================================================
extern MenuItem menuItems[MAX_MENU_ITEMS];
extern int itemCount;
extern int selectedItem;
extern int currentScreen;

#endif