#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <dbt.h>
#include <hidsdi.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include "advanced_ui.h"
#include "audio.h"
#include "battery.h"
#include "config.h"
#include "dialog_layout.h"
#include "fn_keys.h"
#include "gdiplus_guard.h"
#include "ime_indicator.h"
#include "overlay.h"
#include "privacy.h"
#include "resource.h"
#include "tones.h"
#include "tray_promote.h"
#include "version_info.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "wtsapi32.lib")
#pragma comment(lib, "hid.lib")

namespace indicator {
namespace {
constexpr UINT kTrayMessage = WM_APP;
constexpr UINT kShowTip = WM_APP + 5;
constexpr UINT kHideTip = WM_APP + 6;
constexpr UINT kRefreshLocks = WM_APP + 7;
constexpr UINT kAdjustVolume = WM_APP + 9;
constexpr UINT kSetMute = WM_APP + 10;
constexpr UINT kBatteryUpdated = WM_APP + 11;
constexpr UINT kPhysicalMute = WM_APP + 23;
constexpr UINT kLockChanged = WM_APP + 27;
constexpr UINT kShowCtrlSummary = WM_APP + 28;
constexpr UINT kSyncBlockedNumLock = WM_APP + 29;
constexpr UINT kImeAnchorReady = WM_APP + 31;
constexpr UINT kRefreshImeState = WM_APP + 32;
constexpr UINT kRaiseImeBadge = WM_APP + 33;

constexpr UINT_PTR kTimerHold = 3;
constexpr UINT_PTR kTimerFade = 4;
constexpr UINT_PTR kTimerControl = 8;
constexpr UINT_PTR kTimerPoll = 9;
constexpr UINT_PTR kTimerResync = 10;
constexpr UINT_PTR kTimerRefreshLocks = 11;
constexpr UINT_PTR kTimerPhysicalMute = 12;
constexpr UINT_PTR kTimerPrivacyPoll = 13;
constexpr UINT_PTR kTimerDeviceDebounce = 14;
constexpr UINT_PTR kTimerBatteryFollowUp = 15;
constexpr UINT_PTR kTimerTrayPromote = 16;
constexpr UINT_PTR kTimerNotifyQueue = 17;
constexpr UINT_PTR kTimerImePoll = 18;
constexpr UINT_PTR kTimerImeKeyDelay = 19;
constexpr UINT_PTR kTimerBadgePulse = 20;
constexpr UINT_PTR kTimerEnforceLangBar = 21;

constexpr ULONG_PTR kScrollSyncTag = 0x4b494d55;
constexpr ULONG_PTR kStartupNumTag = 0x4b494e55;
constexpr ULONG_PTR kNumLockFirmTag = 0x4b494e46;
constexpr ULONGLONG kLockHoldTimeoutMs = 3000;
constexpr wchar_t kMutex[] = L"Local\\{32177921-9F67-42e7-BE1F-73F104777885}--TrayIndicator";
constexpr GUID kGuidBthPort = {0x0850302a, 0xb344, 0x4fda, {0x9b, 0xe9, 0x90, 0x57, 0x6b, 0x8d, 0x46, 0xf0}};
constexpr const wchar_t* kLocations[] = {L"lt", L"mt", L"rt", L"ml", L"", L"mr", L"lb", L"mb", L"rb"};
constexpr int kTipControls[] = {
    1003, 1004, 1005, 1006, 1007, 1008, 1009, 1010, 1011,
    1025, 1022, 1024, 1023, 1026, 1021, 1020, 1032, 1033, 1034
};
constexpr size_t kTipTextIndices[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8,
    9, 10, 11, 12, 13, 14, 15, 18, 19, 20
};
constexpr int kImageWidth = 121, kImageHeight = 122;

struct TrayNotice {
    std::wstring title;
    std::wstring body;
    DWORD flags = NIIF_INFO;
};

HINSTANCE instance = nullptr;
HWND window = nullptr;
HWND optionsDialog = nullptr, aboutDialog = nullptr;
std::array<HWND, 19> tooltipWindows{};
HHOOK keyboardHook = nullptr, mouseHook = nullptr;
HANDLE mutexHandle = nullptr;
HDEVNOTIFY hidNotify = nullptr, bthNotify = nullptr;
NOTIFYICONDATAW tray{};
Settings settings;
std::optional<Settings> previewSettings;
bool tipTransient = true, batteryPaused = false, hotkeyRegistered = false, bossHotkeyRegistered = false, dragging = false;
WindowPrivacy privacy;
FnKeyBlocker fnBlocker;
std::array<bool, 256> blockedKeys{};
std::array<ULONGLONG, 256> pressedAt{};
std::optional<bool> muteStatus;
int muteVolume = -1;
POINT dragOrigin{}, dragWindow{};
std::array<NOTIFYICONDATAW, 3> keyTrays{};
ConnectionPolicy connectionPolicy;
FullChargeTracker fullChargeTracker;
SmartAlertPolicy smartAlertPolicy;
Text text;
UINT taskbarCreated = 0, showSettingsMessage = 0;
std::array<HBITMAP, 16> skin{};
std::array<HBITMAP, 162> bitmaps{};
HDC frameDC = nullptr;
HBITMAP frameBitmap = nullptr;
HGDIOBJ previousFrameBitmap = nullptr;
bool frameReady = false;
unsigned locks = 0;
int changedKey = 0;
bool smartTip = false, volumeTip = false;
enum class FadePhase { Hidden, In, Hold, Out };
FadePhase fadePhase = FadePhase::Hidden;
int opacity = 0, wheelRemainder = 0;
std::array<bool, 256> pressed{};
bool controlHeld = false, controlChord = false, controlTapPending = false;
DWORD lastControlRelease = 0;
BatteryMonitor batteryMonitor;
LowBatteryPolicy batteryPolicy;
std::unique_ptr<BatteryIconRenderer> batteryRenderer;
NOTIFYICONDATAW batteryTray{};
HICON batteryIcon = nullptr;
bool batteryTrayVisible = false;
HMENU batteryMenu = nullptr;
std::map<UINT, BatteryDevice> batteryCommands;
std::wstring batteryFingerprint;
std::set<std::wstring> promoteBaseline;
int promoteAttempts = 0;
std::deque<TrayNotice> noticeQueue;
bool noticeActive = false;
NativeInputIndicatorController nativeInputCtrl;
NativeImeBadge nativeImeBadge;
HWINEVENTHOOK fgEventHook = nullptr;
HWINEVENTHOOK badgeEventHook = nullptr;
HWINEVENTHOOK badgeMenuHook = nullptr;
HWND lastExternalForeground = nullptr;
int badgePulseRemaining = 0;
int imeRefreshPulses = 0;
HICON dynamicMainTrayIcon = nullptr;
ImeSnapshot lastImeSnapshot{};
bool lastImeDark = false;
std::wstring lastImeColor;
bool mainTrayAdded = false;

INT_PTR CALLBACK OptionProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK AboutProc(HWND, UINT, WPARAM, LPARAM);
INT_PTR CALLBACK MainProc(HWND, UINT, WPARAM, LPARAM);
void CALLBACK FadeTimer(HWND, UINT, UINT_PTR, DWORD);
void PopulateBatteryMenu();
void RefreshBatteryTray(bool force = false);
void UpdateIndependentTrays();
void RefreshPersistentTip();
void OpenBatteryPanel();
void OpenSettings(HWND owner);
void ResetControlTap();
void RestoreExternalForeground();
LRESULT CALLBACK KeyboardProc(int, WPARAM, LPARAM);

const Settings& TipSettings() { return previewSettings ? *previewSettings : settings; }
int MaximumOpacity() { return TipSettings().osdOpacity * 255 / 100; }
BatteryOptions BatteryConfiguration() {
    return {settings.batteryRefreshSeconds, settings.batteryHistory, batteryPaused, settings.includeSystemBattery};
}

HWND SafeMessageOwner(HWND preferred = nullptr) {
    if (preferred && preferred != window && IsWindow(preferred) && IsWindowVisible(preferred)) return preferred;
    if (HWND dlg = ActiveSettingsWindow()) return dlg;
    return nullptr;
}

int ShowMessage(HWND preferred, const std::wstring& body, UINT flags = MB_OK | MB_ICONINFORMATION) {
    return MessageBoxW(SafeMessageOwner(preferred), body.c_str(), text.title.c_str(),
                       flags | MB_SETFOREGROUND);
}

unsigned ReadLocks() {
    return ((GetKeyState(VK_NUMLOCK) & 1) ? 4u : 0u) |
           ((GetKeyState(VK_CAPITAL) & 1) ? 2u : 0u) |
           ((GetKeyState(VK_SCROLL) & 1) ? 1u : 0u);
}

HBITMAP Bitmap(int id) {
    if (id < 0 || id >= static_cast<int>(bitmaps.size())) return nullptr;
    if (bitmaps[id]) return bitmaps[id];
    const auto resource = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return nullptr;
    const auto loaded = LoadResource(instance, resource);
    const DWORD size = SizeofResource(instance, resource);
    if (!loaded || !size) return nullptr;
    const auto mem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!mem) return nullptr;
    if (void* dst = GlobalLock(mem)) {
        CopyMemory(dst, LockResource(loaded), size);
        GlobalUnlock(mem);
    } else {
        GlobalFree(mem);
        return nullptr;
    }
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream)) || !stream) {
        GlobalFree(mem);
        return nullptr;
    }
    Gdiplus::Bitmap png(stream);
    stream->Release();
    if (png.GetLastStatus() == Gdiplus::Ok) {
        HBITMAP hbmp = nullptr;
        if (png.GetHBITMAP(Gdiplus::Color(255, 240, 240, 240), &hbmp) == Gdiplus::Ok) bitmaps[id] = hbmp;
    }
    return bitmaps[id];
}

void LoadSkin() {
    for (auto& bitmap : skin) {
        if (bitmap) DeleteObject(bitmap);
        bitmap = nullptr;
    }
    if (!settings.custom) return;
    if (!SkinAvailable()) { settings.custom = false; return; }
    const auto prefix = ExecutableDirectory() + L"\\skin\\";
    for (int i = 0; i < 16; ++i) {
        const auto path = prefix + std::to_wstring(i) + L".bmp";
        skin[i] = static_cast<HBITMAP>(LoadImageW(nullptr, path.c_str(), IMAGE_BITMAP, 0, 0,
                                                  LR_LOADFROMFILE | LR_CREATEDIBSECTION));
        if (!skin[i]) {
            for (auto& item : skin) { if (item) DeleteObject(item); item = nullptr; }
            settings.custom = false;
            return;
        }
    }
}

bool CreateFrame() {
    const HDC screen = GetDC(window);
    if (!screen) return false;
    frameDC = CreateCompatibleDC(screen);
    frameBitmap = CreateCompatibleBitmap(screen, kImageWidth, kImageHeight);
    ReleaseDC(window, screen);
    if (!frameDC || !frameBitmap) return false;
    previousFrameBitmap = SelectObject(frameDC, frameBitmap);
    return previousFrameBitmap && previousFrameBitmap != HGDI_ERROR;
}

void ReleaseGraphics() {
    if (frameDC && previousFrameBitmap && previousFrameBitmap != HGDI_ERROR)
        SelectObject(frameDC, previousFrameBitmap);
    if (frameBitmap) DeleteObject(frameBitmap);
    if (frameDC) DeleteDC(frameDC);
    frameBitmap = nullptr;
    frameDC = nullptr;
    previousFrameBitmap = nullptr;
    frameReady = false;
    for (auto& bitmap : bitmaps) { if (bitmap) DeleteObject(bitmap); bitmap = nullptr; }
    for (auto& bitmap : skin) { if (bitmap) DeleteObject(bitmap); bitmap = nullptr; }
}

bool DrawBitmap(HBITMAP bitmap) {
    if (!bitmap || !frameDC) return false;
    HDC source = CreateCompatibleDC(frameDC);
    if (!source) return false;
    const auto previous = SelectObject(source, bitmap);
    bool drawn = false;
    if (previous && previous != HGDI_ERROR) {
        drawn = StretchBlt(frameDC, 0, 0, kImageWidth, kImageHeight, source, 0, 0,
                           kImageWidth, kImageHeight, SRCCOPY) != FALSE;
        SelectObject(source, previous);
    }
    DeleteDC(source);
    return drawn;
}

void PaintTip(HWND dialog, HDC dc) {
    if (volumeTip) {
        PaintMuteOverlay(dialog, dc, TipSettings(), muteStatus.value_or(false), muteVolume);
        return;
    }
    PaintOverlay(dialog, dc, TipSettings(), locks, tipTransient, frameDC, frameReady, volumeTip);
}

void RenderCurrentOverlay() {
    RenderLayeredOverlay(window, TipSettings(), locks, tipTransient, frameDC, frameReady,
                         volumeTip, muteStatus.value_or(false), muteVolume, static_cast<BYTE>(opacity));
}

bool DrawLockTip() {
    muteStatus.reset();
    if (TipSettings().osdMode || TipSettings().osdPinned) smartTip = true;
    HBITMAP bitmap = nullptr;
    if (smartTip) {
        bitmap = settings.custom ? skin[8 + (locks & 7)] : Bitmap(150 + (locks & 7));
    } else {
        int image = std::clamp(changedKey, 0, 5);
        if (image < 2 && settings.scrollKey) image += 6;
        bitmap = settings.custom ? skin[image] : Bitmap(140 + image);
    }
    const bool drawn = DrawBitmap(bitmap);
    smartTip = false;
    return drawn;
}

bool DrawVolumeTip() {
    bool muted = false;
    int percent = -1;
    if (!ReadAudioState(muted, percent)) return false;
    muteVolume = percent;
    muteStatus = muted;
    return true;
}

void HideTip() {
    KillTimer(window, kTimerHold);
    KillTimer(window, kTimerFade);
    fadePhase = FadePhase::Hidden;
    opacity = 0;
    ShowWindow(window, SW_HIDE);
    previewSettings.reset();
}

void CALLBACK HoldTimer(HWND, UINT, UINT_PTR, DWORD) {
    KillTimer(window, kTimerHold);
    previewSettings.reset();
    tipTransient = false;
    if (settings.display && OverlayMask(settings, locks, false)) {
        RefreshPersistentTip();
        return;
    }
    fadePhase = FadePhase::Out;
    SetTimer(window, kTimerFade, 15, FadeTimer);
}

void CALLBACK FadeTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (fadePhase == FadePhase::In) {
        opacity = std::min(MaximumOpacity(), opacity + 9);
        RenderCurrentOverlay();
        if (opacity == MaximumOpacity()) {
            KillTimer(window, kTimerFade);
            fadePhase = FadePhase::Hold;
        }
    } else if (fadePhase == FadePhase::Out) {
        opacity = std::max(0, opacity - 9);
        if (!opacity) HideTip();
        else RenderCurrentOverlay();
    }
}

void ShowTip() {
    tipTransient = true;
    if (TipSettings().osdMode == 3 || (!volumeTip && !OverlayMask(TipSettings(), locks, true))) { HideTip(); return; }
    if (!(volumeTip ? DrawVolumeTip() : DrawLockTip())) return;
    frameReady = true;
    KillTimer(window, kTimerHold);
    KillTimer(window, kTimerFade);
    if (!IsWindowVisible(window) || fadePhase == FadePhase::Hidden) opacity = 0;
    opacity = std::min(opacity, MaximumOpacity());
    PositionOverlay(window, TipSettings(), locks, tipTransient, volumeTip);
    RenderCurrentOverlay();
    ShowWindow(window, SW_SHOWNOACTIVATE);
    if (GetForegroundWindow() == window) RestoreExternalForeground();
    fadePhase = opacity < MaximumOpacity() ? FadePhase::In : FadePhase::Hold;
    if (fadePhase == FadePhase::In) SetTimer(window, kTimerFade, 15, FadeTimer);
    SetTimer(window, kTimerHold, TipSettings().osdDuration, HoldTimer);
}

void RefreshPersistentTip() {
    if (previewSettings) return;
    if (!settings.display || !OverlayMask(settings, locks, false)) {
        if (!tipTransient) HideTip();
        return;
    }
    KillTimer(window, kTimerHold);
    KillTimer(window, kTimerFade);
    tipTransient = false;
    smartTip = true;
    volumeTip = false;
    DrawLockTip();
    frameReady = true;
    opacity = MaximumOpacity();
    fadePhase = FadePhase::Hold;
    PositionOverlay(window, settings, locks, false);
    RenderCurrentOverlay();
    ShowWindow(window, SW_SHOWNOACTIVATE);
}

void StartTrayPromotion() {
    if (!settings.win11TrayPromote || !TrayIconPromoter::IsWindows11()) return;
    promoteAttempts = 0;
    SetTimer(window, kTimerTrayPromote, 500, nullptr);
}

void RemoveIndependentTrays() {
    for (auto& item : keyTrays) {
        if (item.hIcon) {
            Shell_NotifyIconW(NIM_DELETE, &item);
            DestroyIcon(item.hIcon);
            item = {};
        }
    }
}

void UpdateIndependentTrays() {
    if (!settings.independentTray) { RemoveIndependentTrays(); return; }
    const unsigned bits[] = {2, 4, 1};
    const wchar_t letters[] = {L'C', L'N', L'S'};
    const wchar_t* names[] = {L"Caps Lock", L"Num Lock", L"Scroll Lock"};
    const bool dark = SystemDark(true);
    bool addedAny = false;
    for (int i = 0; i < 3; ++i) {
        auto& item = keyTrays[i];
        if (!(settings.trayKeys & bits[i])) {
            if (item.hIcon) {
                Shell_NotifyIconW(NIM_DELETE, &item);
                DestroyIcon(item.hIcon);
                item = {};
            }
            continue;
        }
        auto icon = KeyIcon(letters[i], (locks & bits[i]) != 0, dark, settings.activeIconColor);
        if (!icon) continue;
        auto old = item.hIcon;
        item.cbSize = sizeof(item);
        item.hWnd = window;
        item.uID = 3 + i;
        item.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        item.uCallbackMessage = kTrayMessage;
        item.hIcon = icon;
        const auto tip = std::wstring(names[i]) + L": " +
            (settings.language == UiLanguage::English ? ((locks & bits[i]) ? L"ON" : L"OFF")
                                                      : ((locks & bits[i]) ? L"开" : L"关"));
        lstrcpynW(item.szTip, tip.c_str(), 128);
        if (!old) {
            if (Shell_NotifyIconW(NIM_ADD, &item)) addedAny = true;
            else Shell_NotifyIconW(NIM_MODIFY, &item);
        } else if (!Shell_NotifyIconW(NIM_MODIFY, &item)) {
            if (Shell_NotifyIconW(NIM_ADD, &item)) addedAny = true;
        }
        if (old) DestroyIcon(old);
    }
    if (addedAny) StartTrayPromotion();
}

NOTIFYICONDATAW NotificationBase() {
    if (settings.independentTray) {
        for (const auto& item : keyTrays) if (item.hIcon) return item;
    }
    if (mainTrayAdded) return tray;
    if (batteryTrayVisible) return batteryTray;
    return {};
}

void DispatchNextNotice() {
    if (noticeQueue.empty()) {
        noticeActive = false;
        KillTimer(window, kTimerNotifyQueue);
        return;
    }
    auto item = std::move(noticeQueue.front());
    noticeQueue.pop_front();
    auto notice = NotificationBase();
    if (notice.cbSize) {
        notice.uFlags = NIF_INFO;
        notice.dwInfoFlags = item.flags | NIIF_RESPECT_QUIET_TIME;
        lstrcpynW(notice.szInfoTitle, item.title.c_str(), 64);
        lstrcpynW(notice.szInfo, item.body.c_str(), 256);
        Shell_NotifyIconW(NIM_MODIFY, &notice);
    }
    noticeActive = true;
    SetTimer(window, kTimerNotifyQueue, 3500, nullptr);
}

void EnqueueNotice(const std::wstring& title, const std::wstring& body, DWORD flags, bool respectQuiet = true) {
    if (respectQuiet && IsQuietHourNow(settings)) return;
    if (noticeQueue.size() >= 8) noticeQueue.pop_front();
    noticeQueue.push_back({title, body, flags});
    if (!noticeActive) DispatchNextNotice();
}

std::wstring MainTrayTooltip() {
    const bool en = settings.language == UiLanguage::English;
    const auto st = [&](unsigned bit) { return en ? ((locks & bit) ? L"ON" : L"OFF") : ((locks & bit) ? L"开" : L"关"); };
    return text.title + L" — Caps: " + st(2) + L" | Num: " + st(4) + L" | Scroll: " + st(1);
}

void DestroyDynamicMainIcon() {
    if (dynamicMainTrayIcon) {
        DestroyIcon(dynamicMainTrayIcon);
        dynamicMainTrayIcon = nullptr;
    }
}

bool IsExternalUserWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return false;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, _countof(cls))) return false;
    if (_wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0 ||
        _wcsicmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
        _wcsicmp(cls, L"Progman") == 0 ||
        _wcsicmp(cls, L"WorkerW") == 0) {
        return false;
    }
    return true;
}

void RecordForegroundIfExternal(HWND hwnd) {
    if (IsExternalUserWindow(hwnd)) lastExternalForeground = hwnd;
}

void RestoreExternalForeground() {
    if (lastExternalForeground && IsExternalUserWindow(lastExternalForeground) &&
        !IsIconic(lastExternalForeground)) {
        if (SetForegroundWindow(lastExternalForeground)) return;
    }
    // Fallback: pick the top-most visible non-minimized external user window in Z-order.
    for (HWND h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (IsExternalUserWindow(h) && !IsIconic(h)) {
            lastExternalForeground = h;
            SetForegroundWindow(h);
            return;
        }
    }
}

void CALLBACK ForegroundWinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND) {
        RecordForegroundIfExternal(hwnd);
        if (settings.imeTrayMode && !settings.independentTray) {
            PostMessageW(window, kRefreshImeState, 0, 0);
        }
    }
    if (settings.imeBadge && (locks & 2u)) {
        nativeImeBadge.RaiseTopmostImmediate();
    }
}

void CALLBACK BadgeWinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (settings.imeBadge && (locks & 2u)) {
        nativeImeBadge.RaiseTopmostImmediate();
    }
}

void UpdateBadgeEventHooks(bool active) {
    if (!fgEventHook) {
        fgEventHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, ForegroundWinEventProc,
            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    if (!active) {
        if (badgeEventHook) { UnhookWinEvent(badgeEventHook); badgeEventHook = nullptr; }
        if (badgeMenuHook) { UnhookWinEvent(badgeMenuHook); badgeMenuHook = nullptr; }
        return;
    }
    if (!badgeEventHook) {
        badgeEventHook = SetWinEventHook(
            EVENT_SYSTEM_MENUPOPUPSTART, EVENT_SYSTEM_CAPTUREEND, nullptr, BadgeWinEventProc,
            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    if (!badgeMenuHook) {
        DWORD explorerPid = 0;
        if (HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr)) {
            GetWindowThreadProcessId(tb, &explorerPid);
        }
        if (explorerPid) {
            badgeMenuHook = SetWinEventHook(
                EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr, BadgeWinEventProc,
                explorerPid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        }
    }
}

void ConfigureImeFeatures() {
    const bool hideNative = settings.imeTrayMode && !settings.independentTray;
    const bool useBadge = settings.imeBadge && !hideNative;
    nativeInputCtrl.SetHiddenAsync(hideNative);
    if (hideNative) SetTimer(window, kTimerEnforceLangBar, 900, nullptr);
    else KillTimer(window, kTimerEnforceLangBar);
    nativeImeBadge.Configure(useBadge, settings.imeBadgeStyle, settings.activeIconColor);
    nativeImeBadge.SetCapsState((locks & 2u) != 0);
    UpdateBadgeEventHooks(useBadge);
    KillTimer(window, kTimerImePoll);
    if (settings.imeTrayMode) {
        SetTimer(window, kTimerImePoll, 100, nullptr);
    } else if (useBadge) {
        SetTimer(window, kTimerImePoll, 120, nullptr);
    }
}

HICON RefreshTrayImage(bool forceImeRender = false) {
    HICON iconToDestroy = nullptr;
    if (settings.imeTrayMode && !settings.independentTray) {
        const bool dark = SystemDark(true);
        const auto snap = QueryForegroundImeState((locks & 2u) != 0, &lastImeSnapshot, settings.language);
        if (forceImeRender || !dynamicMainTrayIcon || snap != lastImeSnapshot ||
            dark != lastImeDark || settings.activeIconColor != lastImeColor) {
            if (HICON nextIcon = RenderImeTrayIcon(snap, dark, settings.activeIconColor)) {
                iconToDestroy = dynamicMainTrayIcon;
                dynamicMainTrayIcon = nextIcon;
                lastImeSnapshot = snap;
                lastImeDark = dark;
                lastImeColor = settings.activeIconColor;
            }
        }
        tray.hIcon = dynamicMainTrayIcon;
        const auto tip = FormatImeTrayTooltip(lastImeSnapshot, locks, settings.language);
        lstrcpynW(tray.szTip, tip.c_str(), 128);
        return iconToDestroy;
    }
    iconToDestroy = dynamicMainTrayIcon;
    dynamicMainTrayIcon = nullptr;
    tray.hIcon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW((settings.second ? 120 : 111) + (locks & 7)),
        IMAGE_ICON, 0, 0, LR_SHARED | LR_DEFAULTSIZE));
    const auto tip = MainTrayTooltip();
    lstrcpynW(tray.szTip, tip.c_str(), 128);
    return iconToDestroy;
}

void AddTrayIcon(bool forceImeRender = false) {
    nativeImeBadge.SetCapsState((locks & 2u) != 0);
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = kTrayMessage;
    if (settings.independentTray) {
        if (mainTrayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
        mainTrayAdded = false;
        DestroyDynamicMainIcon();
        UpdateIndependentTrays();
        return;
    }
    RemoveIndependentTrays();
    if (settings.hideDefaultTray && !settings.imeTrayMode) {
        if (mainTrayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
        mainTrayAdded = false;
        DestroyDynamicMainIcon();
        return;
    }
    HICON staleIcon = RefreshTrayImage(forceImeRender);
    if (!tray.hIcon) {
        if (staleIcon) DestroyIcon(staleIcon);
        return;
    }
    if (!mainTrayAdded) {
        if (Shell_NotifyIconW(NIM_ADD, &tray)) {
            mainTrayAdded = true;
            StartTrayPromotion();
        } else if (Shell_NotifyIconW(NIM_MODIFY, &tray)) {
            mainTrayAdded = true;
        }
    } else if (!Shell_NotifyIconW(NIM_MODIFY, &tray)) {
        if (Shell_NotifyIconW(NIM_ADD, &tray)) {
            mainTrayAdded = true;
            StartTrayPromotion();
        }
    }
    // Destroy previous dynamic HICON only AFTER Shell_NotifyIconW has copied the new icon.
    if (staleIcon) DestroyIcon(staleIcon);
}

void PollImeStateAndBadge() {
    const unsigned actualLocks = ReadLocks();
    if (actualLocks != locks) {
        locks = actualLocks;
        AddTrayIcon(true);
    } else if (settings.imeTrayMode && !settings.independentTray) {
        const bool dark = SystemDark(true);
        const auto snap = QueryForegroundImeState((locks & 2u) != 0, &lastImeSnapshot, settings.language);
        if (!dynamicMainTrayIcon || snap != lastImeSnapshot || dark != lastImeDark ||
            settings.activeIconColor != lastImeColor) {
            AddTrayIcon(true);
        }
    }
    if (settings.imeBadge) {
        nativeImeBadge.EnsureTopmostAndVisibility();
    }
}

void UpdateTray() {
    AddTrayIcon();
    if (settings.display) ShowTip();
}

bool IsDeviceHidden(const std::wstring& id) {
    return std::find(settings.hiddenBatteryIds.begin(), settings.hiddenBatteryIds.end(), id) !=
           settings.hiddenBatteryIds.end();
}

std::wstring BatteryLevelText(const BatteryDevice& device) {
    if (device.source == L"USB receiver" || !device.components.empty() || device.secondsLeft >= 0 ||
        (device.approximate && device.source != L"XInput"))
        return DescribeBattery(device, settings.language);
    const bool english = settings.language == UiLanguage::English;
    std::wstring level;
    if (device.approximate && device.percent >= 0) {
        level = device.percent == 0 ? (english ? L"Empty" : L"电量耗尽")
              : device.percent <= 20 ? (english ? L"Low" : L"电量低")
              : device.percent <= 60 ? (english ? L"Medium" : L"电量中等")
              : (english ? L"High" : L"电量较高");
        level += english ? L" (estimated)" : L"（系统档位）";
    } else {
        level = device.percent < 0 ? text.batteryUnknown : std::to_wstring(device.percent) + L"%";
    }
    if (device.charging) level += L" · " + text.batteryCharging;
    return level;
}

void RemoveBatteryTray() {
    if (batteryTrayVisible) Shell_NotifyIconW(NIM_DELETE, &batteryTray);
    batteryTrayVisible = false;
    if (batteryIcon) DestroyIcon(batteryIcon);
    batteryIcon = nullptr;
    batteryFingerprint.clear();
}

std::optional<BatteryDevice> SelectTrayBatteryDevice(const BatterySnapshot& snapshot) {
    if (settings.batteryAutoLowest) {
        const BatteryDevice* best = nullptr;
        for (const auto& d : snapshot.devices) {
            if (d.disconnected || d.lastKnown || d.percent < 0 || IsDeviceHidden(d.id)) continue;
            if (!best || d.percent < best->percent) best = &d;
        }
        if (best) return *best;
        for (const auto& d : snapshot.devices) {
            if (!d.disconnected && !d.lastKnown && !IsDeviceHidden(d.id)) return d;
        }
        return std::nullopt;
    }
    if (settings.batteryDeviceId.empty()) return std::nullopt;
    for (const auto& d : snapshot.devices) {
        if (!d.disconnected && d.id == settings.batteryDeviceId) return d;
    }
    return std::nullopt;
}

void RefreshBatteryTray(bool force) {
    const auto snapshot = batteryMonitor.Snapshot();
    const auto chosen = SelectTrayBatteryDevice(snapshot);
    if (!chosen) { RemoveBatteryTray(); return; }
    const auto& device = *chosen;
    const auto fingerprint = device.id + L":" + std::to_wstring(device.percent) + L":" +
        std::to_wstring(device.charging) + L":" + std::to_wstring(static_cast<int>(device.kind)) + L":" +
        std::to_wstring(settings.batteryIconStyle) + L":" + std::to_wstring(settings.lowBatteryThreshold) + L":" +
        std::to_wstring(SystemDark(true));
    HICON previous = nullptr;
    if (force || !batteryIcon || fingerprint != batteryFingerprint) {
        const auto icon = batteryRenderer
            ? batteryRenderer->Render(device, settings.batteryIconStyle, settings.lowBatteryThreshold)
            : nullptr;
        if (icon) { previous = batteryIcon; batteryIcon = icon; batteryFingerprint = fingerprint; }
    }
    if (!batteryIcon) return;
    batteryTray = {};
    batteryTray.cbSize = sizeof(batteryTray);
    batteryTray.hWnd = window;
    batteryTray.uID = 2;
    batteryTray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    batteryTray.uCallbackMessage = kTrayMessage;
    batteryTray.hIcon = batteryIcon;
    const auto tip = DeviceName(device, settings.language, &settings.batteryAliases) + L"\n" + BatteryLevelText(device);
    lstrcpynW(batteryTray.szTip, tip.c_str(), 128);
    const bool wasVisible = batteryTrayVisible;
    bool shown = Shell_NotifyIconW(batteryTrayVisible ? NIM_MODIFY : NIM_ADD, &batteryTray) != FALSE;
    if (!shown && batteryTrayVisible) shown = Shell_NotifyIconW(NIM_ADD, &batteryTray) != FALSE;
    batteryTrayVisible = shown;
    if (shown && !wasVisible) StartTrayPromotion();
    if (previous) DestroyIcon(previous);
}

void PopulateBatteryMenu() {
    if (!batteryMenu || !IsMenu(batteryMenu)) return;
    while (GetMenuItemCount(batteryMenu) > 0) DeleteMenu(batteryMenu, 0, MF_BYPOSITION);
    batteryCommands.clear();
    const bool en = settings.language == UiLanguage::English;
    AppendMenuW(batteryMenu, MF_STRING | (!settings.batteryAutoLowest && settings.batteryDeviceId.empty() ? MF_CHECKED : 0),
                IDM_BATTERY_NONE, text.batteryNone.c_str());
    AppendMenuW(batteryMenu, MF_STRING | (settings.batteryAutoLowest ? MF_CHECKED : 0),
                IDM_BATTERY_AUTO, en ? L"Auto-show lowest battery" : L"自动显示最低电量设备");
    AppendMenuW(batteryMenu, MF_SEPARATOR, 0, nullptr);
    const auto snapshot = batteryMonitor.Snapshot();
    bool anyActive = false;
    UINT command = IDM_BATTERY_FIRST;
    for (const auto& device : snapshot.devices) {
        if (device.disconnected || IsDeviceHidden(device.id)) continue;
        if (command > IDM_BATTERY_LAST) break;
        anyActive = true;
        batteryCommands.emplace(command, device);
        const auto caption = DeviceName(device, settings.language, &settings.batteryAliases) +
                             L" — " + BatteryLevelText(device);
        const bool checked = !settings.batteryAutoLowest && device.id == settings.batteryDeviceId;
        AppendMenuW(batteryMenu, MF_STRING | (checked ? MF_CHECKED : 0), command, caption.c_str());
        ++command;
    }
    if (!anyActive) {
        AppendMenuW(batteryMenu, MF_STRING | MF_GRAYED, 0,
                    snapshot.scanning ? text.batteryScanning.c_str() : text.batteryEmpty.c_str());
    }
    if (!settings.batteryAutoLowest && !settings.batteryDeviceId.empty() &&
        std::none_of(snapshot.devices.begin(), snapshot.devices.end(), [](const auto& d) {
            return !d.disconnected && d.id == settings.batteryDeviceId;
        })) {
        const auto caption = text.batteryOffline +
            (settings.batteryDeviceName.empty() ? L"" : L"：" + settings.batteryDeviceName);
        AppendMenuW(batteryMenu, MF_STRING | MF_GRAYED, 0, caption.c_str());
    }
    AppendMenuW(batteryMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(batteryMenu, MF_STRING, IDM_BATTERY_REFRESH, text.batteryRefresh.c_str());
    AppendMenuW(batteryMenu, MF_STRING | (settings.batteryAlerts ? MF_CHECKED : 0), IDM_BATTERY_ALERTS, text.batteryAlerts.c_str());
    AppendMenuW(batteryMenu, MF_STRING, IDM_BATTERY_PANEL, en ? L"Device panel..." : L"设备面板…");
    AppendMenuW(batteryMenu, MF_STRING | (batteryPaused ? MF_CHECKED : 0), IDM_BATTERY_PAUSE, en ? L"Pause collection" : L"暂停采集");
}

void UpdateBatteryDevices() {
    RefreshBatteryTray();
    UpdateBatteryPanel(settings, batteryPaused);
    if (batteryMenu && IsMenu(batteryMenu) && batteryCommands.empty()) PopulateBatteryMenu();
    const auto snapshot = batteryMonitor.Snapshot();
    if (!snapshot.error.empty() || batteryPaused) return;
    const bool en = settings.language == UiLanguage::English;

    std::vector<BatteryDevice> visible;
    for (const auto& d : snapshot.devices) {
        if (!IsDeviceHidden(d.id)) visible.push_back(d);
    }

    const auto changes = connectionPolicy.Observe(visible, true, settings.connectionAlerts);
    if (!changes.empty()) {
        bool needFollowUp = false;
        std::wstring body;
        for (size_t i = 0; i < changes.size() && i < 3; ++i) {
            if (!body.empty()) body += L"\n";
            const auto name = DeviceName(changes[i].first, settings.language, &settings.batteryAliases);
            body += name + (changes[i].second ? (en ? L" connected" : L" 已连接") : (en ? L" disconnected" : L" 已断开"));
            if (changes[i].second && changes[i].first.percent < 0) needFollowUp = true;
        }
        EnqueueNotice(L"TrayIndicator", body, NIIF_INFO);
        if (needFollowUp) SetTimer(window, kTimerBatteryFollowUp, 5000, nullptr);
    }

    const auto warnings = batteryPolicy.Observe(visible, GetTickCount64(), settings.batteryAlerts, settings.lowBatteryThreshold);
    if (!warnings.empty()) {
        std::wstring body;
        for (size_t i = 0; i < warnings.size() && i < 3; ++i) {
            if (!body.empty()) body += L"\n";
            body += DeviceName(warnings[i].device, settings.language, &settings.batteryAliases) +
                    L"：" + BatteryLevelText(warnings[i].device);
        }
        body += en ? L"\nPlease check whether charging is needed." : L"\n请检查是否需要充电。";
        EnqueueNotice(text.batteryLowTitle, body, NIIF_WARNING);
    }

    const auto fullEvents = fullChargeTracker.Observe(visible, settings.fullChargeAlerts);
    if (!fullEvents.empty()) {
        std::wstring body;
        for (size_t i = 0; i < fullEvents.size() && i < 3; ++i) {
            if (!body.empty()) body += L"\n";
            body += DeviceName(fullEvents[i].device, settings.language, &settings.batteryAliases);
            if (!fullEvents[i].part.empty()) {
                body += std::wstring(L" (") + (fullEvents[i].part == L"left" ? (en ? L"L" : L"左耳")
                    : fullEvents[i].part == L"right" ? (en ? L"R" : L"右耳") : (en ? L"Case" : L"充电盒")) + L")";
            }
            body += en ? L" reached 100%" : L" 已充满 (100%)";
        }
        EnqueueNotice(en ? L"Battery full" : L"充电完成", body, NIIF_INFO);
    }

    const auto smartEvents = smartAlertPolicy.Observe(visible, settings.batteryAlerts);
    if (!smartEvents.empty()) {
        std::wstring body;
        for (size_t i = 0; i < smartEvents.size() && i < 3; ++i) {
            if (!body.empty()) body += L"\n";
            const auto name = DeviceName(smartEvents[i].device, settings.language, &settings.batteryAliases);
            if (smartEvents[i].kind == SmartAlertKind::RuntimeLow) {
                body += name + (en ? L": ~" : L"：约剩余 ") + std::to_wstring(smartEvents[i].detail) +
                        (en ? L" min use left" : L" 分钟使用时间");
            } else {
                body += name + (en ? L": earbud battery gap " : L"：左右耳电量差 ") +
                        std::to_wstring(smartEvents[i].detail) + L"%";
            }
        }
        EnqueueNotice(text.batteryLowTitle, body, NIIF_WARNING);
    }
}

void SelectBattery(const std::wstring& id, const std::wstring& name, bool alerts, bool autoLowest) {
    if (!SaveBatteryPreferences(id, name, alerts, autoLowest)) {
        ShowMessage(nullptr, text.saveError, MB_OK | MB_ICONERROR);
        return;
    }
    settings.batteryDeviceId = id;
    settings.batteryDeviceName = name;
    settings.batteryAlerts = alerts;
    settings.batteryAutoLowest = autoLowest;
    if (!alerts) batteryPolicy.Observe(batteryMonitor.Snapshot().devices, GetTickCount64(), false);
    RefreshBatteryTray(true);
    UpdateBatteryPanel(settings, batteryPaused);
}

void OpenBatteryPanel() {
    ShowBatteryPanel(
        window, settings,
        [] { return batteryMonitor.Snapshot(); },
        [](const BatteryDevice& d) { SelectBattery(d.id, d.name, settings.batteryAlerts, false); },
        [] { batteryMonitor.Refresh(); },
        [](bool pause) {
            batteryPaused = pause;
            batteryMonitor.Configure(BatteryConfiguration());
            UpdateBatteryPanel(settings, batteryPaused);
        },
        [](const std::map<std::wstring, std::wstring>& aliases, const std::vector<std::wstring>& hidden) {
            if (SaveBatteryDeviceMeta(aliases, hidden)) {
                settings.batteryAliases = aliases;
                settings.hiddenBatteryIds = hidden;
                RefreshBatteryTray(true);
            }
        });
    UpdateBatteryPanel(settings, batteryPaused);
}

bool IsDangerousHotkey(int mods, int vk) {
    const int clean = mods & (MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN);
    if (clean == MOD_CONTROL) {
        switch (vk) {
        case 'C': case 'V': case 'X': case 'Z': case 'Y': case 'A': case 'S':
        case 'P': case 'F': case 'N': case 'O': case 'W': case 'Q': case 'R':
        case 'T': case 'L': case VK_TAB: case VK_ESCAPE: case VK_F4: return true;
        }
    }
    if (clean == MOD_ALT && (vk == VK_F4 || vk == VK_TAB || vk == VK_SPACE)) return true;
    if (clean == 0 && (vk == VK_F1 || vk == VK_F2 || vk == VK_F3 || vk == VK_F4 || vk == VK_F5 || vk == VK_F11)) return true;
    return false;
}

bool ConfigureHotkeys(const Settings& next, bool& panelOk, bool& bossOk) {
    if (hotkeyRegistered) UnregisterHotKey(window, 1);
    hotkeyRegistered = false;
    if (bossHotkeyRegistered) UnregisterHotKey(window, 2);
    bossHotkeyRegistered = false;
    panelOk = true;
    bossOk = true;
    if (next.hotkeyEnabled) {
        hotkeyRegistered = RegisterHotKey(window, 1, next.hotkeyModifiers | MOD_NOREPEAT, next.hotkeyKey) != FALSE;
        panelOk = hotkeyRegistered;
    }
    if (next.bossEnabled) {
        bossHotkeyRegistered = RegisterHotKey(window, 2, next.bossHotkeyModifiers | MOD_NOREPEAT, next.bossHotkeyKey) != FALSE;
        bossOk = bossHotkeyRegistered;
    }
    return panelOk && bossOk;
}

void ConfigurePolling() {
    KillTimer(window, kTimerPoll);
    // 0 means automatic 1-second lightweight safety poll (adapted from CapsNumTray v2.6.0).
    const UINT seconds = settings.pollSeconds > 0 ? static_cast<UINT>(settings.pollSeconds) : 1u;
    SetTimer(window, kTimerPoll, seconds * 1000u, nullptr);
}

void Resynchronize(bool reinstall) {
    ResetControlTap();
    blockedKeys.fill(false);
    pressedAt.fill(0);
    for (size_t key = 0; key < pressed.size(); ++key)
        pressed[key] = (GetAsyncKeyState(static_cast<int>(key)) & 0x8000) != 0;
    locks = ReadLocks();
    if (reinstall) {
        if (keyboardHook) UnhookWindowsHookEx(keyboardHook);
        keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, instance, 0);
        ConfigurePolling();
    }
    AddTrayIcon(true);
    ConfigureImeFeatures();
    nativeImeBadge.RequestAnchorRefresh();
    RefreshBatteryTray(true);
    batteryMonitor.Refresh();
    RefreshPersistentTip();
}

void ApplyStartupNumLock() {
    if (((GetKeyState(VK_NUMLOCK) & 1) != 0) == settings.numLockOnStartup) return;
    INPUT input[2]{};
    for (auto& event : input) {
        event.type = INPUT_KEYBOARD;
        event.ki.wVk = VK_NUMLOCK;
        event.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
        event.ki.dwExtraInfo = kStartupNumTag;
    }
    input[1].ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(2, input, sizeof(INPUT));
}

void SyncScrollMute() {
    bool muted = false;
    if (!ReadMute(muted) || muted == ((GetKeyState(VK_SCROLL) & 1) != 0)) return;
    INPUT input[2]{};
    for (auto& event : input) {
        event.type = INPUT_KEYBOARD;
        event.ki.wVk = VK_SCROLL;
        event.ki.dwExtraInfo = kScrollSyncTag;
    }
    input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, input, sizeof(INPUT));
}

void SyncBlockedNumLockFirmware() {
    // Double-toggle restores keyboard firmware numpad matrix without altering final Windows state.
    INPUT inputs[4]{};
    const WORD scan = static_cast<WORD>(MapVirtualKeyW(VK_NUMLOCK, MAPVK_VK_TO_VSC));
    for (int i = 0; i < 4; ++i) {
        inputs[i].type = INPUT_KEYBOARD;
        inputs[i].ki.wVk = VK_NUMLOCK;
        inputs[i].ki.wScan = scan;
        inputs[i].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | ((i & 1) ? KEYEVENTF_KEYUP : 0);
        inputs[i].ki.dwExtraInfo = kNumLockFirmTag;
    }
    SendInput(4, inputs, sizeof(INPUT));
}

void PlayLockSound(DWORD vk, bool on) {
    if (!settings.sound) return;
    if (vk != VK_CAPITAL && !settings.soundAllLocks) return;
    const unsigned freq = vk == VK_CAPITAL ? (on ? 880u : 440u)
                        : vk == VK_NUMLOCK ? (on ? 1000u : 500u)
                                           : (on ? 1100u : 550u);
    PlayToneAsync(freq, 80, settings.soundVolume);
}

void ResetControlTap() {
    controlHeld = false;
    controlChord = false;
    controlTapPending = false;
    KillTimer(window, kTimerControl);
}

void CALLBACK ControlTimer(HWND, UINT, UINT_PTR, DWORD) {
    controlTapPending = false;
    KillTimer(window, kTimerControl);
}

// Strict non-blocking WH_KEYBOARD_LL: never invokes Shell_NotifyIconW, SendMessageW,
// or UpdateWindow inline; all UI/tray/audio work is posted asynchronously.
LRESULT CALLBACK KeyboardProc(int code, WPARAM message, LPARAM parameter) {
    if (code != HC_ACTION || !parameter)
        return CallNextHookEx(nullptr, code, message, parameter);
    const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(parameter);
    const DWORD vk = key->vkCode;
    if (vk >= pressed.size()) return CallNextHookEx(nullptr, code, message, parameter);
    if (key->dwExtraInfo == kNumLockFirmTag) return CallNextHookEx(nullptr, code, message, parameter);

    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;

    if (CaptureKeyInput(vk, key->scanCode, key->flags, down, up)) {
        if (up) { pressed[vk] = false; blockedKeys[vk] = false; pressedAt[vk] = 0; }
        return 1;
    }

    if (!(key->flags & LLKHF_INJECTED)) {
        if (blockedKeys[vk]) {
            if (up) { blockedKeys[vk] = false; pressed[vk] = false; pressedAt[vk] = 0; }
            return 1;
        }
        if (down && settings.disableKeys && !pressed[vk] &&
            std::find(settings.disabledKeys.begin(), settings.disabledKeys.end(), static_cast<int>(vk)) !=
                settings.disabledKeys.end()) {
            blockedKeys[vk] = true;
            if (vk == VK_NUMLOCK) PostMessageW(window, kSyncBlockedNumLock, 0, 0);
            return 1;
        }
    }

    const DWORD selectedControl = settings.leftControl ? VK_LCONTROL : VK_RCONTROL;
    const ULONGLONG nowTick = GetTickCount64();
    if (down) {
        const bool staleHold = pressed[vk] && pressedAt[vk] && (nowTick - pressedAt[vk] > kLockHoldTimeoutMs);
        const bool repeated = pressed[vk] && !staleHold;
        pressed[vk] = true;
        if (!repeated) pressedAt[vk] = nowTick;

        if (vk == VK_VOLUME_MUTE && !repeated && !(key->flags & LLKHF_INJECTED) &&
            (settings.scrollKey || (settings.display && settings.muteOverlay))) {
            PostMessageW(window, kPhysicalMute, 0, 0);
        }
        if (vk == selectedControl && settings.control) {
            if (!repeated) { controlHeld = true; controlChord = false; }
        } else {
            if (controlHeld) controlChord = true;
            controlTapPending = false;
        }
        const bool isLock = (vk == VK_NUMLOCK || vk == VK_CAPITAL || vk == VK_SCROLL);
        if (isLock && !repeated) {
            const bool on = (GetKeyState(static_cast<int>(vk)) & 1) == 0;
            const LPARAM flags = (on ? 1 : 0) | (key->dwExtraInfo == kScrollSyncTag ? 2 : 0) |
                                 (key->dwExtraInfo == kStartupNumTag ? 4 : 0);
            PostMessageW(window, kLockChanged, vk, flags);
        }
    } else if (up) {
        pressed[vk] = false;
        pressedAt[vk] = 0;
        if (vk == VK_NUMLOCK || vk == VK_CAPITAL || vk == VK_SCROLL)
            PostMessageW(window, kRefreshLocks, 0, 0);
        else if (settings.imeTrayMode &&
                 (vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_SHIFT || vk == VK_SPACE ||
                  vk == VK_LWIN || vk == VK_RWIN || vk == VK_LMENU || vk == VK_RMENU ||
                  vk == VK_KANA || vk == VK_KANJI || vk == VK_CONVERT || vk == VK_NONCONVERT))
            PostMessageW(window, kRefreshImeState, 0, 0);
        if (vk == selectedControl) {
            if (settings.control && controlHeld && !controlChord) {
                const DWORD now = GetTickCount();
                if (controlTapPending && now - lastControlRelease <= 300) {
                    controlTapPending = false;
                    KillTimer(window, kTimerControl);
                    PostMessageW(window, kShowCtrlSummary, 0, 0);
                } else {
                    controlTapPending = true;
                    lastControlRelease = now;
                    SetTimer(window, kTimerControl, 300, ControlTimer);
                }
            }
            controlHeld = false;
            controlChord = false;
        }
    }
    return CallNextHookEx(nullptr, code, message, parameter);
}

bool IsTaskbarWindow(HWND under) {
    const auto root = GetAncestor(under, GA_ROOT);
    wchar_t name[64]{};
    if (!root || !IsWindowVisible(root) || !GetClassNameW(root, name, 64)) return false;
    return lstrcmpW(name, L"Shell_TrayWnd") == 0 || lstrcmpW(name, L"Shell_SecondaryTrayWnd") == 0;
}

LRESULT CALLBACK MouseProc(int code, WPARAM message, LPARAM parameter) {
    if (code == HC_ACTION && parameter) {
        const auto* mouse = reinterpret_cast<const MSLLHOOKSTRUCT*>(parameter);
        if (settings.imeBadge && (locks & 2u) &&
            (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP ||
             message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)) {
            if (IsTaskbarWindow(WindowFromPoint(mouse->pt))) {
                PostMessageW(window, kRaiseImeBadge, 0, 0);
            }
        }
        if (settings.volume && message == WM_MOUSEWHEEL) {
            if (IsTaskbarWindow(WindowFromPoint(mouse->pt))) {
                PostMessageW(window, kAdjustVolume, static_cast<WPARAM>(HIWORD(mouse->mouseData)), 0);
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, message, parameter);
}

HWND AddTooltip(HWND dialog, int control, const std::wstring& tip) {
    HWND target = GetDlgItem(dialog, control);
    if (!target) return nullptr;
    HWND tooltip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                   CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                   dialog, nullptr, instance, nullptr);
    if (!tooltip) return nullptr;
    SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 360);
    SendMessageW(tooltip, TTM_ACTIVATE, TRUE, 0);
    TOOLINFOW tool{};
    tool.cbSize = static_cast<UINT>(offsetof(TOOLINFOW, lParam));
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = dialog;
    tool.uId = reinterpret_cast<UINT_PTR>(target);
    tool.hinst = instance;
    tool.lpszText = const_cast<wchar_t*>(tip.c_str());
    if (!SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool))) {
        DestroyWindow(tooltip);
        return nullptr;
    }
    return tooltip;
}

void ClearTooltips() {
    for (auto& tooltip : tooltipWindows) {
        if (tooltip && IsWindow(tooltip)) DestroyWindow(tooltip);
        tooltip = nullptr;
    }
}

void LayoutOptions(HWND dialog) {
    using namespace dialog_layout;
    const bool custom = SkinAvailable();
    ShowWindow(GetDlgItem(dialog, 1021), custom ? SW_SHOW : SW_HIDE);
    const int positionWidth = std::max(74, TextWidth(dialog, -1) + 12);
    const int right = 10 + positionWidth + 10;
    const int volLabelW = TextWidth(dialog, IDC_SOUND_VOL_LBL) + 4;
    const int soundRowW = TextWidth(dialog, 1022) + 18 + volLabelW + 32;
    int topWidth = soundRowW;
    for (int id : {1025, 1024, 1021}) {
        if (id != 1021 || custom) topWidth = std::max(topWidth, TextWidth(dialog, id) + 16);
    }
    int bottomWidth = 0;
    for (int id : {1023, 1034, 1026, 1032, IDC_SOUND_ALL_LOCKS, 1020})
        bottomWidth = std::max(bottomWidth, TextWidth(dialog, id) + 20);
    bottomWidth = std::max(bottomWidth, TextWidth(dialog, 1033) + 34);
    const int width = std::max({right + topWidth + 10, bottomWidth + 20});

    Place(dialog, -1, 10, 8, positionWidth, 64);
    for (int i = 0; i < 9; ++i)
        Place(dialog, 1003 + i, 20 + (i % 3) * (positionWidth - 24) / 2, 26 + (i / 3) * 16, 12, 10);

    int y = 12;
    Place(dialog, 1025, right, y, width - right - 10, 14); y += 18;
    const int volEditX = width - 10 - 28;
    const int volLblX = volEditX - 4 - volLabelW;
    Place(dialog, 1022, right, y, volLblX - right - 4, 14);
    Place(dialog, IDC_SOUND_VOL_LBL, volLblX, y + 2, volLabelW, 12);
    Place(dialog, IDC_SOUND_VOL, volEditX, y - 1, 28, 14);
    y += 18;
    Place(dialog, 1024, right, y, width - right - 10, 14); y += 18;
    if (custom) { Place(dialog, 1021, right, y, width - right - 10, 14); y += 18; }
    y = std::max(72, y - 4) + 8;
    for (int id : {1023, 1034, 1026, 1032, IDC_SOUND_ALL_LOCKS, 1020}) {
        Place(dialog, id, 10, y, width - 20, 14);
        y += 18;
    }
    Place(dialog, 1033, 22, y, width - 32, 14);
    y += 18;
    Resize(dialog, width, y);
}

void LocalizeOptions(HWND dialog) {
    ClearTooltips();
    for (size_t i = 0; i < tooltipWindows.size(); ++i)
        tooltipWindows[i] = AddTooltip(dialog, kTipControls[i], text.tips[kTipTextIndices[i]]);
    const std::pair<int, const std::wstring*> labels[] = {
        {-1, &text.location}, {1025, &text.iconStyle}, {1022, &text.soundTips},
        {1024, &text.screenTips}, {1023, &text.autoStart}, {1026, &text.volumeControl},
        {1021, &text.customPhoto}, {1020, &text.ctrlTips}, {1032, &text.scrollKeyEffect},
        {1033, &text.ctrlSide}, {1034, &text.startupNum}
    };
    for (const auto& label : labels) SetWindowTextW(GetDlgItem(dialog, label.first), label.second->c_str());
    const bool en = settings.language == UiLanguage::English;
    SetDlgItemTextW(dialog, IDC_SOUND_VOL_LBL, en ? L"Vol(%)" : L"音量(%)");
    SetDlgItemTextW(dialog, IDC_SOUND_ALL_LOCKS, en ? L"Play tone for Num / Scroll Lock too" : L"Num / Scroll Lock 也播放提示音");
    SetWindowTextW(dialog, text.option.c_str());
    LayoutOptions(dialog);
}

void LocalizeAbout(HWND dialog, bool center = false) {
    using namespace dialog_layout;
    SetDlgItemTextW(dialog, 1045, L"TrayIndicator");
    auto version = ProgramVersion();
    auto versionText = (settings.language == UiLanguage::English ? L"Version: " : L"版本：") + version;
    SetDlgItemTextW(dialog, 1046, versionText.c_str());
    const UINT dpi = GetDpiForWindow(dialog);
    const int iconSize = GetSystemMetricsForDpi(SM_CXICON, dpi ? dpi : 96);
    SendDlgItemMessageW(dialog, 1044, STM_SETICON,
                        reinterpret_cast<WPARAM>(LoadImageW(instance, MAKEINTRESOURCEW(113), IMAGE_ICON, iconSize, iconSize, LR_SHARED)), 0);
    SetDlgItemTextW(dialog, 1040, text.developer.c_str());
    SetDlgItemTextW(dialog, 1041, text.basedOn.c_str());
    SetDlgItemTextW(dialog, 1042, text.references.c_str());
    SetDlgItemTextW(dialog, IDOK, text.ok.c_str());
    SetWindowTextW(dialog, text.about.c_str());
    int width = std::max({180, TextWidth(dialog, 1040) + 16, TextWidth(dialog, 1041) + 16,
                          TextWidth(dialog, 1045) + 56, TextWidth(dialog, 1046) + 56});
    auto referenceControl = GetDlgItem(dialog, 1042);
    for (size_t start = 0; start < text.references.size();) {
        const auto end = text.references.find(L'\n', start);
        width = std::max(width, TextWidth(dialog, referenceControl, text.references.substr(start, end - start)) + 16);
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    Place(dialog, 1044, 8, 8, 24, 24);
    Place(dialog, 1045, 40, 8, width - 48, 12);
    Place(dialog, 1046, 40, 22, width - 48, 12);
    int y = 40;
    for (int id : {1040, 1041, 1042}) {
        const int height = TextHeight(dialog, id, width - 16);
        Place(dialog, id, 8, y, width - 16, height);
        y += height + 3;
    }
    Place(dialog, IDOK, width - 58, y + 3, 50, 16);
    Resize(dialog, width, y + 27, center);
}

void SwitchLanguage(UiLanguage language) {
    if (!SaveUiLanguage(language)) {
        ShowMessage(nullptr, text.saveError, MB_OK | MB_ICONERROR);
        return;
    }
    ClearTooltips();
    settings.language = language;
    text = LoadText(language);
    if (optionsDialog && IsWindow(optionsDialog)) LocalizeOptions(optionsDialog);
    if (aboutDialog && IsWindow(aboutDialog)) LocalizeAbout(aboutDialog);
    AddTrayIcon(true);
    LocalizeAuxiliary(language);
    if (IsWindowVisible(window)) RenderCurrentOverlay();
    RefreshBatteryTray();
}

INT_PTR CALLBACK OptionProc(HWND dialog, UINT message, WPARAM, LPARAM lp) {
    if (message == WM_INITDIALOG) {
        optionsDialog = dialog;
        const std::pair<int, bool> checks[] = {
            {1025, settings.second}, {1022, settings.sound}, {1024, settings.display},
            {1023, settings.autoStart}, {1021, settings.custom}, {1026, settings.volume},
            {1020, settings.control}, {1032, settings.scrollKey},
            {1033, settings.leftControl}, {1034, settings.numLockOnStartup},
            {IDC_SOUND_ALL_LOCKS, settings.soundAllLocks}
        };
        for (const auto& check : checks)
            if (check.second) CheckDlgButton(dialog, check.first, BST_CHECKED);
        SetDlgItemInt(dialog, IDC_SOUND_VOL, settings.soundVolume, TRUE);
        SendDlgItemMessageW(dialog, IDC_SOUND_VOL, EM_SETLIMITTEXT, 3, 0);
        int selected = 1007;
        for (int i = 0; i < 9; ++i)
            if (settings.location == kLocations[i]) selected = 1003 + i;
        CheckRadioButton(dialog, 1003, 1011, selected);
        LocalizeOptions(dialog);
        return TRUE;
    }
    if (message == WM_DESTROY) {
        ClearTooltips();
        if (optionsDialog == dialog) optionsDialog = nullptr;
        return TRUE;
    }
    if (message == kLocalizeGeneralSettings) { LocalizeOptions(dialog); return TRUE; }
    if (message != kReadGeneralSettings) return FALSE;
    const auto checked = [&](int id) { return IsDlgButtonChecked(dialog, id) != 0; };
    auto& next = *reinterpret_cast<Settings*>(lp);
    BOOL volOk = FALSE;
    const int vol = static_cast<int>(GetDlgItemInt(dialog, IDC_SOUND_VOL, &volOk, TRUE));
    if (!volOk || vol < 5 || vol > 100) {
        const auto msg = settings.language == UiLanguage::English
            ? L"Sound volume must be between 5 and 100." : L"提示音音量需在 5–100 之间。";
        ShowMessage(GetParent(dialog), msg, MB_OK | MB_ICONINFORMATION);
        SetWindowLongPtrW(dialog, DWLP_MSGRESULT, FALSE);
        return TRUE;
    }
    next.language = settings.language;
    next.second = checked(1025);
    next.sound = checked(1022);
    next.soundVolume = vol;
    next.soundAllLocks = checked(IDC_SOUND_ALL_LOCKS);
    next.display = checked(1024);
    next.autoStart = checked(1023);
    next.custom = checked(1021);
    next.volume = checked(1026);
    next.control = checked(1020);
    next.scrollKey = checked(1032);
    next.leftControl = checked(1033);
    next.numLockOnStartup = checked(1034);
    for (int i = 0; i < 9; ++i)
        if (checked(1003 + i)) next.location = kLocations[i];
    if (next.location != settings.location) next.osdCustomPosition = false;
    SetWindowLongPtrW(dialog, DWLP_MSGRESULT, TRUE);
    return TRUE;
}

bool CommitSettings(HWND dialog, const Settings& next) {
    if (next == settings) return true;
    const bool en = next.language == UiLanguage::English;
    if (next.hotkeyEnabled && next.bossEnabled &&
        next.hotkeyModifiers == next.bossHotkeyModifiers && next.hotkeyKey == next.bossHotkeyKey) {
        ShowMessage(dialog, en ? L"Device panel and boss key cannot share the same hotkey."
                               : L"设备面板快捷键与老板键不能设为相同组合。", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    const bool newPanelDanger = next.hotkeyEnabled && IsDangerousHotkey(next.hotkeyModifiers, next.hotkeyKey) &&
        (!settings.hotkeyEnabled || next.hotkeyModifiers != settings.hotkeyModifiers || next.hotkeyKey != settings.hotkeyKey);
    const bool newBossDanger = next.bossEnabled && IsDangerousHotkey(next.bossHotkeyModifiers, next.bossHotkeyKey) &&
        (!settings.bossEnabled || next.bossHotkeyModifiers != settings.bossHotkeyModifiers || next.bossHotkeyKey != settings.bossHotkeyKey);
    if (newPanelDanger || newBossDanger) {
        const auto warn = en
            ? L"The chosen hotkey conflicts with a common system/application shortcut. Continue anyway?"
            : L"所选快捷键与常见系统或软件快捷键冲突，确认继续使用吗？";
        if (ShowMessage(dialog, warn, MB_YESNO | MB_ICONWARNING) != IDYES) return false;
    }
    bool panelOk = true, bossOk = true;
    if (!ConfigureHotkeys(next, panelOk, bossOk)) {
        ConfigureHotkeys(settings, panelOk, bossOk);
        ShowMessage(dialog, en ? L"The hotkey is already in use. Choose a different combination."
                               : L"快捷键已被占用，请选择其他组合。", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (!SaveSettings(next)) {
        ConfigureHotkeys(settings, panelOk, bossOk);
        ShowMessage(dialog, text.saveError, MB_OK | MB_ICONERROR);
        return false;
    }
    const bool trayChanged = next.independentTray != settings.independentTray ||
                             next.trayKeys != settings.trayKeys ||
                             next.imeTrayMode != settings.imeTrayMode ||
                             next.hideDefaultTray != settings.hideDefaultTray ||
                             next.activeIconColor != settings.activeIconColor;
    settings = next;
    fnBlocker.Configure(settings.disableKeys && settings.blockFn);
    if (!settings.bossEnabled) privacy.Restore(false);
    ResetControlTap();
    LoadSkin();
    previewSettings.reset();
    ConfigurePolling();
    ConfigureImeFeatures();
    batteryMonitor.Configure(BatteryConfiguration());
    RefreshBatteryTray(true);
    UpdateBatteryPanel(settings, batteryPaused);
    if (trayChanged) promoteBaseline = TrayIconPromoter::CaptureBaseline();
    if (!settings.display) HideTip();
    volumeTip = false;
    smartTip = true;
    AddTrayIcon(true);
    if (settings.display) ShowTip();
    if (settings.scrollKey) SyncScrollMute();
    return true;
}

void OpenSettings(HWND owner) {
    RecordForegroundIfExternal(GetForegroundWindow());
    Settings draft = settings;
    EditSettings(owner, draft, OptionProc, CommitSettings);
    if (GetForegroundWindow() == window) RestoreExternalForeground();
}

INT_PTR CALLBACK AboutProc(HWND dialog, UINT message, WPARAM wp, LPARAM) {
    if (message == WM_INITDIALOG) {
        aboutDialog = dialog;
        ApplyWindowChromeTheme(dialog);
        LocalizeAbout(dialog, true);
        return TRUE;
    }
    if (message == WM_DPICHANGED) {
        PostMessageW(dialog, kAfterDpiChanged, wp, 0);
        return FALSE;
    }
    if (message == kAfterDpiChanged) { LocalizeAbout(dialog, false); return TRUE; }
    if (message == WM_DESTROY) {
        if (aboutDialog == dialog) aboutDialog = nullptr;
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == IDOK)) {
        EndDialog(dialog, message == WM_COMMAND ? IDOK : LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}

void PopupMenu(HWND owner) {
    RecordForegroundIfExternal(GetForegroundWindow());
    POINT cursor{};
    GetCursorPos(&cursor);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const bool en = settings.language == UiLanguage::English;
    InsertMenuW(menu, UINT_MAX, MF_BYPOSITION, IDM_ABOUT, text.aboutMenu.c_str());
    InsertMenuW(menu, UINT_MAX, MF_BYPOSITION, IDM_OPTION, text.option.c_str());
    HMENU languages = CreatePopupMenu();
    if (languages) {
        AppendMenuW(languages, MF_STRING, IDM_LANG_ZH, L"简体中文");
        AppendMenuW(languages, MF_STRING, IDM_LANG_EN, L"English");
        CheckMenuRadioItem(languages, IDM_LANG_ZH, IDM_LANG_EN,
                           settings.language == UiLanguage::English ? IDM_LANG_EN : IDM_LANG_ZH, MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(languages), text.languageMenu.c_str());
    }
    batteryMenu = CreatePopupMenu();
    if (batteryMenu) {
        PopulateBatteryMenu();
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(batteryMenu), text.batteryMenu.c_str());
    }
    if (!settings.disabledKeys.empty() || settings.blockFn)
        AppendMenuW(menu, MF_STRING | (settings.disableKeys ? MF_CHECKED : 0), IDM_TOGGLE_BLOCK,
                    en ? L"Block selected keys" : L"按键禁用");
    if (settings.bossEnabled)
        AppendMenuW(menu, MF_STRING, IDM_BOSS_TOGGLE, en ? L"Hide / restore windows" : L"隐藏 / 恢复窗口");
    if (privacy.HasHidden())
        AppendMenuW(menu, MF_STRING, IDM_RESTORE_WINDOWS, en ? L"Restore hidden windows" : L"恢复隐藏窗口");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    InsertMenuW(menu, UINT_MAX, MF_BYPOSITION, IDM_EXIT, text.exit.c_str());
    SetForegroundWindow(owner);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, cursor.x, cursor.y, 0, owner, nullptr));
    PostMessageW(owner, WM_NULL, 0, 0);
    batteryMenu = nullptr;
    DestroyMenu(menu);

    // Execute the selected command first, then immediately return foreground focus
    // to the user's application window (after any OSD ShowTip) so TrayIndicator's
    // hidden/OSD dialog never holds foreground focus for the 2s OSD duration.
    const bool opensOwnDialog = (cmd == IDM_OPTION || cmd == IDM_ABOUT || cmd == IDM_BATTERY_PANEL || cmd == IDM_EXIT);
    if (cmd) SendMessageW(owner, WM_COMMAND, cmd, 0);
    if (!opensOwnDialog) RestoreExternalForeground();
}

void HandleBossToggle() {
    if (!settings.bossEnabled) return;
    if (!privacy.Toggle(settings)) {
        ShowMessage(nullptr, text.saveError, MB_OK | MB_ICONERROR);
    } else if (privacy.LastHadCaptureSkip()) {
        const bool en = settings.language == UiLanguage::English;
        EnqueueNotice(L"TrayIndicator",
                      en ? L"Skipped a window currently holding mouse capture to prevent input freeze."
                         : L"已跳过正在占用鼠标捕获的窗口，以防止系统点击假死。",
                      NIIF_WARNING, false);
    }
}

void CleanupOnShutdown() {
    if (fgEventHook) { UnhookWinEvent(fgEventHook); fgEventHook = nullptr; }
    UpdateBadgeEventHooks(false);
    nativeImeBadge.Stop();
    nativeInputCtrl.Restore();
    fnBlocker.Stop();
    privacy.Restore(true);
    batteryMonitor.Stop();
    StopTone();
    ShutdownAudio();
}

INT_PTR CALLBACK MainProc(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    if (taskbarCreated && message == taskbarCreated) {
        locks = ReadLocks();
        mainTrayAdded = false;
        RecordForegroundIfExternal(GetForegroundWindow());
    promoteBaseline = TrayIconPromoter::CaptureBaseline();
        UpdateBadgeEventHooks(false);
        UpdateBadgeEventHooks(settings.imeBadge && !(settings.imeTrayMode && !settings.independentTray));
        AddTrayIcon(true);
        nativeImeBadge.RequestAnchorRefresh();
        batteryTrayVisible = false;
        RefreshBatteryTray(true);
        StartTrayPromotion();
        return TRUE;
    }
    if (showSettingsMessage && message == showSettingsMessage) {
        OpenSettings(dialog);
        return TRUE;
    }
    switch (message) {
    case WM_INITMENUPOPUP:
        if (reinterpret_cast<HMENU>(wp) == batteryMenu && batteryMenu) {
            PopulateBatteryMenu();
            const auto snapshot = batteryMonitor.Snapshot();
            if (GetTickCount64() - snapshot.completedAt > 1000) batteryMonitor.Refresh();
        }
        return TRUE;
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE || wp == DBT_DEVNODES_CHANGED) {
            SetTimer(window, kTimerDeviceDebounce, 800, nullptr);
        }
        return TRUE;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        AddTrayIcon(true);
        nativeImeBadge.Configure(settings.imeBadge, settings.imeBadgeStyle, settings.activeIconColor);
        nativeImeBadge.RequestAnchorRefresh();
        RefreshBatteryTray(true);
        RefreshPersistentTip();
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        nativeImeBadge.RequestAnchorRefresh();
        if (!dragging && IsWindowVisible(window)) {
            PositionOverlay(window, TipSettings(), locks, tipTransient, volumeTip);
            RenderCurrentOverlay();
        }
        return TRUE;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND || wp == PBT_APMRESUMECRITICAL)
            SetTimer(window, kTimerResync, 250, nullptr);
        else if (wp == PBT_APMPOWERSTATUSCHANGE)
            SetTimer(window, kTimerDeviceDebounce, 400, nullptr);
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_UNLOCK || wp == WTS_CONSOLE_CONNECT || wp == WTS_REMOTE_CONNECT)
            SetTimer(window, kTimerResync, 250, nullptr);
        return TRUE;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) CleanupOnShutdown();
        return TRUE;
    case WM_HOTKEY:
        if (wp == 1) OpenBatteryPanel();
        if (wp == 2) HandleBossToggle();
        return TRUE;
    case WM_TIMER:
        switch (wp) {
        case kTimerPhysicalMute: {
            KillTimer(window, kTimerPhysicalMute);
            if (settings.scrollKey) SyncScrollMute();
            bool muted = false;
            int vol = -1;
            if (settings.display && settings.muteOverlay && ReadAudioState(muted, vol)) {
                muteVolume = vol;
                muteStatus = muted;
                volumeTip = true;
                smartTip = false;
                ShowTip();
            }
            return TRUE;
        }
        case kTimerPrivacyPoll:
            privacy.Poll();
            return TRUE;
        case kTimerRefreshLocks: {
            KillTimer(window, kTimerRefreshLocks);
            const unsigned actual = ReadLocks();
            if (actual != locks) {
                locks = actual;
                AddTrayIcon();
            }
            if (!tipTransient) RefreshPersistentTip();
            else if (!volumeTip && settings.osdMode == 2) {
                if (!OverlayMask(TipSettings(), locks, true)) HideTip();
                else if (IsWindowVisible(window)) {
                    smartTip = true;
                    DrawLockTip();
                    PositionOverlay(window, TipSettings(), locks, true);
                    RenderCurrentOverlay();
                }
            }
            return TRUE;
        }
        case kTimerResync:
            KillTimer(window, kTimerResync);
            Resynchronize(true);
            return TRUE;
        case kTimerPoll: {
            const auto actual = ReadLocks();
            if (actual != locks) {
                locks = actual;
                AddTrayIcon();
                if (settings.display) { smartTip = true; volumeTip = false; ShowTip(); }
            }
            return TRUE;
        }
        case kTimerDeviceDebounce:
            KillTimer(window, kTimerDeviceDebounce);
            batteryMonitor.Refresh();
            return TRUE;
        case kTimerBatteryFollowUp:
            KillTimer(window, kTimerBatteryFollowUp);
            batteryMonitor.Refresh();
            return TRUE;
        case kTimerTrayPromote:
            ++promoteAttempts;
            TrayIconPromoter::TryPromote(ExecutablePath(), &promoteBaseline);
            if (promoteAttempts >= 12) KillTimer(window, kTimerTrayPromote);
            return TRUE;
        case kTimerNotifyQueue:
            DispatchNextNotice();
            return TRUE;
        case kTimerImePoll:
            PollImeStateAndBadge();
            return TRUE;
        case kTimerImeKeyDelay:
            PollImeStateAndBadge();
            if (--imeRefreshPulses <= 0) KillTimer(window, kTimerImeKeyDelay);
            else SetTimer(window, kTimerImeKeyDelay, 50, nullptr);
            return TRUE;
        case kTimerBadgePulse:
            nativeImeBadge.RaiseTopmostImmediate();
            if (--badgePulseRemaining <= 0) KillTimer(window, kTimerBadgePulse);
            return TRUE;
        case kTimerEnforceLangBar:
            KillTimer(window, kTimerEnforceLangBar);
            nativeInputCtrl.EnforceHiddenIfManaged();
            return TRUE;
        }
        break;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        if (TipSettings().osdDraggable) {
            dragging = true;
            GetCursorPos(&dragOrigin);
            RECT r{};
            GetWindowRect(window, &r);
            dragWindow = {r.left, r.top};
            SetCapture(window);
        }
        return TRUE;
    case WM_MOUSEMOVE:
        if (dragging) {
            POINT p{};
            GetCursorPos(&p);
            SetWindowPos(window, nullptr, dragWindow.x + p.x - dragOrigin.x,
                         dragWindow.y + p.y - dragOrigin.y, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return TRUE;
    case WM_LBUTTONUP:
        if (dragging) {
            dragging = false;
            ReleaseCapture();
            // Never commit position changes while previewing ("Preview (no save)").
            if (previewSettings) return TRUE;
            RECT r{};
            GetWindowRect(window, &r);
            Settings next = settings;
            next.osdX = r.left;
            next.osdY = r.top;
            next.osdCustomPosition = true;
            if (next.osdMonitor != L"*cursor*") {
                MONITORINFOEXW info{};
                info.cbSize = sizeof(info);
                if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
                    next.osdMonitor = info.szDevice;
            }
            if (SaveSettings(next)) settings = next;
            else {
                PositionOverlay(window, settings, locks, tipTransient);
                RenderCurrentOverlay();
                ShowMessage(nullptr, text.saveError, MB_OK | MB_ICONERROR);
            }
        }
        return TRUE;
    case WM_CAPTURECHANGED:
        dragging = false;
        return TRUE;
    case kPreviewOsd:
        if (wp && lp) {
            previewSettings = *reinterpret_cast<const Settings*>(lp);
            smartTip = true;
            volumeTip = false;
            ShowTip();
        } else {
            HideTip();
            tipTransient = false;
            RefreshPersistentTip();
        }
        return TRUE;
    case WM_INITDIALOG: {
        const auto icon = reinterpret_cast<LPARAM>(LoadImageW(
            instance, MAKEINTRESOURCEW(113), IMAGE_ICON, 0, 0, LR_SHARED | LR_DEFAULTSIZE));
        SendMessageW(dialog, WM_SETICON, ICON_BIG, icon);
        SendMessageW(dialog, WM_SETICON, ICON_SMALL, icon);
        SetWindowLongPtrW(dialog, GWL_EXSTYLE, GetWindowLongPtrW(dialog, GWL_EXSTYLE) | WS_EX_LAYERED);
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(dialog, &paint);
        PaintTip(dialog, dc);
        EndPaint(dialog, &paint);
        return TRUE;
    }
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PRINTCLIENT:
    case WM_PRINT:
        PaintTip(dialog, reinterpret_cast<HDC>(wp));
        return TRUE;
    case WM_CLOSE:
        DestroyWindow(dialog);
        return TRUE;
    case WM_DESTROY:
        CleanupOnShutdown();
        if (bossHotkeyRegistered) UnregisterHotKey(window, 2);
        if (hotkeyRegistered) UnregisterHotKey(window, 1);
        CloseBatteryPanel();
        WTSUnRegisterSessionNotification(window);
        if (hidNotify) { UnregisterDeviceNotification(hidNotify); hidNotify = nullptr; }
        if (bthNotify) { UnregisterDeviceNotification(bthNotify); bthNotify = nullptr; }
        RemoveIndependentTrays();
        RemoveBatteryTray();
        batteryRenderer.reset();
        if (mainTrayAdded) Shell_NotifyIconW(NIM_DELETE, &tray);
        mainTrayAdded = false;
        DestroyDynamicMainIcon();
        if (keyboardHook) { UnhookWindowsHookEx(keyboardHook); keyboardHook = nullptr; }
        if (mouseHook) { UnhookWindowsHookEx(mouseHook); mouseHook = nullptr; }
        for (UINT_PTR timer : {kTimerHold, kTimerFade, kTimerControl, kTimerPoll, kTimerResync,
                               kTimerRefreshLocks, kTimerPhysicalMute, kTimerPrivacyPoll,
                               kTimerDeviceDebounce, kTimerBatteryFollowUp, kTimerTrayPromote,
                               kTimerNotifyQueue, kTimerImePoll, kTimerImeKeyDelay,
                               kTimerBadgePulse, kTimerEnforceLangBar})
            KillTimer(dialog, timer);
        ReleaseGraphics();
        PostQuitMessage(0);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp) >= IDM_BATTERY_FIRST && LOWORD(wp) <= IDM_BATTERY_LAST) {
            const auto found = batteryCommands.find(LOWORD(wp));
            if (found != batteryCommands.end()) {
                if (!settings.batteryAutoLowest && found->second.id == settings.batteryDeviceId)
                    SelectBattery(L"", L"", settings.batteryAlerts, false);
                else
                    SelectBattery(found->second.id, found->second.name, settings.batteryAlerts, false);
            }
            return TRUE;
        }
        switch (LOWORD(wp)) {
        case IDOK: HideTip(); break;
        case IDM_OPTION: OpenSettings(dialog); break;
        case IDM_TOGGLE_BLOCK: { Settings next = settings; next.disableKeys = !next.disableKeys; CommitSettings(dialog, next); break; }
        case IDM_BOSS_TOGGLE: HandleBossToggle(); break;
        case IDM_RESTORE_WINDOWS: privacy.Restore(false); break;
        case IDM_EXIT: DestroyWindow(dialog); break;
        case IDM_ABOUT:
            if (aboutDialog && IsWindow(aboutDialog)) {
                ShowWindow(aboutDialog, SW_SHOWNORMAL);
                SetForegroundWindow(aboutDialog);
            } else {
                // Use nullptr owner so About centers cleanly on screen instead of
                // inheriting the hidden layered OSD window's position or HWND_TOPMOST.
                DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_ABOUT), nullptr, AboutProc, 0);
            }
            break;
        case IDM_LANG_ZH: SwitchLanguage(UiLanguage::SimplifiedChinese); break;
        case IDM_LANG_EN: SwitchLanguage(UiLanguage::English); break;
        case IDM_BATTERY_NONE: SelectBattery(L"", L"", settings.batteryAlerts, false); break;
        case IDM_BATTERY_AUTO: SelectBattery(settings.batteryDeviceId, settings.batteryDeviceName, settings.batteryAlerts, true); break;
        case IDM_BATTERY_REFRESH: batteryMonitor.Refresh(); break;
        case IDM_BATTERY_ALERTS: SelectBattery(settings.batteryDeviceId, settings.batteryDeviceName, !settings.batteryAlerts, settings.batteryAutoLowest); break;
        case IDM_BATTERY_PANEL: OpenBatteryPanel(); break;
        case IDM_BATTERY_PAUSE:
            batteryPaused = !batteryPaused;
            batteryMonitor.Configure(BatteryConfiguration());
            UpdateBatteryPanel(settings, batteryPaused);
            break;
        }
        return TRUE;
    case kTrayMessage:
        if (lp == WM_CONTEXTMENU || lp == WM_RBUTTONDOWN) PopupMenu(dialog);
        else if (lp == WM_LBUTTONUP && wp >= 3 && wp <= 5) {
            const WORD keys[] = {VK_CAPITAL, VK_NUMLOCK, VK_SCROLL};
            INPUT events[2]{};
            for (auto& e : events) {
                e.type = INPUT_KEYBOARD;
                e.ki.wVk = keys[wp - 3];
                if (e.ki.wVk == VK_NUMLOCK) e.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
            }
            events[1].ki.dwFlags |= KEYEVENTF_KEYUP;
            SendInput(2, events, sizeof(INPUT));
        } else if (lp == WM_LBUTTONDBLCLK && wp == 2) OpenBatteryPanel();
        else if (lp == WM_LBUTTONDBLCLK) OpenSettings(dialog);
        return TRUE;
    case kLockChanged: {
        const DWORD vk = static_cast<DWORD>(wp);
        const bool on = (lp & 1) != 0;
        const bool scrollSync = (lp & 2) != 0;
        const bool startupNum = (lp & 4) != 0;
        const unsigned bit = vk == VK_NUMLOCK ? 4u : vk == VK_CAPITAL ? 2u : vk == VK_SCROLL ? 1u : 0u;
        if (!bit) return TRUE;
        locks = on ? (locks | bit) : (locks & ~bit);
        changedKey = vk == VK_CAPITAL ? (on ? 3 : 2)
                   : vk == VK_NUMLOCK ? (on ? 5 : 4) : (on ? 0 : 1);
        if (scrollSync) {
            AddTrayIcon();
        } else {
            volumeTip = false;
            smartTip = false;
            UpdateTray();
            if (!startupNum) PlayLockSound(vk, on);
        }
        if (vk == VK_SCROLL && settings.scrollKey && !scrollSync)
            PostMessageW(window, kSetMute, on, 0);
        return TRUE;
    }
    case kShowCtrlSummary:
        smartTip = true;
        volumeTip = false;
        ShowTip();
        return TRUE;
    case kSyncBlockedNumLock:
        SyncBlockedNumLockFirmware();
        return TRUE;
    case kImeAnchorReady:
        nativeImeBadge.ApplyPendingAnchors();
        return TRUE;
    case kRefreshImeState:
        PollImeStateAndBadge();
        imeRefreshPulses = 2;
        SetTimer(window, kTimerImeKeyDelay, 25, nullptr);
        return TRUE;
    case kRaiseImeBadge:
        nativeImeBadge.RaiseTopmostImmediate();
        badgePulseRemaining = 6;
        SetTimer(window, kTimerBadgePulse, 25, nullptr);
        return TRUE;
    case kShowTip: ShowTip(); return TRUE;
    case kHideTip: HideTip(); return TRUE;
    case kBatteryUpdated: UpdateBatteryDevices(); return TRUE;
    case kRefreshLocks:
        SetTimer(window, kTimerRefreshLocks, 50, nullptr);
        return TRUE;
    case kSetMute:
        if (settings.scrollKey) SetMute(wp != 0);
        return TRUE;
    case kPhysicalMute:
        SetTimer(window, kTimerPhysicalMute, 60, nullptr);
        return TRUE;
    case kQueryFnStatus:
        SetWindowLongPtrW(dialog, DWLP_MSGRESULT, static_cast<LONG_PTR>(fnBlocker.Status()));
        return TRUE;
    case kEnsureCaptureHook:
        Resynchronize(true);
        SetWindowLongPtrW(dialog, DWLP_MSGRESULT, keyboardHook != nullptr);
        return TRUE;
    case kAdjustVolume: {
        if (!settings.volume) return TRUE;
        wheelRemainder += static_cast<short>(wp);
        bool changed = false;
        while (wheelRemainder >= WHEEL_DELTA) {
            changed = StepVolume(true) || changed;
            wheelRemainder -= WHEEL_DELTA;
        }
        while (wheelRemainder <= -WHEEL_DELTA) {
            changed = StepVolume(false) || changed;
            wheelRemainder += WHEEL_DELTA;
        }
        if (changed && settings.display) {
            muteStatus.reset();
            volumeTip = true;
            smartTip = false;
            ShowTip();
        }
        return TRUE;
    }
    }
    return FALSE;
}

HDEVNOTIFY RegisterInterfaceNotify(HWND target, const GUID& guid) {
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = guid;
    return RegisterDeviceNotificationW(target, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
}
}

int Run(HINSTANCE module) {
    instance = module;
    if (auto dpi = reinterpret_cast<BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT)>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"))) {
        dpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
    showSettingsMessage = RegisterWindowMessageW(L"TrayIndicator.ShowSettings");
    mutexHandle = CreateMutexW(nullptr, FALSE, kMutex);
    if (!mutexHandle) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Re-launching an already running instance opens its settings window.
        if (showSettingsMessage) PostMessageW(HWND_BROADCAST, showSettingsMessage, 0, 0);
        CloseHandle(mutexHandle);
        return 0;
    }

    GdiplusGuard gdiplus;
    settings = LoadSettings();
    MigrateLegacyAutoStart(settings);
    text = LoadText(settings.language);
    LoadSkin();
    locks = ReadLocks();
    for (int key = 0; key < static_cast<int>(pressed.size()); ++key)
        pressed[key] = (GetAsyncKeyState(key) & 0x8000) != 0;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&icc);

    window = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_OVERLAY_MAIN), nullptr, MainProc, 0);
    if (!window || !CreateFrame()) {
        if (window) DestroyWindow(window);
        else ReleaseGraphics();
        CloseHandle(mutexHandle);
        return 1;
    }
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    hidNotify = RegisterInterfaceNotify(window, hidGuid);
    bthNotify = RegisterInterfaceNotify(window, kGuidBthPort);

    RecordForegroundIfExternal(GetForegroundWindow());
    promoteBaseline = TrayIconPromoter::CaptureBaseline();
    nativeInputCtrl.RecoverIfNeeded(settings.imeTrayMode && !settings.independentTray);
    nativeImeBadge.Start(window, kImeAnchorReady);
    ConfigureImeFeatures();
    AddTrayIcon(true);
    privacy.Recover();
    SetTimer(window, kTimerPrivacyPoll, 250, nullptr);
    fnBlocker.Configure(settings.disableKeys && settings.blockFn);
    keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, instance, 0);
    mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, instance, 0);
    ConfigurePolling();
    WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);

    bool panelHotkeyOk = true, bossHotkeyOk = true;
    if (!ConfigureHotkeys(settings, panelHotkeyOk, bossHotkeyOk)) {
        const bool en = settings.language == UiLanguage::English;
        EnqueueNotice(L"TrayIndicator",
                      en ? L"A configured hotkey is already in use by another app."
                         : L"已配置的快捷键被其他程序占用，请在设置中更换。",
                      NIIF_WARNING, false);
    }
    ApplyStartupNumLock();
    batteryRenderer.reset(new BatteryIconRenderer(instance));
    batteryMonitor.Configure(BatteryConfiguration());
    batteryMonitor.Start(window, kBatteryUpdated);
    if (settings.scrollKey) SyncScrollMute();
    smartTip = settings.control;
    UpdateTray();

    MSG message{};
    BOOL received = 0;
    while ((received = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!HandleAuxiliaryMessage(message) && !IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    CloseHandle(mutexHandle);
    return received < 0 ? 1 : static_cast<int>(message.wParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    return indicator::Run(instance);
}
