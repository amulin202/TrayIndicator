#pragma once
#include "battery.h"
#include "config.h"
#include <functional>

namespace indicator {
constexpr UINT kPreviewOsd = WM_APP + 20;
constexpr UINT kReadGeneralSettings = WM_APP + 21, kLocalizeGeneralSettings = WM_APP + 22;
constexpr UINT kQueryFnStatus = WM_APP + 24, kCapturedKey = WM_APP + 25, kEnsureCaptureHook = WM_APP + 26;
constexpr UINT kAfterDpiChanged = WM_APP + 30;

bool CaptureKeyInput(DWORD key, DWORD scan, DWORD flags, bool down, bool up);
bool EditSettings(HWND owner, Settings& draft, DLGPROC generalProc, std::function<bool(HWND, const Settings&)> commit);
void LocalizeAuxiliary(UiLanguage language);
std::wstring DescribeBattery(const BatteryDevice& device, UiLanguage language);
std::wstring DeviceName(const BatteryDevice& device, UiLanguage language,
                        const std::map<std::wstring, std::wstring>* aliases = nullptr);
bool SystemDark(bool taskbar = true);
bool IsHighContrast();
void ApplyWindowChromeTheme(HWND hwnd);
// Active icon color tinting with WCAG 4.5:1 taskbar readability (adapted from CapsNumTray).
COLORREF ResolveActiveIconColor(const std::wstring& mode, bool darkTaskbar);
HICON KeyIcon(wchar_t letter, bool on, bool dark, const std::wstring& activeColor = L"Green");
void ShowBatteryPanel(HWND owner, const Settings& settings,
                      std::function<BatterySnapshot()> snapshot,
                      std::function<void(const BatteryDevice&)> select,
                      std::function<void()> refresh,
                      std::function<void(bool)> pause,
                      std::function<void(const std::map<std::wstring, std::wstring>&, const std::vector<std::wstring>&)> updateMeta);
void UpdateBatteryPanel(const Settings& settings, bool paused);
void CloseBatteryPanel();
bool HandleAuxiliaryMessage(MSG& message);
HWND ActiveSettingsWindow();
}
