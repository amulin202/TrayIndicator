#define NOMINMAX
#include "config.h"
#include "battery.h"
#include "com_support.h"
#include "storage.h"
#include "text_util.h"
#include <io.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace indicator {
namespace {
std::wstring Read(const wchar_t* section, const wchar_t* key,
                  const wchar_t* fallback, const std::wstring& file) {
    if (file.empty()) return fallback;
    std::vector<wchar_t> value(512);
    for (;;) {
        const DWORD count = GetPrivateProfileStringW(section, key, fallback, value.data(),
                                                     static_cast<DWORD>(value.size()), file.c_str());
        if (count < value.size() - 1 || value.size() >= 65536)
            return std::wstring(value.data(), count);
        value.resize(value.size() * 2);
    }
}

std::wstring ConfigOverride() {
    std::vector<wchar_t> value(32768);
    const auto n = GetEnvironmentVariableW(L"TRAYINDICATOR_CONFIG_PATH", value.data(),
                                           static_cast<DWORD>(value.size()));
    return n && n < value.size() ? std::wstring(value.data(), n) : L"";
}

bool IsDirectoryWritable(const std::wstring& dir) {
    const auto probe = dir + L"\\.~ti_probe_" + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

std::wstring LocalAppDataConfigPath() {
    const auto directory = BatteryDataDirectory();
    return (directory.empty() ? ExecutableDirectory() : directory) + L"\\config.ini";
}

// Supports portable mode: if config.ini already exists next to the executable
// (and is writable) while LocalAppData config does not exist, keep writing
// back to the portable file instead of silently forking settings.
std::wstring ConfigPath() {
    const auto overridePath = ConfigOverride();
    if (!overridePath.empty()) return overridePath;
    const auto appDataPath = LocalAppDataConfigPath();
    if (GetFileAttributesW(appDataPath.c_str()) != INVALID_FILE_ATTRIBUTES) return appDataPath;
    const auto exeDir = ExecutableDirectory();
    const auto portable = exeDir + L"\\config.ini";
    if (GetFileAttributesW(portable.c_str()) != INVALID_FILE_ATTRIBUTES && IsDirectoryWritable(exeDir))
        return portable;
    return appDataPath;
}

std::wstring SettingsReadPath() {
    const auto path = ConfigPath();
    if (!ConfigOverride().empty() || GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        return path;
    const auto directory = ExecutableDirectory();
    const auto local = directory + L"\\config.ini";
    if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES) return local;
    const auto leaf = FileNamePart(directory);
    if (_wcsicmp(leaf.c_str(), L"x86") == 0 || _wcsicmp(leaf.c_str(), L"x64") == 0) {
        const auto legacy = ParentDirectory(directory) + L"\\config.ini";
        if (GetFileAttributesW(legacy.c_str()) != INVALID_FILE_ATTRIBUTES) return legacy;
    }
    return path;
}

bool StartsWithI(const std::wstring& text, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    return text.size() >= n && _wcsnicmp(text.c_str(), prefix, n) == 0;
}

bool Commit(const std::vector<std::pair<std::wstring, std::wstring>>& values,
            const std::vector<const wchar_t*>& purgePrefixes = {}) {
    const auto path = ConfigPath();
    const auto source = SettingsReadPath();
    std::map<std::wstring, std::vector<std::pair<std::wstring, std::wstring>>> sections;
    std::vector<wchar_t> names(65536);
    GetPrivateProfileSectionNamesW(names.data(), static_cast<DWORD>(names.size()), source.c_str());
    for (const wchar_t* name = names.data(); *name; name += wcslen(name) + 1) {
        std::vector<wchar_t> data(65536);
        GetPrivateProfileSectionW(name, data.data(), static_cast<DWORD>(data.size()), source.c_str());
        auto& section = sections[_wcsicmp(name, L"Setting") == 0 ? L"Setting" : name];
        for (const wchar_t* item = data.data(); *item; item += wcslen(item) + 1) {
            const wchar_t* split = wcschr(item, L'=');
            if (split) section.emplace_back(std::wstring(item, split), split + 1);
        }
    }
    auto& settingSection = sections[L"Setting"];
    if (!purgePrefixes.empty()) {
        settingSection.erase(
            std::remove_if(settingSection.begin(), settingSection.end(), [&](const auto& p) {
                return std::any_of(purgePrefixes.begin(), purgePrefixes.end(),
                                   [&](const wchar_t* prefix) { return StartsWithI(p.first, prefix); });
            }),
            settingSection.end());
    }
    for (const auto& [key, value] : values) {
        settingSection.erase(
            std::remove_if(settingSection.begin(), settingSection.end(),
                           [&](const auto& p) { return _wcsicmp(p.first.c_str(), key.c_str()) == 0; }),
            settingSection.end());
        settingSection.emplace_back(key, value);
    }
    settingSection.erase(
        std::remove_if(settingSection.begin(), settingSection.end(), [](const auto& p) {
            return _wcsicmp(p.first.c_str(), L"Language") == 0 ||
                   _wcsicmp(p.first.c_str(), L"PlaystationFull") == 0;
        }),
        settingSection.end());
    std::wstring text = L"\ufeff";
    for (const auto& [section, items] : sections) {
        text += L"[" + section + L"]\r\n";
        for (const auto& [key, value] : items) {
            if (value.find_first_of(L"\r\n") != std::wstring::npos) return false;
            text += key + L"=" + value + L"\r\n";
        }
    }
    EnsureDirectory(ParentDirectory(path));
    if (!AtomicWriteBytes(path, std::string(reinterpret_cast<const char*>(text.data()),
                                            text.size() * sizeof(wchar_t))))
        return false;
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    return true;
}
}

std::wstring ExecutablePath() {
    std::vector<wchar_t> path(512);
    DWORD count = 0;
    for (;;) {
        count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!count) return {};
        if (count < path.size()) break;
        if (path.size() >= 32768) return {};
        path.resize(path.size() * 2);
    }
    return std::wstring(path.data(), count);
}

std::wstring ExecutableDirectory() {
    const auto result = ExecutablePath();
    if (result.empty()) return L".";
    const auto slash = result.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : result.substr(0, slash);
}

Settings LoadSettings() {
    Settings s;
    const auto file = SettingsReadPath();
    const auto flag = [&](const wchar_t* key, bool fallback) {
        return Read(L"Setting", key, fallback ? L"1" : L"0", file) == L"1";
    };
    const auto number = [&](const wchar_t* key, int value, int minimum, int maximum) {
        const auto raw = Read(L"Setting", key, std::to_wstring(value).c_str(), file);
        wchar_t* end = nullptr;
        const long parsed = wcstol(raw.c_str(), &end, 10);
        return end != raw.c_str() && !*end
            ? static_cast<int>(std::clamp(parsed, static_cast<long>(minimum), static_cast<long>(maximum)))
            : value;
    };
    s.second = flag(L"Second", true);
    s.display = flag(L"Display", true);
    s.sound = flag(L"Sound", true);
    s.soundVolume = number(L"SoundVolume", 50, 5, 100);
    s.soundAllLocks = flag(L"SoundAllLocks", false);
    s.custom = flag(L"Custom", false);
    s.volume = flag(L"Volume", true);
    s.control = flag(L"Control", true);
    s.autoStart = flag(L"AutoStart", true);
    s.leftControl = flag(L"Rlctrl", true);
    s.language = Read(L"Setting", L"UiLanguage", L"zh-CN", file) == L"en-US"
        ? UiLanguage::English : UiLanguage::SimplifiedChinese;
    s.scrollKey = flag(L"Scrollkey", false);
    s.numLockOnStartup = flag(L"NumLockOnStartup", true);
    s.batteryAlerts = flag(L"BatteryAlerts", true);
    s.batteryDeviceId = Read(L"Setting", L"BatteryDeviceId", L"", file);
    s.batteryDeviceName = Read(L"Setting", L"BatteryDeviceName", L"", file);
    s.location = Read(L"Setting", L"Locate", L"rb", file);
    s.osdMode = number(L"OsdMode", 0, 0, 3);
    s.osdLayout = number(L"OsdLayout", 0, 0, 2);
    s.osdScale = number(L"OsdScale", 100, 50, 300);
    s.osdOpacity = number(L"OsdOpacity", 71, 20, 100);
    s.osdDuration = number(L"OsdDuration", 2000, 500, 10000);
    s.osdTheme = number(L"OsdTheme", 0, 0, 2);
    s.osdKeys = number(L"OsdKeys", 7, 0, 7);
    s.osdPinned = number(L"OsdPinned", 0, 0, 7);
    s.osdX = number(L"OsdX", 100, -32768, 32767);
    s.osdY = number(L"OsdY", 100, -32768, 32767);
    s.osdDraggable = flag(L"OsdDraggable", false);
    s.osdCustomPosition = flag(L"OsdCustomPosition", false);
    s.osdMonitor = Read(L"Setting", L"OsdMonitor", L"", file);
    s.independentTray = flag(L"IndependentTray", false);
    s.imeBadge = flag(L"ImeBadge", false);
    s.imeBadgeStyle = number(L"ImeBadgeStyle", 0, 0, 2);
    s.imeTrayMode = flag(L"ImeTrayMode", false);
    s.hideDefaultTray = flag(L"HideDefaultTray", false);
    s.trayKeys = number(L"TrayKeys", 7, 0, 7);
    s.pollSeconds = number(L"PollSeconds", 10, 0, 60);
    s.activeIconColor = Read(L"Setting", L"ActiveIconColor", L"Green", file);
    if (s.activeIconColor.empty()) s.activeIconColor = L"Green";
    s.win11TrayPromote = flag(L"Win11TrayPromote", true);
    s.hotkeyEnabled = flag(L"HotkeyEnabled", false);
    s.hotkeyModifiers = number(L"HotkeyModifiers", 3, 0, 15);
    s.hotkeyKey = number(L"HotkeyKey", 'B', 1, 254);
    s.lowBatteryThreshold = number(L"LowBatteryThreshold", 20, 5, 50);
    s.batteryRefreshSeconds = number(L"BatteryRefreshSeconds", 30, 5, 600);
    s.connectionAlerts = flag(L"ConnectionAlerts", false);
    s.batteryHistory = flag(L"BatteryHistory", true);
    s.includeSystemBattery = flag(L"IncludeSystemBattery", false);
    s.batteryIconStyle = number(L"BatteryIconStyle", 0, 0, 3);
    s.batteryAutoLowest = flag(L"BatteryAutoLowest", false);
    s.fullChargeAlerts = flag(L"FullChargeAlerts", false);
    s.quietHoursEnabled = flag(L"QuietHoursEnabled", false);
    s.quietStartHour = number(L"QuietStartHour", 22, 0, 23);
    s.quietEndHour = number(L"QuietEndHour", 8, 0, 23);
    s.disableKeys = flag(L"DisableKeys", false);
    s.blockFn = flag(L"BlockFn", false);
    s.bossEnabled = flag(L"BossEnabled", false);
    s.bossForeground = flag(L"BossForeground", true);
    s.muteOverlay = flag(L"MuteOverlay", true);
    s.bossMute = flag(L"BossMute", false);
    s.bossPauseMedia = flag(L"BossPauseMedia", false);
    s.bossHotkeyModifiers = number(L"BossHotkeyModifiers", 3, 0, 15);
    s.bossHotkeyKey = number(L"BossHotkeyKey", 'H', 1, 254);

    const auto disabled = Read(L"Setting", L"DisabledKeys", L"", file);
    for (size_t at = 0; at < disabled.size();) {
        wchar_t* end = nullptr;
        const long key = wcstol(disabled.c_str() + at, &end, 10);
        if (end == disabled.c_str() + at) break;
        if (key > VK_XBUTTON2 && key < 255 &&
            std::find(s.disabledKeys.begin(), s.disabledKeys.end(), key) == s.disabledKeys.end()) {
            s.disabledKeys.push_back(static_cast<int>(key));
        }
        at = end - disabled.c_str();
        if (at < disabled.size() && disabled[at++] != L',') break;
    }
    for (int i = 0, count = number(L"BossProcessCount", 0, 0, 100); i < count; ++i) {
        auto value = Read(L"Setting", (L"BossProcess" + std::to_wstring(i)).c_str(), L"", file);
        if (!value.empty()) s.bossProcesses.push_back(std::move(value));
    }
    for (int i = 0, count = number(L"BossTitleCount", 0, 0, 100); i < count; ++i) {
        auto value = Read(L"Setting", (L"BossTitle" + std::to_wstring(i)).c_str(), L"", file);
        if (!value.empty()) s.bossTitles.push_back(std::move(value));
    }
    for (int i = 0, count = number(L"BatteryAliasCount", 0, 0, 64); i < count; ++i) {
        auto id = Read(L"Setting", (L"BatteryAliasId" + std::to_wstring(i)).c_str(), L"", file);
        auto alias = Read(L"Setting", (L"BatteryAliasName" + std::to_wstring(i)).c_str(), L"", file);
        if (!id.empty() && !alias.empty()) s.batteryAliases.emplace(std::move(id), std::move(alias));
    }
    for (int i = 0, count = number(L"HiddenBatteryCount", 0, 0, 64); i < count; ++i) {
        auto id = Read(L"Setting", (L"HiddenBattery" + std::to_wstring(i)).c_str(), L"", file);
        if (!id.empty()) s.hiddenBatteryIds.push_back(std::move(id));
    }
    return s;
}

bool SaveSettings(const Settings& s) {
    const auto stored = LoadSettings();
    if (s == stored) return true;
    if (s.autoStart != stored.autoStart && !UpdateAutoStart(s)) return false;

    std::vector<std::pair<std::wstring, std::wstring>> values{
        {L"Locate", s.location},
        {L"UiLanguage", s.language == UiLanguage::English ? L"en-US" : L"zh-CN"},
        {L"OsdMonitor", s.osdMonitor},
        {L"BatteryDeviceId", s.batteryDeviceId},
        {L"BatteryDeviceName", s.batteryDeviceName},
        {L"ActiveIconColor", s.activeIconColor},
    };
    const std::pair<const wchar_t*, bool> flags[] = {
        {L"Display", s.display}, {L"Sound", s.sound}, {L"SoundAllLocks", s.soundAllLocks},
        {L"Second", s.second}, {L"Volume", s.volume}, {L"Custom", s.custom},
        {L"Control", s.control}, {L"AutoStart", s.autoStart},
        {L"Scrollkey", s.scrollKey}, {L"Rlctrl", s.leftControl},
        {L"NumLockOnStartup", s.numLockOnStartup},
        {L"OsdDraggable", s.osdDraggable}, {L"OsdCustomPosition", s.osdCustomPosition},
        {L"IndependentTray", s.independentTray}, {L"ImeBadge", s.imeBadge},
        {L"ImeTrayMode", s.imeTrayMode}, {L"HideDefaultTray", s.hideDefaultTray},
        {L"Win11TrayPromote", s.win11TrayPromote},
        {L"HotkeyEnabled", s.hotkeyEnabled}, {L"ConnectionAlerts", s.connectionAlerts},
        {L"BatteryHistory", s.batteryHistory}, {L"BatteryAlerts", s.batteryAlerts},
        {L"IncludeSystemBattery", s.includeSystemBattery}, {L"BatteryAutoLowest", s.batteryAutoLowest},
        {L"FullChargeAlerts", s.fullChargeAlerts}, {L"QuietHoursEnabled", s.quietHoursEnabled},
        {L"DisableKeys", s.disableKeys}, {L"BlockFn", s.blockFn},
        {L"BossEnabled", s.bossEnabled}, {L"BossForeground", s.bossForeground},
        {L"MuteOverlay", s.muteOverlay}, {L"BossMute", s.bossMute},
        {L"BossPauseMedia", s.bossPauseMedia},
    };
    for (const auto& flag : flags) values.emplace_back(flag.first, flag.second ? L"1" : L"0");

    const std::pair<const wchar_t*, int> numbers[] = {
        {L"SoundVolume", s.soundVolume},
        {L"OsdMode", s.osdMode}, {L"OsdLayout", s.osdLayout}, {L"OsdScale", s.osdScale},
        {L"OsdOpacity", s.osdOpacity}, {L"OsdDuration", s.osdDuration}, {L"OsdTheme", s.osdTheme},
        {L"OsdKeys", s.osdKeys}, {L"OsdPinned", s.osdPinned}, {L"OsdX", s.osdX}, {L"OsdY", s.osdY},
        {L"TrayKeys", s.trayKeys}, {L"ImeBadgeStyle", s.imeBadgeStyle}, {L"PollSeconds", s.pollSeconds},
        {L"HotkeyModifiers", s.hotkeyModifiers}, {L"HotkeyKey", s.hotkeyKey},
        {L"LowBatteryThreshold", s.lowBatteryThreshold},
        {L"BatteryRefreshSeconds", s.batteryRefreshSeconds},
        {L"BatteryIconStyle", s.batteryIconStyle},
        {L"QuietStartHour", s.quietStartHour}, {L"QuietEndHour", s.quietEndHour},
        {L"BossHotkeyModifiers", s.bossHotkeyModifiers}, {L"BossHotkeyKey", s.bossHotkeyKey},
        {L"BossProcessCount", static_cast<int>(s.bossProcesses.size())},
        {L"BossTitleCount", static_cast<int>(s.bossTitles.size())},
        {L"BatteryAliasCount", static_cast<int>(s.batteryAliases.size())},
        {L"HiddenBatteryCount", static_cast<int>(s.hiddenBatteryIds.size())},
    };
    for (auto value : numbers) values.emplace_back(value.first, std::to_wstring(value.second));

    std::wstring disabled;
    for (auto key : s.disabledKeys) {
        if (!disabled.empty()) disabled += L",";
        disabled += std::to_wstring(key);
    }
    values.emplace_back(L"DisabledKeys", disabled);
    for (size_t i = 0; i < s.bossProcesses.size(); ++i)
        values.emplace_back(L"BossProcess" + std::to_wstring(i), s.bossProcesses[i]);
    for (size_t i = 0; i < s.bossTitles.size(); ++i)
        values.emplace_back(L"BossTitle" + std::to_wstring(i), s.bossTitles[i]);
    size_t aliasIdx = 0;
    for (const auto& [id, alias] : s.batteryAliases) {
        values.emplace_back(L"BatteryAliasId" + std::to_wstring(aliasIdx), id);
        values.emplace_back(L"BatteryAliasName" + std::to_wstring(aliasIdx), alias);
        ++aliasIdx;
    }
    for (size_t i = 0; i < s.hiddenBatteryIds.size(); ++i)
        values.emplace_back(L"HiddenBattery" + std::to_wstring(i), s.hiddenBatteryIds[i]);

    const std::vector<const wchar_t*> purge{
        L"BossProcess", L"BossTitle", L"BatteryAliasId", L"BatteryAliasName", L"HiddenBattery"
    };
    if (Commit(values, purge)) return true;
    if (s.autoStart != stored.autoStart) UpdateAutoStart(stored);
    return false;
}

bool SaveUiLanguage(UiLanguage language) {
    if (LoadSettings().language == language) return true;
    return Commit({{L"UiLanguage", language == UiLanguage::English ? L"en-US" : L"zh-CN"}});
}

bool SaveBatteryPreferences(const std::wstring& id, const std::wstring& name, bool alerts, bool autoLowest) {
    const auto stored = LoadSettings();
    if (stored.batteryDeviceId == id && stored.batteryDeviceName == name &&
        stored.batteryAlerts == alerts && stored.batteryAutoLowest == autoLowest)
        return true;
    return Commit({
        {L"BatteryDeviceId", id},
        {L"BatteryDeviceName", name},
        {L"BatteryAlerts", alerts ? L"1" : L"0"},
        {L"BatteryAutoLowest", autoLowest ? L"1" : L"0"},
    });
}

bool SaveBatteryDeviceMeta(const std::map<std::wstring, std::wstring>& aliases,
                           const std::vector<std::wstring>& hiddenIds) {
    std::vector<std::pair<std::wstring, std::wstring>> values{
        {L"BatteryAliasCount", std::to_wstring(aliases.size())},
        {L"HiddenBatteryCount", std::to_wstring(hiddenIds.size())},
    };
    size_t idx = 0;
    for (const auto& [id, alias] : aliases) {
        values.emplace_back(L"BatteryAliasId" + std::to_wstring(idx), id);
        values.emplace_back(L"BatteryAliasName" + std::to_wstring(idx), alias);
        ++idx;
    }
    for (size_t i = 0; i < hiddenIds.size(); ++i) {
        values.emplace_back(L"HiddenBattery" + std::to_wstring(i), hiddenIds[i]);
    }
    return Commit(values, {L"BatteryAliasId", L"BatteryAliasName", L"HiddenBattery"});
}

bool IsQuietHourNow(const Settings& s) {
    if (!s.quietHoursEnabled) return false;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const int h = st.wHour;
    if (s.quietStartHour == s.quietEndHour) return true;
    if (s.quietStartHour < s.quietEndHour) return h >= s.quietStartHour && h < s.quietEndHour;
    return h >= s.quietStartHour || h < s.quietEndHour;
}

Text LoadText(UiLanguage language) {
    Text t;
    if (language == UiLanguage::English) {
        t.tips = {
            L"Show notifications at the top left.", L"Show notifications at the top center.",
            L"Show notifications at the top right.", L"Show notifications at the middle left.",
            L"Show notifications at the center.", L"Show notifications at the middle right.",
            L"Show notifications at the bottom left.", L"Show notifications at the bottom center.",
            L"Show notifications at the bottom right.", L"Use the alternate set of tray icons.",
            L"Play a soft tone when lock keys change.",
            L"Show lock-key and volume notifications. Ctrl summaries are controlled separately.",
            L"Start this program when you sign in to Windows.",
            L"Scroll up or down over the Windows taskbar to change system volume.",
            L"Load all 16 images from the skin folder next to the program.",
            L"Quickly press and release Ctrl twice to view the lock-key states without changing them.",
            L"Save settings and close.", L"Close without saving settings.",
            L"Use Scroll Lock to control system mute: on = muted, off = unmuted.",
            L"Checked: use left Ctrl. Unchecked: use right Ctrl.",
            L"At program startup only: checked enables Num Lock, unchecked disables it. Manual switching remains available."
        };
        t.location = L"Position";
        t.iconStyle = L"Use alternate tray icons";
        t.soundTips = L"Lock-key sound";
        t.screenTips = L"Show lock-key and volume notifications";
        t.autoStart = L"Auto start";
        t.volumeControl = L"Taskbar wheel adjusts volume";
        t.customPhoto = L"Use skin";
        t.ctrlTips = L"Double-tap Ctrl to view lock-key states";
        t.scrollKeyEffect = L"Scroll Lock controls system mute";
        t.ctrlSide = L"Use left Ctrl (clear for right Ctrl)";
        t.ok = L"OK"; t.cancel = L"Cancel";
        t.about = L"About TrayIndicator"; t.option = L"Settings"; t.exit = L"Exit";
        t.title = L"TrayIndicator";
        t.developer = L"Developer: LmTec";
        t.basedOn = L"Based on: KeyboardIndicator";
        t.references = L"References:\nHaloBattery / Battery-Indicator / Windows-Battery-Indicator — battery icons & styles\nBattery-Indicator-for-Windows / BT-Charge-Indicator — device panel, GATT & smart alerts\nCaplockNumlock — lock-key icons, tones, accent tint & Win11 tray promote\nJXT-Lock-Indicator — on-screen display\nKeySentry — key blocking, boss key & mute status";
        t.saveError = L"Could not save settings or update the startup shortcut. Check file permissions.";
        t.aboutMenu = L"About";
        t.startupNum = L"Enable Num Lock on startup";
        t.batteryMenu = L"Battery"; t.batteryNone = L"Do not show device battery";
        t.languageMenu = L"Language";
        t.batteryScanning = L"Detecting devices..."; t.batteryEmpty = L"No connected wireless devices found";
        t.batteryUnknown = L"Battery unknown"; t.batteryCharging = L"Charging";
        t.batteryOffline = L"Selected device is disconnected"; t.batteryRefresh = L"Refresh device list";
        t.batteryAlerts = L"Smart low-battery alerts"; t.batteryLowTitle = L"Low device battery";
    } else {
        t.tips = {
            L"在屏幕左上方显示提示。", L"在屏幕上方居中显示提示。",
            L"在屏幕右上方显示提示。", L"在屏幕左侧居中显示提示。",
            L"在屏幕中央显示提示。", L"在屏幕右侧居中显示提示。",
            L"在屏幕左下方显示提示。", L"在屏幕下方居中显示提示。",
            L"在屏幕右下方显示提示。", L"切换托盘图标的显示样式。",
            L"锁定键状态切换时播放可调音量的柔和提示音。",
            L"显示锁定键和音量浮层；Ctrl 状态总览由独立选项控制。",
            L"登录 Windows 时自动启动本程序。",
            L"将鼠标放在 Windows 任务栏上，上滚增大系统音量，下滚减小。",
            L"使用程序旁 skin 文件夹中的全部 16 张图片。",
            L"快速按下并松开 Ctrl 两次，查看锁定键状态；不会切换这些按键。",
            L"保存设置并关闭。", L"关闭窗口，不保存本次更改。",
            L"按 Scroll Lock 控制系统静音：指示灯亮时静音，灭时取消静音。",
            L"勾选使用左 Ctrl；取消勾选使用右 Ctrl。",
            L"只在软件启动时设置一次：勾选开启 Num Lock，未勾选则关闭。之后仍可手动切换并显示状态。"
        };
        t.location = L"提示位置";
        t.iconStyle = L"使用第二套托盘图标";
        t.soundTips = L"锁定键提示音";
        t.screenTips = L"显示锁定键和音量提示";
        t.autoStart = L"开机启动";
        t.volumeControl = L"任务栏滚轮调节音量";
        t.customPhoto = L"自定义图片";
        t.ctrlTips = L"双击 Ctrl 查看锁定键状态";
        t.scrollKeyEffect = L"Scroll Lock 切换静音";
        t.ctrlSide = L"使用左 Ctrl（取消勾选则使用右 Ctrl）";
        t.ok = L"确定"; t.cancel = L"取消";
        t.about = L"关于 TrayIndicator"; t.option = L"设置"; t.exit = L"退出";
        t.title = L"TrayIndicator";
        t.developer = L"开发：LmTec";
        t.basedOn = L"基于：KeyboardIndicator";
        t.references = L"参考：\nHaloBattery / Battery-Indicator / Windows-Battery-Indicator（电量图标与样式）\nBattery-Indicator-for-Windows / BT-Charge-Indicator（设备面板、GATT 与提醒）\nCaplockNumlock（锁定键图标、柔和提示音、强调色与 Win11 托盘提升）\nJXT-Lock-Indicator（浮层）\nKeySentry（按键禁用、老板键、静音提示）";
        t.saveError = L"保存设置或更新启动快捷方式失败，请检查文件写入权限。";
        t.aboutMenu = L"关于";
        t.startupNum = L"启动时开启 Num Lock";
        t.batteryMenu = L"电量"; t.batteryNone = L"不显示设备电量";
        t.languageMenu = L"语言";
        t.batteryScanning = L"正在检测设备…"; t.batteryEmpty = L"未发现已连接的无线设备";
        t.batteryUnknown = L"电量未知"; t.batteryCharging = L"充电中";
        t.batteryOffline = L"已选设备未连接"; t.batteryRefresh = L"刷新设备列表";
        t.batteryAlerts = L"智能低电量提醒"; t.batteryLowTitle = L"设备低电量提醒";
    }
    return t;
}

bool SkinAvailable() {
    const auto prefix = ExecutableDirectory() + L"\\skin\\";
    for (int i = 0; i < 16; ++i) {
        if (_waccess((prefix + std::to_wstring(i) + L".bmp").c_str(), 0) < 0) return false;
    }
    return true;
}

namespace {
std::wstring StartupLink(int folder, bool create, const wchar_t* filename = L"TrayIndicator.lnk") {
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, folder | (create ? CSIDL_FLAG_CREATE : 0),
                                nullptr, SHGFP_TYPE_CURRENT, path))) return {};
    return std::wstring(path) + L"\\" + filename;
}

std::wstring StartupLinkTarget(const std::wstring& path) {
    if (path.empty() || _waccess(path.c_str(), 0) < 0) return {};
    ComPointer<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(link.put())))) return {};
    ComPointer<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) ||
        FAILED(file->Load(path.c_str(), STGM_READ))) return {};
    wchar_t target[32768]{};
    if (FAILED(link->GetPath(target, 32768, nullptr, SLGP_RAWPATH))) return {};
    return target;
}

bool IsOwnedExecutableName(const std::wstring& targetPath) {
    if (targetPath.empty()) return false;
    const auto currentExe = ExecutablePath();
    if (!currentExe.empty() && _wcsicmp(targetPath.c_str(), currentExe.c_str()) == 0) return true;
    const auto filename = FileNamePart(targetPath);
    if (filename.size() < 4 || _wcsicmp(filename.c_str() + filename.size() - 4, L".exe") != 0)
        return false;
    return StartsWithI(filename, L"TrayIndicator") || StartsWithI(filename, L"KeyboardIndicator");
}

bool OwnedStartupLink(const std::wstring& path) {
    if (path.empty() || _waccess(path.c_str(), 0) < 0) return false;
    const auto target = StartupLinkTarget(path);
    if (IsOwnedExecutableName(target)) return true;
    // If our own TrayIndicator.lnk is broken/orphaned (empty or missing target), allow reclaiming it.
    if (_wcsicmp(FileNamePart(path).c_str(), L"TrayIndicator.lnk") == 0 &&
        (target.empty() || _waccess(target.c_str(), 0) < 0)) {
        return true;
    }
    return false;
}

bool RemoveStartupLink(const std::wstring& path) {
    if (!OwnedStartupLink(path)) return true;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(path.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    }
    return DeleteFileW(path.c_str()) != FALSE;
}
}

bool UpdateAutoStart(const Settings& s) {
    ComApartment apartment;
    if (!apartment) return false;
    const auto userLink = StartupLink(CSIDL_STARTUP, s.autoStart);
    const auto commonLink = StartupLink(CSIDL_COMMON_STARTUP, false);
    const auto legacyUserLink = StartupLink(CSIDL_STARTUP, false, L"KeyboardIndicator.lnk");
    const auto legacyCommonLink = StartupLink(CSIDL_COMMON_STARTUP, false, L"KeyboardIndicator.lnk");
    if (userLink.empty()) return false;
    if (!s.autoStart) {
        const bool userRemoved = RemoveStartupLink(userLink);
        const bool legacyUserRemoved = RemoveStartupLink(legacyUserLink);
        // Best-effort cleanup of All-Users links so non-admin users are not blocked from saving settings.
        RemoveStartupLink(commonLink);
        RemoveStartupLink(legacyCommonLink);
        return userRemoved && legacyUserRemoved;
    }
    RemoveStartupLink(commonLink);
    if (_waccess(userLink.c_str(), 0) >= 0) {
        if (!OwnedStartupLink(userLink)) return false;
        const DWORD attrs = GetFileAttributesW(userLink.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
            SetFileAttributesW(userLink.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
        }
    }
    ComPointer<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(link.put())))) return false;
    const auto directory = ExecutableDirectory();
    const auto executable = ExecutablePath();
    if (executable.empty()) return false;
    if (FAILED(link->SetPath(executable.c_str())) ||
        FAILED(link->SetWorkingDirectory(directory.c_str()))) return false;
    ComPointer<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) ||
        FAILED(file->Save(userLink.c_str(), TRUE))) return false;
    RemoveStartupLink(legacyUserLink);
    RemoveStartupLink(legacyCommonLink);
    return true;
}

void MigrateLegacyAutoStart(const Settings& s) {
    if (!s.autoStart) return;
    ComApartment apartment;
    if (!apartment) return;
    const auto currentExe = ExecutablePath();
    if (currentExe.empty()) return;
    // Self-heal moved executable path if our startup shortcut still points to an older location.
    const auto userLink = StartupLink(CSIDL_STARTUP, false);
    if (OwnedStartupLink(userLink)) {
        const auto target = StartupLinkTarget(userLink);
        if (!target.empty() && _wcsicmp(target.c_str(), currentExe.c_str()) != 0) {
            UpdateAutoStart(s);
            return;
        }
    }
    const auto oldTarget = ExecutableDirectory() + L"\\KeyboardIndicator.exe";
    for (int folder : {CSIDL_STARTUP, CSIDL_COMMON_STARTUP}) {
        const auto target = StartupLinkTarget(StartupLink(folder, false, L"KeyboardIndicator.lnk"));
        if (!target.empty() && _wcsicmp(target.c_str(), oldTarget.c_str()) == 0) {
            UpdateAutoStart(s);
            return;
        }
    }
}
}
