#pragma once
#include "config.h"
#include <windows.h>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace indicator {

enum class ImeVisualState {
    CapsOn,
    Chinese,
    EnglishIme,
    EnglishLayout,
    Japanese,
    Korean,
};

struct ImeSnapshot {
    ImeVisualState state = ImeVisualState::EnglishLayout;
    bool capsOn = false;
    bool hasIme = false;
    LANGID langId = 0;
    std::wstring label = L"EN";

    bool operator==(const ImeSnapshot&) const = default;
};

struct NativeImeAnchor {
    HWND taskbar = nullptr;
    RECT rect{};
    UINT dpi = 96;

    bool operator==(const NativeImeAnchor& other) const {
        return taskbar == other.taskbar &&
               rect.left == other.rect.left &&
               rect.top == other.rect.top &&
               rect.right == other.rect.right &&
               rect.bottom == other.rect.bottom &&
               dpi == other.dpi;
    }
};

// Classifies a Win11 SystemTrayIcon UIA element.
// Returns: 2 = exact input mode indicator (e.g. "托盘输入指示器" / "Tray Input Indicator"),
//          1 = fallback keyboard/language switcher button,
//          0 = not an input indicator (network, volume, clock, hidden icons, etc.).
int ScoreTaskbarInputElement(const std::wstring& className, const std::wstring& name);

// Queries the foreground window's keyboard layout and IME native/alphanumeric state.
// Preserves `fallback` when focus is on the taskbar or TrayIndicator's own windows.
ImeSnapshot QueryForegroundImeState(bool capsOn, const ImeSnapshot* fallback, UiLanguage uiLang);

// Renders a crisp 1:1 native-DPI 32-bit PARGB tray icon matching Win11 native taskbar typography.
HICON RenderImeTrayIcon(const ImeSnapshot& snap, bool darkTaskbar, const std::wstring& activeColor);

// Builds a human-readable tooltip for the tri-state tray icon.
std::wstring FormatImeTrayTooltip(const ImeSnapshot& snap, unsigned locks, UiLanguage uiLang);

// Finds visible native taskbar input indicator anchors across all monitors (Win11 UIA + Win10 fallback).
std::vector<NativeImeAnchor> FindNativeImeAnchors();

// Safely hides and restores the native Windows 11 taskbar input indicator using official
// SystemParametersInfo(SPI_SETSYSTEMLANGUAGEBAR) + ITfLangBarMgr::ShowFloating(TF_SFT_HIDDEN).
// Persists the original state to disk so unexpected exits still recover cleanly.
class NativeInputIndicatorController {
public:
    NativeInputIndicatorController() = default;
    ~NativeInputIndicatorController() { Restore(); }

    NativeInputIndicatorController(const NativeInputIndicatorController&) = delete;
    NativeInputIndicatorController& operator=(const NativeInputIndicatorController&) = delete;

    // Non-blocking: performs the slow SystemParametersInfoW(SPI_SETSYSTEMLANGUAGEBAR)
    // broadcast on a background thread so WH_KEYBOARD_LL on the UI thread never times out.
    void SetHiddenAsync(bool hide);
    void EnforceHiddenIfManaged();
    void RecoverIfNeeded(bool keepHidden);
    void Restore();
    bool IsManagedHidden() const { return desiredHidden_; }

private:
    void ApplyHiddenSync(bool hide);
    void JoinPendingWorker();
    bool LoadBackup(BOOL& legacyBar, DWORD& langBarStatus, bool& hasShowStatus, DWORD& showStatus) const;
    void SaveBackup(BOOL legacyBar, DWORD langBarStatus, bool hasShowStatus, DWORD showStatus) const;
    void ClearBackup() const;
    static std::wstring BackupPath();

    std::mutex mutex_;
    std::thread worker_;
    bool workerRunning_ = false;
    bool hasPending_ = false;
    bool desiredHidden_ = false;
    bool hidden_ = false;
    bool hasBackup_ = false;
    BOOL origLegacyLangBar_ = FALSE;
    DWORD origLangBarStatus_ = 0;
    bool origHasShowStatus_ = false;
    DWORD origShowStatus_ = 0;
};

// Manages click-through layered CapsLock cover overlay(s) seamlessly replacing the glyph
// on top of the native taskbar input indicator(s) while CapsLock is ON.
class NativeImeBadge {
public:
    NativeImeBadge() = default;
    ~NativeImeBadge();

    NativeImeBadge(const NativeImeBadge&) = delete;
    NativeImeBadge& operator=(const NativeImeBadge&) = delete;

    void Start(HWND owner, UINT anchorReadyMsg);
    void Stop();

    void Configure(bool enabled, int style, const std::wstring& activeColor);
    void SetCapsState(bool capsOn);
    void RequestAnchorRefresh();
    void ApplyPendingAnchors();
    void RaiseTopmostImmediate();
    void EnsureTopmostAndVisibility();

    bool Active() const { return enabled_ && capsOn_; }

private:
    struct BadgeWindow {
        HWND hwnd = nullptr;
        HWND taskbar = nullptr;
        RECT anchorRect{};
        RECT coverRect{};
        UINT dpi = 96;
        bool visible = false;
        bool needsRender = true;
        bool lastDark = false;
        bool lastHovered = false;
        bool hasSampledBg = false;
        COLORREF cachedTopBg = RGB(235, 235, 235);
        COLORREF cachedBotBg = RGB(235, 235, 235);
    };

    void WorkerLoop();
    void DestroyBadges();
    void SyncBadges();
    void RenderBadge(BadgeWindow& badge);
    static RECT ComputeCoverRect(const RECT& anchorRect, UINT dpi);
    static bool IsMonitorFullscreen(HWND taskbar);
    static LRESULT CALLBACK BadgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    HWND owner_ = nullptr;
    UINT anchorReadyMsg_ = 0;
    bool enabled_ = false;
    bool capsOn_ = false;
    int style_ = 0;
    std::wstring activeColor_ = L"Monochrome";

    std::mutex mutex_;
    std::vector<NativeImeAnchor> pendingAnchors_;
    bool anchorsDirty_ = false;
    bool forcePublish_ = false;
    bool workerActive_ = false;
    bool workerCapsOn_ = false;

    HANDLE wakeEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::thread worker_;
    std::vector<BadgeWindow> badges_;
    bool classRegistered_ = false;
};

} // namespace indicator
