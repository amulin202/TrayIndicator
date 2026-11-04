#pragma once
#include <windows.h>
#include <array>
#include <string>
#include <vector>

namespace indicator {
enum class UiLanguage { SimplifiedChinese, English };

struct Settings {
    bool second = true;
    bool display = true;
    bool sound = true;
    bool custom = false;
    bool volume = true;
    bool control = true;
    bool autoStart = true;
    UiLanguage language = UiLanguage::SimplifiedChinese;
    bool scrollKey = false;
    bool leftControl = true;
    bool numLockOnStartup = true;
    bool batteryAlerts = true;
    std::wstring batteryDeviceId,batteryDeviceName;
    std::wstring location=L"rb";
    int osdMode=0,osdLayout=0,osdScale=100,osdOpacity=71,osdDuration=2000,osdTheme=0;
    int osdKeys=7,osdPinned=0,osdX=100,osdY=100;
    bool osdDraggable=false,osdCustomPosition=false;
    std::wstring osdMonitor;
    bool independentTray=false;
    int trayKeys=7,pollSeconds=10;
    bool hotkeyEnabled=false;
    int hotkeyModifiers=3,hotkeyKey='B';
    int lowBatteryThreshold=20,batteryRefreshSeconds=30;
    bool connectionAlerts=false,batteryHistory=true;
    bool disableKeys=false,blockFn=false,bossEnabled=false,bossForeground=true,muteOverlay=true;
    int bossHotkeyModifiers=3,bossHotkeyKey='H';
    std::vector<int> disabledKeys;
    std::vector<std::wstring> bossProcesses,bossTitles;
    bool operator==(const Settings&) const = default;
};

struct Text {
    std::array<std::wstring, 21> tips;
    std::wstring location,iconStyle,soundTips,screenTips,autoStart,volumeControl;
    std::wstring customPhoto,ctrlTips,scrollKeyEffect,ctrlSide,ok,cancel;
    std::wstring about,option,exit,title,developer,basedOn,references,languageMenu,saveError;
    std::wstring aboutMenu,startupNum,batteryMenu,batteryNone,batteryScanning,batteryEmpty;
    std::wstring batteryUnknown,batteryCharging,batteryOffline,batteryRefresh,batteryAlerts,batteryLowTitle;
};

std::wstring ExecutableDirectory();
Settings LoadSettings();
bool SaveSettings(const Settings& settings);
Text LoadText(UiLanguage language);
bool SaveUiLanguage(UiLanguage language);
bool SaveBatteryPreferences(const std::wstring& id,const std::wstring& name,bool alerts);
POINT TipPosition(const std::wstring& location);
bool SkinAvailable();
bool UpdateAutoStart(const Settings& settings);
void MigrateLegacyAutoStart(const Settings& settings);
}
