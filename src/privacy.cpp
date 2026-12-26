#define NOMINMAX
#include "privacy.h"
#include "audio.h"
#include "battery.h"
#include "storage.h"
#include "text_util.h"
#include <dwmapi.h>
#include <winver.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

#pragma comment(lib, "version.lib")
#pragma comment(lib, "dwmapi.lib")

namespace indicator {
namespace {
constexpr auto kHiddenProperty = L"TrayIndicator.HiddenWindow";
constexpr ULONGLONG kCancelModeBudgetMs = 80;

std::wstring RecoveryPath() {
    const auto dir = BatteryDataDirectory();
    return dir.empty() ? L"" : dir + L"\\hidden-windows.txt";
}

std::wstring ProcessPath(DWORD pid) {
    auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE;
    CloseHandle(process);
    if (!ok) return {};
    path.resize(size);
    return ToLower(path);
}

std::wstring WindowTitleSafe(HWND window, UINT timeoutMs = 40) {
    if (!window || !IsWindow(window) || IsHungAppWindow(window)) return {};
    wchar_t title[4096]{};
    DWORD_PTR length = 0;
    if (!SendMessageTimeoutW(window, WM_GETTEXT, _countof(title), reinterpret_cast<LPARAM>(title),
                             SMTO_ABORTIFHUNG, timeoutMs, &length)) {
        return {};
    }
    title[_countof(title) - 1] = L'\0';
    return title;
}

bool WindowResponds(HWND window, UINT timeoutMs = 80) {
    if (!window || !IsWindow(window) || IsHungAppWindow(window)) return false;
    DWORD_PTR ignored = 0;
    return SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, timeoutMs, &ignored) != 0;
}

bool IsCloaked(HWND window) {
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

int SafeShowCmd(HWND window) {
    if (IsIconic(window)) return SW_SHOWMINIMIZED;
    if (IsZoomed(window)) return SW_SHOWMAXIMIZED;
    return SW_SHOWNORMAL;
}

DWORD WindowProcess(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    const auto path = ProcessPath(pid);
    if (path.substr(path.find_last_of(L"\\/") + 1) != L"applicationframehost.exe") return pid;
    struct Child { DWORD host, application; };
    Child child{pid, 0};
    EnumChildWindows(window, [](HWND control, LPARAM data) -> BOOL {
        auto& c = *reinterpret_cast<Child*>(data);
        wchar_t name[128]{};
        GetClassNameW(control, name, 128);
        DWORD childPid = 0;
        GetWindowThreadProcessId(control, &childPid);
        if (childPid != c.host && _wcsicmp(name, L"Windows.UI.Core.CoreWindow") == 0) {
            c.application = childPid;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&child));
    return child.application ? child.application : pid;
}

bool Candidate(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsCloaked(window)) return false;
    if (pid == GetCurrentProcessId() || window == GetShellWindow() || window == GetDesktopWindow()) return false;
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return false;
    wchar_t type[128]{};
    GetClassNameW(window, type, 128);
    for (auto name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"NotifyIconOverflowWindow",
                      L"Progman", L"WorkerW", L"#32768"}) {
        if (_wcsicmp(type, name) == 0) return false;
    }
    return true;
}

bool Matches(HWND window, const Settings& settings) {
    const auto pid = WindowProcess(window);
    const auto path = ProcessPath(pid);
    const auto split = path.find_last_of(L"\\/");
    const auto name = path.substr(split == path.npos ? 0 : split + 1);
    for (const auto& rule : settings.bossProcesses) {
        const auto wanted = ToLower(rule);
        if ((wanted.find_first_of(L"\\/") == wanted.npos ? name : path) == wanted) return true;
    }
    if (!settings.bossTitles.empty()) {
        const auto text = ToLower(WindowTitleSafe(window));
        for (const auto& rule : settings.bossTitles) {
            if (!rule.empty() && text.find(ToLower(rule)) != text.npos) return true;
        }
    }
    return false;
}

bool IsSameTree(HWND a, HWND b) {
    if (!a || !b) return false;
    const HWND ra = GetAncestor(a, GA_ROOT);
    const HWND rb = GetAncestor(b, GA_ROOT);
    return ra != nullptr && ra == rb;
}

void SendCancelBounded(HWND hwnd, ULONGLONG deadline) {
    if (!hwnd || !IsWindow(hwnd)) return;
    const ULONGLONG now = GetTickCount64();
    if (now >= deadline) return;
    const UINT timeout = static_cast<UINT>(std::min<ULONGLONG>(35, deadline - now));
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(hwnd, WM_CANCELMODE, 0, 0, SMTO_ABORTIFHUNG, timeout, &ignored);
}

// Inspects foreground, top-level, and child (WebView2/CEF) threads for active
// mouse capture / menu / move-size loops. Attempts bounded WM_CANCELMODE and
// returns false if a stuck modal/capture remains (avoiding desktop mouse freeze).
bool ReleaseWindowInputModes(HWND target, ULONGLONG deadline) {
    if (!target || !IsWindow(target)) return false;
    std::set<DWORD> threads;
    threads.insert(0);
    if (const DWORD tid = GetWindowThreadProcessId(target, nullptr)) threads.insert(tid);
    EnumChildWindows(target, [](HWND child, LPARAM lp) -> BOOL {
        auto* set = reinterpret_cast<std::set<DWORD>*>(lp);
        if (set->size() < 16) {
            if (const DWORD ctid = GetWindowThreadProcessId(child, nullptr)) set->insert(ctid);
        }
        return set->size() < 16;
    }, reinterpret_cast<LPARAM>(&threads));

    auto checkAndCancel = [&](bool cancel) -> bool {
        bool stuck = false;
        for (DWORD tid : threads) {
            GUITHREADINFO gti{sizeof(gti)};
            if (!GetGUIThreadInfo(tid, &gti)) continue;
            for (HWND modeWnd : {gti.hwndCapture, gti.hwndMoveSize, gti.hwndMenuOwner}) {
                if (modeWnd && IsSameTree(modeWnd, target)) {
                    stuck = true;
                    if (cancel) SendCancelBounded(modeWnd, deadline);
                }
            }
        }
        return !stuck;
    };

    if (checkAndCancel(true)) return true;
    SendCancelBounded(target, deadline);
    return checkAndCancel(false);
}

void SendMediaPause() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_MEDIA_PLAY_PAUSE;
    inputs[0].ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_MEDIA_PLAY_PAUSE, MAPVK_VK_TO_VSC));
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

std::vector<BYTE> UserSid(HANDLE process) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> bytes(size);
    const bool valid = size && GetTokenInformation(token, TokenUser, bytes.data(), size, &size);
    CloseHandle(token);
    if (!valid) bytes.clear();
    return bytes;
}

std::wstring ApplicationName(const std::wstring& path, const std::wstring& fallback) {
    DWORD ignored = 0, size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 4 * 1024 * 1024) return fallback;
    std::vector<BYTE> bytes(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, bytes.data())) return fallback;
    struct Language { WORD language, codepage; };
    Language* languages = nullptr;
    UINT count = 0;
    if (!VerQueryValueW(bytes.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&languages), &count)) return fallback;
    for (UINT i = 0; i < count / sizeof(Language); ++i) {
        wchar_t query[128]{};
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\FileDescription",
                   languages[i].language, languages[i].codepage);
        wchar_t* text = nullptr;
        UINT length = 0;
        if (VerQueryValueW(bytes.data(), query, reinterpret_cast<void**>(&text), &length) && length > 1)
            return text;
    }
    return fallback;
}
}

std::vector<UserApplication> EnumerateUserApplications() {
    struct Search {
        DWORD session;
        std::vector<BYTE> sid;
        std::map<std::wstring, UserApplication> apps;
        std::map<DWORD, bool> seen;
    };
    Search search{};
    ProcessIdToSessionId(GetCurrentProcessId(), &search.session);
    search.sid = UserSid(GetCurrentProcess());
    if (search.sid.empty()) return {};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        if (!Candidate(window)) return TRUE;
        const auto title = WindowTitleSafe(window, 25);
        if (title.empty()) return TRUE;
        DWORD pid = WindowProcess(window), session = 0;
        if (s.seen.contains(pid)) return TRUE;
        s.seen[pid] = true;
        if (!ProcessIdToSessionId(pid, &session) || session != s.session) return TRUE;
        auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return TRUE;
        auto sid = UserSid(process);
        CloseHandle(process);
        if (sid.empty() || !EqualSid(reinterpret_cast<TOKEN_USER*>(s.sid.data())->User.Sid,
                                     reinterpret_cast<TOKEN_USER*>(sid.data())->User.Sid)) return TRUE;
        const auto path = ProcessPath(pid);
        if (path.empty()) return TRUE;
        const auto name = path.substr(path.find_last_of(L"\\/") + 1);
        for (auto shell : {L"shellexperiencehost.exe", L"startmenuexperiencehost.exe", L"searchhost.exe",
                           L"searchapp.exe", L"textinputhost.exe", L"lockapp.exe", L"sihost.exe",
                           L"applicationframehost.exe"}) {
            if (name == shell) return TRUE;
        }
        s.apps.try_emplace(path, UserApplication{path, ApplicationName(path, title), pid});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    std::vector<UserApplication> result;
    for (auto& [path, app] : search.apps) result.push_back(std::move(app));
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return result;
}

bool WindowPrivacy::Same(const Entry& entry) {
    if (!entry.window || !IsWindow(entry.window)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(entry.window, &pid);
    return pid == entry.pid &&
           reinterpret_cast<ULONG_PTR>(GetPropW(entry.window, kHiddenProperty)) == entry.tag;
}

bool WindowPrivacy::Save() const {
    const auto path = RecoveryPath();
    if (path.empty()) return false;
    if (hidden_.empty()) {
        return DeleteFileW(path.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    const auto dir = BatteryDataDirectory();
    if (!EnsureDirectory(dir)) return false;
    std::string data = "TrayIndicator hidden windows v1\n";
    char row[128]{};
    for (const auto& entry : hidden_) {
        std::snprintf(row, sizeof(row), "%llu %lu %d %lu\n",
                      static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(entry.window)),
                      static_cast<unsigned long>(entry.pid), entry.show, static_cast<unsigned long>(entry.tag));
        data += row;
    }
    return AtomicWriteBytes(path, data);
}

void WindowPrivacy::RestoreAudioIfNeeded() {
    if (!mutedByUs_) return;
    mutedByUs_ = false;
    if (!wasMutedBefore_) SetMute(false);
}

bool WindowPrivacy::Toggle(const Settings& settings) {
    captureSkipped_ = false;
    Poll();
    if (!hidden_.empty()) {
        Restore(false);
        return true;
    }
    std::vector<HWND> targets;
    if (settings.bossForeground) {
        auto fg = GetAncestor(GetForegroundWindow(), GA_ROOT);
        if (Candidate(fg)) targets.push_back(fg);
    }
    struct Search { const Settings& settings; std::vector<HWND>& targets; };
    Search search{settings, targets};
    if (!settings.bossProcesses.empty() || !settings.bossTitles.empty()) {
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(data);
            if (Candidate(window) && Matches(window, s.settings)) s.targets.push_back(window);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));
    }
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());

    const DWORD tag = (GetTickCount() ^ GetCurrentProcessId()) | 1;
    const ULONGLONG deadline = GetTickCount64() + kCancelModeBudgetMs;
    for (auto target : targets) {
        if (!ReleaseWindowInputModes(target, deadline)) {
            captureSkipped_ = true;
            continue;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        const int showCmd = SafeShowCmd(target);
        if (!SetPropW(target, kHiddenProperty, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(tag))))
            continue;
        hidden_.push_back({target, pid, showCmd, tag});
    }
    if (hidden_.empty()) return true;
    if (!Save()) {
        for (const auto& entry : hidden_) {
            if (Same(entry)) RemovePropW(entry.window, kHiddenProperty);
        }
        hidden_.clear();
        return false;
    }
    for (const auto& entry : hidden_) {
        if (Same(entry)) ShowWindowAsync(entry.window, SW_HIDE);
    }
    if (settings.bossPauseMedia) SendMediaPause();
    if (settings.bossMute) {
        bool alreadyMuted = false;
        const bool readOk = ReadMute(alreadyMuted);
        if (SetMute(true)) {
            wasMutedBefore_ = readOk && alreadyMuted;
            mutedByUs_ = true;
        }
    }
    restoring_ = false;
    return true;
}

void WindowPrivacy::Restore(bool waitForExit) {
    restoring_ = true;
    HWND lastNormal = nullptr;
    for (const auto& entry : hidden_) {
        if (!Same(entry)) continue;
        const int show = (entry.show == SW_SHOWMINIMIZED || entry.show == SW_MINIMIZE)
            ? SW_SHOWMINNOACTIVE
            : (entry.show == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWNOACTIVATE);
        ShowWindowAsync(entry.window, show);
        if (entry.show == SW_SHOWMAXIMIZED || entry.show == SW_SHOWNORMAL) {
            lastNormal = entry.window;
        }
    }
    if (waitForExit && !hidden_.empty()) {
        for (int attempt = 0; attempt < 15; ++attempt) {
            Poll();
            if (hidden_.empty()) break;
            Sleep(10);
        }
    } else {
        Poll();
        if (lastNormal && IsWindowVisible(lastNormal) && WindowResponds(lastNormal, 60)) {
            SetForegroundWindow(lastNormal);
        }
    }
    RestoreAudioIfNeeded();
}

void WindowPrivacy::Poll() {
    const auto before = hidden_.size();
    std::erase_if(hidden_, [&](const Entry& entry) {
        if (!Same(entry)) return true;
        if (restoring_ && IsWindowVisible(entry.window)) {
            RemovePropW(entry.window, kHiddenProperty);
            return true;
        }
        return false;
    });
    if (hidden_.size() != before) Save();
    if (hidden_.empty()) restoring_ = false;
}

void WindowPrivacy::Recover() {
    const auto path = RecoveryPath();
    if (path.empty()) return;
    std::string raw;
    if (!ReadFileBytes(path, raw, 256 * 1024)) return;
    const auto nl = raw.find('\n');
    if (nl == raw.npos) return;
    std::string header = raw.substr(0, nl);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    if (header != "TrayIndicator hidden windows v1") return;
    size_t pos = nl + 1;
    while (hidden_.size() < 256 && pos < raw.size()) {
        const auto end = raw.find('\n', pos);
        const auto line = raw.substr(pos, end == raw.npos ? raw.size() - pos : end - pos);
        pos = end == raw.npos ? raw.size() : end + 1;
        unsigned long long winVal = 0;
        unsigned long pidVal = 0, tagVal = 0;
        int show = 0;
        if (sscanf_s(line.c_str(), "%llu %lu %d %lu", &winVal, &pidVal, &show, &tagVal) == 4) {
            Entry entry{reinterpret_cast<HWND>(static_cast<ULONG_PTR>(winVal)),
                        static_cast<DWORD>(pidVal), show, static_cast<DWORD>(tagVal)};
            if (Same(entry)) hidden_.push_back(entry);
        }
    }
    if (hidden_.empty()) DeleteFileW(path.c_str());
    else Restore(false);
}
}
