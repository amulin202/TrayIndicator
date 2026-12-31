#pragma once
#include <windows.h>
#include <array>
#include <map>
#include <string>
#include <vector>

namespace indicator {
enum class UiLanguage { SimplifiedChinese, English };

struct Settings {
    bool second = true;
    bool display = true;
    bool sound = true;
    int soundVolume = 50;
    bool soundAllLocks = false;
    bool custom = false;
    bool volume = true;
    bool control = true;
    bool autoStart = true;
    UiLanguage language = UiLanguage::SimplifiedChinese;
    bool scrollKey = false;
    bool leftControl = true;
    bool numLockOnStartup = true;
    bool batteryAlerts = true;
    std::wstring batteryDeviceId, batteryDeviceName;
    std::wstring location = L"rb";
    int osdMode = 0, osdLayout = 0, osdScale = 100, osdOpacity = 71, osdDuration = 2000, osdTheme = 0;
    int osdKeys = 7, osdPinned = 0, osdX = 100, osdY = 100;
    bool osdDraggable = false, osdCustomPosition = false;
    std::wstring osdMonitor;
    bool independentTray = false;
    bool imeBadge = false;
    int imeBadgeStyle = 0; // 0=Seamless cover replacing native glyph
    bool imeTrayMode = false;
    bool hideDefaultTray = false;
    int trayKeys = 7, pollSeconds = 10;
    std::wstring activeIconColor = L"Green";
    bool win11TrayPromote = true;
    bool hotkeyEnabled = false;
    int hotkeyModifiers = 3, hotkeyKey = 'B';
    int lowBatteryThreshold = 20, batteryRefreshSeconds = 30;
    bool connectionAlerts = false, batteryHistory = true;
    bool includeSystemBattery = false;
    int batteryIconStyle = 0; // 0=Ring+Icon, 1=Ring+Number, 2=Large Number, 3=Battery Bar
    bool batteryAutoLowest = false;
    bool fullChargeAlerts = false;
    bool quietHoursEnabled = false;
    int quietStartHour = 22, quietEndHour = 8;
    bool disableKeys = false, blockFn = false, bossEnabled = false, bossForeground = true, muteOverlay = true;
    bool bossMute = false, bossPauseMedia = false;
    int bossHotkeyModifiers = 3, bossHotkeyKey = 'H';
    std::vector<int> disabledKeys;
    std::vector<std::wstring> bossProcesses, bossTitles;
    std::map<std::wstring, std::wstring> batteryAliases;
    std::vector<std::wstring> hiddenBatteryIds;

    bool operator==(const Settings&) const = default;
};

struct Text {
    std::array<std::wstring, 21> tips;
    std::wstring location, iconStyle, soundTips, screenTips, autoStart, volumeControl;
    std::wstring customPhoto, ctrlTips, scrollKeyEffect, ctrlSide, ok, cancel;
    std::wstring about, option, exit, title, developer, basedOn, references, languageMenu, saveError;
    std::wstring aboutMenu, startupNum, batteryMenu, batteryNone, batteryScanning, batteryEmpty;
    std::wstring batteryUnknown, batteryCharging, batteryOffline, batteryRefresh, batteryAlerts, batteryLowTitle;
};

std::wstring ExecutableDirectory();
std::wstring ExecutablePath();
Settings LoadSettings();
bool SaveSettings(const Settings& settings);
Text LoadText(UiLanguage language);
bool SaveUiLanguage(UiLanguage language);
bool SaveBatteryPreferences(const std::wstring& id, const std::wstring& name, bool alerts,
                            bool autoLowest = false);
bool SaveBatteryDeviceMeta(const std::map<std::wstring, std::wstring>& aliases,
                           const std::vector<std::wstring>& hiddenIds);
bool SkinAvailable();
bool UpdateAutoStart(const Settings& settings);
void MigrateLegacyAutoStart(const Settings& settings);
bool IsQuietHourNow(const Settings& settings);
}
