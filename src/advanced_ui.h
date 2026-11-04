#pragma once
#include "config.h"
#include "battery.h"
namespace indicator {
constexpr UINT kPreviewOsd=WM_APP+20;
constexpr UINT kReadGeneralSettings=WM_APP+21,kLocalizeGeneralSettings=WM_APP+22;
constexpr UINT kQueryFnStatus=WM_APP+24,kCapturedKey=WM_APP+25,kEnsureCaptureHook=WM_APP+26;
bool CaptureKeyInput(DWORD key,DWORD scan,DWORD flags,bool down,bool up);
bool EditSettings(HWND owner,Settings& draft,DLGPROC generalProc,std::function<bool(HWND,const Settings&)> commit);
void LocalizeAuxiliary(UiLanguage language);
std::wstring DescribeBattery(const BatteryDevice& device,UiLanguage language);
std::wstring DeviceName(const BatteryDevice& device,UiLanguage language);
bool SystemDark(bool taskbar=true);
HICON KeyIcon(wchar_t letter,bool on,bool dark);
void ShowBatteryPanel(HWND owner,const Settings& settings,std::function<BatterySnapshot()> snapshot,
    std::function<void(const BatteryDevice&)> select,std::function<void()> refresh,std::function<void(bool)> pause);
void UpdateBatteryPanel(const Settings& settings,bool paused);
void CloseBatteryPanel();
bool HandleAuxiliaryMessage(MSG& message);
}
