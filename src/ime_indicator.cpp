#define NOMINMAX
#include "ime_indicator.h"
#include "advanced_ui.h"
#include "battery.h"
#include "com_support.h"
#include "icon_render.h"
#include "storage.h"
#include "text_util.h"
#include <gdiplus.h>
#include <imm.h>
#include <msctf.h>
#include <oleauto.h>
#include <shellapi.h>
#include <uiautomation.h>
#include <algorithm>
#include <cmath>
#include <cwctype>

#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace indicator {
namespace {

constexpr wchar_t kBadgeClassName[] = L"TrayIndicator.ImeCapsBadge";
constexpr UINT kSpiGetSystemLanguageBar = 0x1050;
constexpr UINT kSpiSetSystemLanguageBar = 0x1051;
constexpr wchar_t kLangBarRegPath[] = L"Software\\Microsoft\\CTF\\LangBar";

using CreateLangBarMgrFn = HRESULT(WINAPI*)(ITfLangBarMgr**);

bool ReadLangBarShowStatus(bool& outExists, DWORD& outValue) {
    outExists = false;
    outValue = 0;
    DWORD type = 0, val = 0, cb = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, kLangBarRegPath, L"ShowStatus", RRF_RT_REG_DWORD,
                     &type, &val, &cb) == ERROR_SUCCESS && type == REG_DWORD) {
        outExists = true;
        outValue = val;
        return true;
    }
    return false;
}

void WriteLangBarShowStatus(bool set, DWORD value) {
    HKEY key = nullptr;
    if (set) {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kLangBarRegPath, 0, nullptr, 0, KEY_SET_VALUE,
                            nullptr, &key, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(key, L"ShowStatus", 0, REG_DWORD,
                           reinterpret_cast<const BYTE*>(&value), sizeof(value));
            RegCloseKey(key);
        }
    } else if (RegOpenKeyExW(HKEY_CURRENT_USER, kLangBarRegPath, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, L"ShowStatus");
        RegCloseKey(key);
    }
}

HICON LoadNativeChsImeIcon(int resourceId, int size) {
    wchar_t sysDir[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sysDir, _countof(sysDir));
    if (!n || n >= _countof(sysDir)) return nullptr;
    const std::wstring path = std::wstring(sysDir, n) + L"\\InputMethod\\CHS\\ChsIME.exe";
    HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!mod) return nullptr;
    HICON icon = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(resourceId),
                                               IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    FreeLibrary(mod);
    return icon;
}

bool IsColorPlausibleForTaskbar(COLORREF c, bool darkTaskbar) {
    const int lum = (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
    return darkTaskbar ? (lum <= 140) : (lum >= 120);
}

// Notifies only taskbar windows to refresh the native input indicator without
// broadcasting SPIF_SENDCHANGE across all desktop windows (which freezes IME/TSF
// input in foreground apps for ~3-4 seconds while ctfmon rebuilds language bars).
void NotifyTaskbarsLanguageBarChanged() {
    if (HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        PostMessageW(tb, WM_SETTINGCHANGE, kSpiSetSystemLanguageBar, 0);
    }
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        wchar_t cls[48]{};
        if (GetClassNameW(hwnd, cls, _countof(cls)) && _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
            PostMessageW(hwnd, WM_SETTINGCHANGE, kSpiSetSystemLanguageBar, 0);
        }
        return TRUE;
    }, 0);
}

bool GetLangBarStatus(DWORD& outStatus) {
    ComApartment com;
    HMODULE msctf = LoadLibraryW(L"msctf.dll");
    if (!msctf) return false;
    auto createMgr = reinterpret_cast<CreateLangBarMgrFn>(GetProcAddress(msctf, "TF_CreateLangBarMgr"));
    bool ok = false;
    if (createMgr) {
        ComPointer<ITfLangBarMgr> mgr;
        if (SUCCEEDED(createMgr(mgr.put())) && mgr) {
            ok = SUCCEEDED(mgr->GetShowFloatingStatus(&outStatus));
        }
    }
    FreeLibrary(msctf);
    return ok;
}

bool SetLangBarStatus(DWORD status) {
    ComApartment com;
    HMODULE msctf = LoadLibraryW(L"msctf.dll");
    if (!msctf) return false;
    auto createMgr = reinterpret_cast<CreateLangBarMgrFn>(GetProcAddress(msctf, "TF_CreateLangBarMgr"));
    bool ok = false;
    if (createMgr) {
        ComPointer<ITfLangBarMgr> mgr;
        if (SUCCEEDED(createMgr(mgr.put())) && mgr) {
            ok = SUCCEEDED(mgr->ShowFloating(status));
        }
    }
    FreeLibrary(msctf);
    return ok;
}

bool ContainsAny(const std::wstring& haystack, std::initializer_list<const wchar_t*> needles) {
    for (const wchar_t* n : needles) {
        if (haystack.find(n) != std::wstring::npos) return true;
    }
    return false;
}

bool ShouldKeepFallbackWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return true;
    wchar_t cls[96]{};
    if (!GetClassNameW(hwnd, cls, _countof(cls))) return false;
    return _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0 ||
           _wcsicmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           _wcsicmp(cls, L"Progman") == 0 ||
           _wcsicmp(cls, L"WorkerW") == 0;
}

bool SystemHasPureEnglishLayout() {
    const int count = GetKeyboardLayoutList(0, nullptr);
    if (count <= 0) return false;
    std::vector<HKL> list(static_cast<size_t>(count));
    const int got = GetKeyboardLayoutList(count, list.data());
    for (int i = 0; i < got; ++i) {
        const LANGID lid = static_cast<LANGID>(reinterpret_cast<ULONG_PTR>(list[static_cast<size_t>(i)]) & 0xFFFFu);
        const WORD primary = PRIMARYLANGID(lid);
        if (primary != LANG_CHINESE && primary != LANG_JAPANESE && primary != LANG_KOREAN) {
            return true;
        }
    }
    return false;
}

ImeVisualState DefaultNonCapsState() {
    HKL hkl = GetKeyboardLayout(0);
    const LANGID lid = static_cast<LANGID>(reinterpret_cast<ULONG_PTR>(hkl) & 0xFFFFu);
    const WORD primary = PRIMARYLANGID(lid);
    if (primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN || !SystemHasPureEnglishLayout()) {
        return ImeVisualState::EnglishIme;
    }
    return ImeVisualState::EnglishLayout;
}

// Draws a glyph using its exact typographic ink bounding box (removing unused ascent/descent padding)
// so 'A' matches the exact pixel height (14px at 96 DPI) and 1px thin stroke weight of native Win11 中 / 英 icons.
void DrawExactHeightGlyph(Gdiplus::Graphics& g, const wchar_t* text, const wchar_t* fontName,
                          float targetHeight, float canvasW, float canvasH, const Gdiplus::Color& ink) {
    Gdiplus::FontFamily family(fontName);
    if (!family.IsAvailable()) {
        // Graceful fallback if Semilight/Light face is unavailable on an older SKU.
        Gdiplus::FontFamily fallback(L"Segoe UI");
        if (!fallback.IsAvailable()) return;
        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);
        constexpr float kRefEm = 64.0f;
        Gdiplus::GraphicsPath path;
        path.AddString(text, -1, &fallback, Gdiplus::FontStyleRegular, kRefEm, Gdiplus::PointF(0.0f, 0.0f), &fmt);
        Gdiplus::RectF bounds{};
        path.GetBounds(&bounds);
        if (bounds.Width <= 0.01f || bounds.Height <= 0.01f) return;
        const float sc = std::min(targetHeight / bounds.Height, (canvasW * 0.88f) / bounds.Width);
        Gdiplus::Matrix mtx;
        mtx.Translate((canvasW - bounds.Width * sc) * 0.5f - bounds.X * sc,
                      (canvasH - bounds.Height * sc) * 0.5f - bounds.Y * sc);
        mtx.Scale(sc, sc);
        path.Transform(&mtx);
        Gdiplus::SolidBrush brush(ink);
        g.FillPath(&brush, &path);
        return;
    }
    Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);

    // Build path at a large reference size for accurate geometric bounds, then scale cleanly to targetHeight.
    constexpr float kRefEm = 64.0f;
    Gdiplus::GraphicsPath path;
    path.AddString(text, -1, &family, Gdiplus::FontStyleRegular, kRefEm, Gdiplus::PointF(0.0f, 0.0f), &fmt);
    Gdiplus::RectF bounds{};
    path.GetBounds(&bounds);
    if (bounds.Width <= 0.01f || bounds.Height <= 0.01f) return;

    const float maxW = canvasW * 0.88f;
    const float scaleH = targetHeight / bounds.Height;
    const float scaleW = maxW / bounds.Width;
    const float sc = std::min(scaleH, scaleW);
    const float drawnW = bounds.Width * sc;
    const float drawnH = bounds.Height * sc;
    const float tx = (canvasW - drawnW) * 0.5f - bounds.X * sc;
    const float ty = (canvasH - drawnH) * 0.5f - bounds.Y * sc;

    Gdiplus::Matrix mtx;
    mtx.Translate(tx, ty);
    mtx.Scale(sc, sc);
    path.Transform(&mtx);

    Gdiplus::SolidBrush brush(ink);
    g.FillPath(&brush, &path);
}

HWND ResolveFocusedTargetWindow(HWND fg, DWORD& outTid) {
    outTid = GetWindowThreadProcessId(fg, nullptr);
    HWND target = fg;

    // UWP apps host their real input window inside an ApplicationFrameWindow child.
    wchar_t cls[64]{};
    if (GetClassNameW(fg, cls, _countof(cls)) && _wcsicmp(cls, L"ApplicationFrameWindow") == 0) {
        struct ChildSearch { HWND found = nullptr; };
        ChildSearch search{};
        EnumChildWindows(fg, [](HWND child, LPARAM lp) -> BOOL {
            wchar_t c[64]{};
            if (GetClassNameW(child, c, _countof(c)) && _wcsicmp(c, L"Windows.UI.Core.CoreWindow") == 0) {
                reinterpret_cast<ChildSearch*>(lp)->found = child;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));
        if (search.found) {
            target = search.found;
            outTid = GetWindowThreadProcessId(target, nullptr);
        }
    }

    GUITHREADINFO gti{};
    gti.cbSize = sizeof(gti);
    if (outTid && GetGUIThreadInfo(outTid, &gti) && gti.hwndFocus && IsWindow(gti.hwndFocus)) {
        target = gti.hwndFocus;
        const DWORD focusTid = GetWindowThreadProcessId(target, nullptr);
        if (focusTid) outTid = focusTid;
    }
    return target;
}

bool QueryImeConversion(HWND target, HWND fallbackHwnd, bool& outOpen, DWORD& outConversion) {
    HWND imeWnd = ImmGetDefaultIMEWnd(target);
    if (!imeWnd && fallbackHwnd && fallbackHwnd != target) imeWnd = ImmGetDefaultIMEWnd(fallbackHwnd);
    if (!imeWnd) return false;
    constexpr WPARAM kImcGetConversionMode = 0x0001;
    constexpr WPARAM kImcGetOpenStatus = 0x0005;
    DWORD_PTR openRes = 0;
    DWORD_PTR convRes = 0;
    const LRESULT okOpen = SendMessageTimeoutW(
        imeWnd, WM_IME_CONTROL, kImcGetOpenStatus, 0,
        SMTO_ABORTIFHUNG | SMTO_NORMAL, 60, &openRes);
    if (!okOpen) return false;
    outOpen = openRes != 0;
    const LRESULT okConv = SendMessageTimeoutW(
        imeWnd, WM_IME_CONTROL, kImcGetConversionMode, 0,
        SMTO_ABORTIFHUNG | SMTO_NORMAL, 60, &convRes);
    outConversion = okConv ? static_cast<DWORD>(convRes) : 0;
    return true;
}

// Converts a 32-bit premultiplied DIB directly into an HICON at 1:1 native pixel resolution.
HICON CreateIconFromPargbBitmap(Gdiplus::Bitmap& bmp) {
    const int size = static_cast<int>(bmp.GetWidth());
    if (size <= 0 || static_cast<int>(bmp.GetHeight()) != size) return nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!color || !pixels) {
        if (color) DeleteObject(color);
        return nullptr;
    }
    Gdiplus::Rect rect(0, 0, size, size);
    Gdiplus::BitmapData data{};
    if (bmp.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &data) != Gdiplus::Ok) {
        DeleteObject(color);
        return nullptr;
    }
    for (int y = 0; y < size; ++y) {
        CopyMemory(static_cast<BYTE*>(pixels) + y * size * 4,
                   static_cast<BYTE*>(data.Scan0) + y * data.Stride,
                   static_cast<size_t>(size) * 4u);
    }
    bmp.UnlockBits(&data);

    std::vector<BYTE> maskBytes(static_cast<size_t>((size + 31) / 32) * 4u * static_cast<size_t>(size), 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, maskBytes.data());
    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = color;
    iconInfo.hbmMask = mask;
    HICON result = mask ? CreateIconIndirect(&iconInfo) : nullptr;
    if (mask) DeleteObject(mask);
    DeleteObject(color);
    return result;
}

bool IsTaskbarVisibleOnScreen(HWND taskbar) {
    if (!taskbar || !IsWindow(taskbar) || !IsWindowVisible(taskbar)) return false;
    RECT wr{};
    if (!GetWindowRect(taskbar, &wr) || wr.right <= wr.left || wr.bottom <= wr.top) return false;
    HMONITOR mon = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return true;
    RECT inter{};
    if (!IntersectRect(&inter, &wr, &mi.rcMonitor)) return false;
    return (inter.right - inter.left) >= 16 && (inter.bottom - inter.top) >= 16;
}

bool FindInputAnchorWithUia(IUIAutomation* uia, HWND taskbar, RECT& outRect) {
    if (!uia || !taskbar) return false;
    ComPointer<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(taskbar, root.put())) || !root) return false;

    VARIANT propVal{};
    propVal.vt = VT_BSTR;
    propVal.bstrVal = SysAllocString(L"SystemTrayIcon");
    if (!propVal.bstrVal) return false;

    ComPointer<IUIAutomationCondition> cond;
    const HRESULT hrCond = uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, propVal, cond.put());
    VariantClear(&propVal);
    if (FAILED(hrCond) || !cond) return false;

    ComPointer<IUIAutomationElementArray> items;
    if (FAILED(root->FindAll(TreeScope_Descendants, cond.operator->(), items.put())) || !items) return false;

    int count = 0;
    if (FAILED(items->get_Length(&count)) || count <= 0) return false;

    int bestScore = 0;
    RECT bestRect{};
    for (int i = 0; i < count; ++i) {
        ComPointer<IUIAutomationElement> el;
        if (FAILED(items->GetElement(i, el.put())) || !el) continue;

        BSTR nameBstr = nullptr;
        BSTR clsBstr = nullptr;
        el->get_CurrentName(&nameBstr);
        el->get_CurrentClassName(&clsBstr);
        const std::wstring name = nameBstr ? std::wstring(nameBstr, SysStringLen(nameBstr)) : L"";
        const std::wstring cls = clsBstr ? std::wstring(clsBstr, SysStringLen(clsBstr)) : L"";
        if (nameBstr) SysFreeString(nameBstr);
        if (clsBstr) SysFreeString(clsBstr);

        const int score = ScoreTaskbarInputElement(cls, name);
        if (score <= bestScore) continue;

        RECT r{};
        if (FAILED(el->get_CurrentBoundingRectangle(&r))) continue;
        if (r.right - r.left < 12 || r.bottom - r.top < 12) continue;
        bestScore = score;
        bestRect = r;
        if (bestScore >= 2) break;
    }
    if (bestScore > 0) {
        outRect = bestRect;
        return true;
    }
    return false;
}

bool FindInputAnchorWin10Fallback(HWND taskbar, RECT& outRect) {
    HWND notify = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
    if (!notify) return false;
    HWND input = FindWindowExW(notify, nullptr, L"TrayInputIndicatorWClass", nullptr);
    if (!input || !IsWindowVisible(input)) return false;
    RECT r{};
    if (!GetWindowRect(input, &r) || r.right - r.left < 12 || r.bottom - r.top < 12) return false;
    outRect = r;
    return true;
}

std::vector<NativeImeAnchor> CollectAnchors(IUIAutomation* uia) {
    std::vector<HWND> taskbars;
    if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) taskbars.push_back(primary);
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        wchar_t cls[48]{};
        if (GetClassNameW(hwnd, cls, _countof(cls)) && _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
            reinterpret_cast<std::vector<HWND>*>(lp)->push_back(hwnd);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&taskbars));

    std::vector<NativeImeAnchor> result;
    for (HWND tb : taskbars) {
        if (!IsTaskbarVisibleOnScreen(tb)) continue;
        RECT r{};
        if (FindInputAnchorWithUia(uia, tb, r) || FindInputAnchorWin10Fallback(tb, r)) {
            RECT tbRect{};
            if (GetWindowRect(tb, &tbRect)) {
                RECT clipped{};
                if (!IntersectRect(&clipped, &r, &tbRect) ||
                    (clipped.right - clipped.left) < 12 || (clipped.bottom - clipped.top) < 12) {
                    continue;
                }
            }
            const UINT dpi = GetDpiForWindow(tb);
            result.push_back({tb, r, dpi ? dpi : 96u});
        }
    }
    return result;
}

// Samples a horizontal row of screen pixels at screen coordinate (x, y) into outBgr (w * 3 bytes).
bool SampleScreenRow(HDC screen, int x, int y, int w, std::vector<COLORREF>& outRow) {
    outRow.clear();
    if (!screen || w <= 0) return false;
    HDC mem = CreateCompatibleDC(screen);
    if (!mem) return false;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -1;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        if (BitBlt(mem, 0, 0, w, 1, screen, x, y, SRCCOPY)) {
            outRow.resize(static_cast<size_t>(w));
            const auto* px = static_cast<const BYTE*>(bits);
            for (int i = 0; i < w; ++i) {
                outRow[static_cast<size_t>(i)] = RGB(px[i * 4 + 2], px[i * 4 + 1], px[i * 4]);
            }
            ok = true;
        }
        SelectObject(mem, old);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    return ok;
}

} // namespace

int ScoreTaskbarInputElement(const std::wstring& className, const std::wstring& name) {
    if (name.empty()) return 0;
    const auto lowerName = ToLower(name);
    const auto lowerCls = ToLower(className);

    if (ContainsAny(lowerCls, {L"omnibutton", L"accentbutton", L"showdesktop", L"chevron"})) return 0;
    if (ContainsAny(lowerName, {
            L"显示隐藏的图标", L"show hidden icons",
            L"显示桌面", L"show desktop",
            L"时钟", L"clock",
            L"网络", L"network", L"internet", L"wi-fi", L"ethernet", L"以太网",
            L"音量", L"volume", L"扬声器", L"speaker", L"音频", L"audio", L"耳机", L"headphone",
            L"电池", L"battery", L"电源", L"power",
            L"通知", L"notification", L"快速设置", L"quick settings",
            L"小组件", L"widgets", L"天气", L"weather", L"copilot",
            L"触摸键盘", L"touch keyboard", L"虚拟触摸板", L"virtual touchpad",
            L"pen menu", L"笔菜单"})) {
        return 0;
    }

    if (ContainsAny(lowerName, {
            L"托盘输入指示器", L"输入指示器", L"tray input indicator", L"input indicator",
            L"中文模式", L"英语模式", L"英文模式", L"chinese mode", L"english mode",
            L"日文模式", L"韩文模式", L"hiragana", L"katakana", L"hangul", L"alphanumeric"})) {
        return 2;
    }

    if ((lowerCls.empty() || lowerCls.find(L"normalbutton") != std::wstring::npos) &&
        ContainsAny(lowerName, {
            L"键盘", L"keyboard", L"输入法", L"ime", L"拼音", L"pinyin", L"五笔", L"wubi",
            L"中文", L"chinese", L"英语", L"english", L"日语", L"日文", L"japanese",
            L"韩语", L"韩文", L"korean", L"语言", L"language", L"eng", L"chs", L"cht"})) {
        return 1;
    }

    return 0;
}

ImeSnapshot QueryForegroundImeState(bool capsOn, const ImeSnapshot* fallback, UiLanguage uiLang) {
    ImeSnapshot snap;
    const bool hasValidFallback = fallback && fallback->langId != 0;
    if (hasValidFallback) {
        snap = *fallback;
    } else {
        snap.state = DefaultNonCapsState();
        snap.hasIme = (snap.state == ImeVisualState::EnglishIme);
    }
    snap.capsOn = capsOn;

    HWND fg = GetForegroundWindow();
    if (!ShouldKeepFallbackWindow(fg)) {
        DWORD tid = 0;
        HWND target = ResolveFocusedTargetWindow(fg, tid);
        HKL hkl = tid ? GetKeyboardLayout(tid) : nullptr;
        const LANGID langId = static_cast<LANGID>(reinterpret_cast<ULONG_PTR>(hkl) & 0xFFFFu);
        // When UIPI or transient focus returns hkl==0, preserve the last known input state instead of flashing EN.
        if (langId != 0) {
            const WORD primary = PRIMARYLANGID(langId);
            snap.langId = langId;
            snap.hasIme = (primary == LANG_CHINESE || primary == LANG_JAPANESE || primary == LANG_KOREAN);

            if (snap.hasIme) {
                bool open = false;
                DWORD conv = 0;
                if (QueryImeConversion(target, fg, open, conv)) {
                    const bool native = open && ((conv & IME_CMODE_NATIVE) != 0);
                    if (native) {
                        snap.state = primary == LANG_CHINESE ? ImeVisualState::Chinese
                                   : primary == LANG_JAPANESE ? ImeVisualState::Japanese
                                                              : ImeVisualState::Korean;
                    } else {
                        snap.state = ImeVisualState::EnglishIme;
                    }
                } else if (!hasValidFallback || snap.state == ImeVisualState::CapsOn ||
                           snap.state == ImeVisualState::EnglishLayout) {
                    snap.state = ImeVisualState::EnglishIme;
                }
            } else if (SystemHasPureEnglishLayout()) {
                snap.state = ImeVisualState::EnglishLayout;
            } else {
                snap.state = ImeVisualState::EnglishIme;
            }
        }
    }

    if (capsOn) {
        snap.state = ImeVisualState::CapsOn;
        snap.label = L"A";
        return snap;
    }

    if (snap.state == ImeVisualState::CapsOn) {
        snap.state = DefaultNonCapsState();
    }

    switch (snap.state) {
    case ImeVisualState::Chinese:
        snap.label = L"中";
        break;
    case ImeVisualState::Japanese:
        snap.label = L"あ";
        break;
    case ImeVisualState::Korean:
        snap.label = L"한";
        break;
    case ImeVisualState::EnglishIme:
        snap.label = (uiLang == UiLanguage::English) ? L"EN" : L"英";
        break;
    case ImeVisualState::EnglishLayout:
    default:
        snap.state = ImeVisualState::EnglishLayout;
        snap.label = L"EN";
        break;
    }
    return snap;
}

// Renders a crisp 1:1 native-DPI monochrome tray icon matching Windows 11 native input icons.
// Uses Windows' own ChsIME.exe icon resources (41/42 = 中, 43/44 = 英) for pixel-exact fidelity.
HICON RenderImeTrayIcon(const ImeSnapshot& snap, bool darkTaskbar, const std::wstring& activeColor) {
    (void)activeColor;
    const int size = TrayIconSize();

    // Load exact system-native ChsIME icons for 中 / 英 so font, weight, and size match Win11 100%.
    if (snap.state == ImeVisualState::Chinese) {
        if (HICON nativeIcon = LoadNativeChsImeIcon(darkTaskbar ? 42 : 41, size)) return nativeIcon;
    } else if (snap.state == ImeVisualState::EnglishIme && snap.label == L"英") {
        if (HICON nativeIcon = LoadNativeChsImeIcon(darkTaskbar ? 44 : 43, size)) return nativeIcon;
    }

    Gdiplus::Bitmap canvas(size, size, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&canvas);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const float s = static_cast<float>(size);

        // Strictly monochrome matching native Win11 taskbar icons (no distracting colors).
        const Gdiplus::Color ink = darkTaskbar
            ? Gdiplus::Color(255, 243, 244, 246)
            : Gdiplus::Color(255, 24, 25, 24);

        if (snap.state == ImeVisualState::CapsOn) {
            // Segoe UI Semilight at 14px exact cap height matches native ChsIME 1px stroke weight & height.
            DrawExactHeightGlyph(g, L"A", L"Segoe UI Semilight", s * 0.875f, s, s, ink);
        } else {
            const bool twoLetters = snap.label.size() >= 2;
            const wchar_t* face = twoLetters ? L"Segoe UI Semilight" : L"Microsoft YaHei UI Light";
            const float targetH = twoLetters ? (s * 0.56f) : (s * 0.875f);
            DrawExactHeightGlyph(g, snap.label.c_str(), face, targetH, s, s, ink);
        }
    }
    return CreateIconFromPargbBitmap(canvas);
}

std::wstring FormatImeTrayTooltip(const ImeSnapshot& snap, unsigned locks, UiLanguage uiLang) {
    const bool en = uiLang == UiLanguage::English;
    std::wstring mode;
    switch (snap.state) {
    case ImeVisualState::CapsOn:
        mode = en ? L"UPPERCASE (Caps ON)" : L"大写锁定 (Caps 开)";
        break;
    case ImeVisualState::Chinese:
        mode = en ? L"Chinese IME" : L"中文输入";
        break;
    case ImeVisualState::Japanese:
        mode = en ? L"Japanese IME" : L"日文输入";
        break;
    case ImeVisualState::Korean:
        mode = en ? L"Korean IME" : L"韩文输入";
        break;
    case ImeVisualState::EnglishIme:
        mode = en ? L"English (IME)" : L"英文模式 (输入法)";
        break;
    case ImeVisualState::EnglishLayout:
    default:
        mode = en ? L"English keyboard" : L"英语键盘";
        break;
    }
    const auto st = [&](unsigned bit) {
        return en ? ((locks & bit) ? L"ON" : L"OFF") : ((locks & bit) ? L"开" : L"关");
    };
    return (en ? L"Input: " : L"输入状态：") + mode + L"\nNum: " + st(4) + L" | Scroll: " + st(1);
}

std::vector<NativeImeAnchor> FindNativeImeAnchors() {
    ComApartment com;
    ComPointer<IUIAutomation> uia;
    if (com) {
        CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()));
    }
    return CollectAnchors(uia ? uia.operator->() : nullptr);
}

// ---------------- NativeInputIndicatorController ----------------

std::wstring NativeInputIndicatorController::BackupPath() {
    const auto dir = BatteryDataDirectory();
    return (dir.empty() ? ExecutableDirectory() : dir) + L"\\native-ime-restore.ini";
}

bool NativeInputIndicatorController::LoadBackup(BOOL& legacyBar, DWORD& langBarStatus,
                                                bool& hasShowStatus, DWORD& showStatus) const {
    const auto path = BackupPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const UINT active = GetPrivateProfileIntW(L"NativeIme", L"Managed", 0, path.c_str());
    if (!active) return false;
    legacyBar = GetPrivateProfileIntW(L"NativeIme", L"LegacyLangBar", 0, path.c_str()) != 0 ? TRUE : FALSE;
    langBarStatus = static_cast<DWORD>(GetPrivateProfileIntW(L"NativeIme", L"LangBarStatus", 0x311, path.c_str()));
    hasShowStatus = GetPrivateProfileIntW(L"NativeIme", L"HasShowStatus", 0, path.c_str()) != 0;
    showStatus = static_cast<DWORD>(GetPrivateProfileIntW(L"NativeIme", L"ShowStatus", 0, path.c_str()));
    return true;
}

void NativeInputIndicatorController::SaveBackup(BOOL legacyBar, DWORD langBarStatus,
                                                bool hasShowStatus, DWORD showStatus) const {
    const auto path = BackupPath();
    EnsureDirectory(ParentDirectory(path));
    const std::wstring content = L"\ufeff[NativeIme]\r\nManaged=1\r\nLegacyLangBar=" +
        std::to_wstring(legacyBar ? 1 : 0) + L"\r\nLangBarStatus=" +
        std::to_wstring(langBarStatus) + L"\r\nHasShowStatus=" +
        std::to_wstring(hasShowStatus ? 1 : 0) + L"\r\nShowStatus=" +
        std::to_wstring(showStatus) + L"\r\n";
    AtomicWriteBytes(path, std::string(reinterpret_cast<const char*>(content.data()),
                                       content.size() * sizeof(wchar_t)));
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
}

void NativeInputIndicatorController::ClearBackup() const {
    const auto path = BackupPath();
    DeleteFileW(path.c_str());
}

void NativeInputIndicatorController::JoinPendingWorker() {
    std::thread old;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old = std::move(worker_);
    }
    if (old.joinable()) old.join();
}

void NativeInputIndicatorController::SetHiddenAsync(bool hide) {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        desiredHidden_ = hide;
        hasPending_ = true;
        if (workerRunning_) return; // Already running; worker will pick up the latest desiredHidden_.
        toJoin = std::move(worker_);
        workerRunning_ = true;
        worker_ = std::thread([this]() {
            for (;;) {
                bool target = false;
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    if (!hasPending_) {
                        workerRunning_ = false;
                        return;
                    }
                    target = desiredHidden_;
                    hasPending_ = false;
                }
                ApplyHiddenSync(target);
            }
        });
    }
    // Previous thread already finished (workerRunning_ was false), so join is instantaneous.
    if (toJoin.joinable()) toJoin.join();
}

void NativeInputIndicatorController::ApplyHiddenSync(bool hide) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hide) {
        if (!hidden_ && !hasBackup_) {
            BOOL savedLegacy = FALSE;
            DWORD savedStatus = 0;
            bool savedHasShow = false;
            DWORD savedShow = 0;
            if (!LoadBackup(savedLegacy, savedStatus, savedHasShow, savedShow)) return;
            origLegacyLangBar_ = savedLegacy;
            origLangBarStatus_ = savedStatus;
            origHasShowStatus_ = savedHasShow;
            origShowStatus_ = savedShow;
            hasBackup_ = true;
        }
        SystemParametersInfoW(
            kSpiSetSystemLanguageBar, 0,
            reinterpret_cast<PVOID>(static_cast<ULONG_PTR>(origLegacyLangBar_ ? 1 : 0)),
            SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        WriteLangBarShowStatus(origHasShowStatus_, origShowStatus_);
        if (origLangBarStatus_) SetLangBarStatus(origLangBarStatus_);
        ClearBackup();
        hidden_ = false;
        hasBackup_ = false;
        return;
    }

    if (hidden_) {
        WriteLangBarShowStatus(true, 3u);
        SetLangBarStatus(TF_SFT_HIDDEN);
        NotifyTaskbarsLanguageBarChanged();
        return;
    }

    if (!hasBackup_) {
        if (!LoadBackup(origLegacyLangBar_, origLangBarStatus_, origHasShowStatus_, origShowStatus_)) {
            origLegacyLangBar_ = FALSE;
            origLangBarStatus_ = 0x311;
            origHasShowStatus_ = false;
            origShowStatus_ = 0;
            SystemParametersInfoW(kSpiGetSystemLanguageBar, 0, &origLegacyLangBar_, 0);
            GetLangBarStatus(origLangBarStatus_);
            ReadLangBarShowStatus(origHasShowStatus_, origShowStatus_);
            SaveBackup(origLegacyLangBar_, origLangBarStatus_, origHasShowStatus_, origShowStatus_);
        }
        hasBackup_ = true;
    }

    // Set CTF LangBar ShowStatus=3 (hidden) BEFORE enabling legacy language bar so
    // ctfmon never spawns a floating desktop language bar above the taskbar.
    // Use SPIF_UPDATEINIFILE (no global SPIF_SENDCHANGE broadcast) + targeted taskbar
    // notification so foreground apps' IME/TSF stays responsive with 0ms freeze.
    WriteLangBarShowStatus(true, 3u);
    SetLangBarStatus(TF_SFT_HIDDEN);
    const BOOL ok = SystemParametersInfoW(
        kSpiSetSystemLanguageBar, 0, reinterpret_cast<PVOID>(static_cast<ULONG_PTR>(1)),
        SPIF_UPDATEINIFILE);
    NotifyTaskbarsLanguageBarChanged();
    SetLangBarStatus(TF_SFT_HIDDEN);
    hidden_ = ok != FALSE;
}

void NativeInputIndicatorController::EnforceHiddenIfManaged() {
    if (!desiredHidden_) return;
    // Only enforce if the background toggle thread is not currently running.
    if (mutex_.try_lock()) {
        if (hidden_) {
            WriteLangBarShowStatus(true, 3u);
            SetLangBarStatus(TF_SFT_HIDDEN);
        }
        mutex_.unlock();
    }
}

void NativeInputIndicatorController::RecoverIfNeeded(bool keepHidden) {
    desiredHidden_ = keepHidden;
    BOOL savedLegacy = FALSE;
    DWORD savedStatus = 0;
    bool savedHasShow = false;
    DWORD savedShow = 0;
    if (LoadBackup(savedLegacy, savedStatus, savedHasShow, savedShow)) {
        origLegacyLangBar_ = savedLegacy;
        origLangBarStatus_ = savedStatus;
        origHasShowStatus_ = savedHasShow;
        origShowStatus_ = savedShow;
        hasBackup_ = true;
        SetHiddenAsync(keepHidden);
    } else if (keepHidden) {
        SetHiddenAsync(true);
    }
}

void NativeInputIndicatorController::Restore() {
    desiredHidden_ = false;
    JoinPendingWorker();
    ApplyHiddenSync(false);
}

// ---------------- NativeImeBadge (Seamless Cover Mode) ----------------

NativeImeBadge::~NativeImeBadge() {
    Stop();
}

void NativeImeBadge::Start(HWND owner, UINT anchorReadyMsg) {
    owner_ = owner;
    anchorReadyMsg_ = anchorReadyMsg;
    if (!classRegistered_) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = BadgeProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kBadgeClassName;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            classRegistered_ = true;
        }
    }
    if (!wakeEvent_) wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stopEvent_) stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!worker_.joinable() && wakeEvent_ && stopEvent_) {
        worker_ = std::thread(&NativeImeBadge::WorkerLoop, this);
    }
}

void NativeImeBadge::Stop() {
    if (stopEvent_) SetEvent(stopEvent_);
    if (worker_.joinable()) worker_.join();
    if (wakeEvent_) { CloseHandle(wakeEvent_); wakeEvent_ = nullptr; }
    if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
    DestroyBadges();
}

void NativeImeBadge::Configure(bool enabled, int style, const std::wstring& activeColor) {
    const bool changed = (enabled_ != enabled) || (style_ != style) || (activeColor_ != activeColor);
    enabled_ = enabled;
    style_ = style;
    activeColor_ = activeColor.empty() ? L"Green" : activeColor;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerActive_ = enabled_;
        workerCapsOn_ = capsOn_;
        if (enabled_ && (changed || badges_.empty())) forcePublish_ = true;
    }
    if (!enabled_) {
        DestroyBadges();
        return;
    }
    if (changed) {
        for (auto& b : badges_) b.needsRender = true;
        SyncBadges();
        RequestAnchorRefresh();
    }
}

void NativeImeBadge::SetCapsState(bool capsOn) {
    capsOn_ = capsOn;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerCapsOn_ = capsOn_;
    }
    if (!enabled_) return;
    if (!capsOn_) {
        for (auto& b : badges_) {
            if (b.hwnd && b.visible) {
                ShowWindow(b.hwnd, SW_HIDE);
                b.visible = false;
            }
        }
        return;
    }
    // Zero-latency show: reuse the already rendered layered surface if theme/geometry unchanged.
    SyncBadges();
    if (badges_.empty()) RequestAnchorRefresh();
}

void NativeImeBadge::RequestAnchorRefresh() {
    if (!enabled_) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        forcePublish_ = true;
    }
    if (wakeEvent_) SetEvent(wakeEvent_);
}

RECT NativeImeBadge::ComputeCoverRect(const RECT& anchorRect, UINT dpi) {
    const float scale = static_cast<float>(dpi ? dpi : 96u) / 96.0f;
    const int aw = anchorRect.right - anchorRect.left;
    const int ah = anchorRect.bottom - anchorRect.top;
    // Cover only the central glyph area, leaving top/bottom button margins exposed
    // so live taskbar/hover background pixels can be sampled directly without self-occlusion.
    const int padX = std::max(2, static_cast<int>(std::lround(2.5f * scale)));
    const int cw = std::clamp(aw - padX * 2, std::min(aw, static_cast<int>(std::lround(20.0f * scale))), aw);
    const int targetH = static_cast<int>(std::lround(22.0f * scale));
    const int maxH = std::max(16, ah - static_cast<int>(std::lround(16.0f * scale)));
    const int ch = std::clamp(targetH, std::min(ah, 16), std::min(ah, maxH));
    const int cx = anchorRect.left + (aw - cw) / 2;
    const int cy = anchorRect.top + (ah - ch) / 2;
    return {cx, cy, cx + cw, cy + ch};
}

void NativeImeBadge::ApplyPendingAnchors() {
    if (!enabled_) {
        DestroyBadges();
        return;
    }
    std::vector<NativeImeAnchor> fresh;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!anchorsDirty_) return;
        fresh = pendingAnchors_;
        anchorsDirty_ = false;
    }

    while (badges_.size() > fresh.size()) {
        if (badges_.back().hwnd) DestroyWindow(badges_.back().hwnd);
        badges_.pop_back();
    }
    while (badges_.size() < fresh.size()) {
        HWND hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            kBadgeClassName, nullptr, WS_POPUP,
            0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd) break;
        badges_.push_back({hwnd, nullptr, {}, {}, 96, false, true, false, false, false, RGB(235, 235, 235), RGB(235, 235, 235)});
    }
    for (size_t i = 0; i < badges_.size() && i < fresh.size(); ++i) {
        const RECT nextCover = ComputeCoverRect(fresh[i].rect, fresh[i].dpi);
        const bool geometryChanged =
            badges_[i].taskbar != fresh[i].taskbar ||
            badges_[i].dpi != fresh[i].dpi ||
            badges_[i].anchorRect.left != fresh[i].rect.left ||
            badges_[i].anchorRect.top != fresh[i].rect.top ||
            badges_[i].anchorRect.right != fresh[i].rect.right ||
            badges_[i].anchorRect.bottom != fresh[i].rect.bottom;
        badges_[i].taskbar = fresh[i].taskbar;
        badges_[i].anchorRect = fresh[i].rect;
        badges_[i].coverRect = nextCover;
        badges_[i].dpi = fresh[i].dpi;
        if (geometryChanged) badges_[i].needsRender = true;
    }
    SyncBadges();
}

void NativeImeBadge::RaiseTopmostImmediate() {
    if (!enabled_ || !capsOn_) return;
    for (auto& b : badges_) {
        if (b.hwnd && b.visible) {
            SetWindowPos(b.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
}

void NativeImeBadge::EnsureTopmostAndVisibility() {
    if (!enabled_ || !capsOn_) return;
    SyncBadges();
}

void NativeImeBadge::WorkerLoop() {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPointer<IUIAutomation> uia;
    if (SUCCEEDED(coHr) || coHr == RPC_E_CHANGED_MODE) {
        CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()));
    }

    std::vector<NativeImeAnchor> lastPublished;
    HANDLE waits[2] = {stopEvent_, wakeEvent_};

    for (;;) {
        bool active = false;
        bool caps = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active = workerActive_;
            caps = workerCapsOn_;
        }
        const DWORD timeout = !active ? INFINITE : (caps ? 1200u : 5000u);
        const DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, timeout);
        if (waitRes == WAIT_OBJECT_0) break;

        bool force = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active = workerActive_;
            caps = workerCapsOn_;
            force = forcePublish_;
            forcePublish_ = false;
        }
        if (!active) continue;
        if (!caps && !force && waitRes == WAIT_TIMEOUT && !lastPublished.empty()) continue;

        auto found = CollectAnchors(uia ? uia.operator->() : nullptr);
        if (force || found != lastPublished) {
            lastPublished = found;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pendingAnchors_ = std::move(found);
                anchorsDirty_ = true;
            }
            if (owner_ && anchorReadyMsg_) PostMessageW(owner_, anchorReadyMsg_, 0, 0);
        }
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
}

void NativeImeBadge::DestroyBadges() {
    for (auto& b : badges_) {
        if (b.hwnd) DestroyWindow(b.hwnd);
    }
    badges_.clear();
}

bool NativeImeBadge::IsMonitorFullscreen(HWND taskbar) {
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
        (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE)) {
        return true;
    }
    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || fg == taskbar) return false;
    wchar_t cls[48]{};
    if (GetClassNameW(fg, cls, _countof(cls)) &&
        (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
         _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0)) {
        return false;
    }
    HMONITOR tbMon = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (tbMon != fgMon) return false;
    MONITORINFO mi{sizeof(mi)};
    RECT fgRect{};
    if (!GetMonitorInfoW(tbMon, &mi) || !GetWindowRect(fg, &fgRect)) return false;
    return fgRect.left <= mi.rcMonitor.left && fgRect.top <= mi.rcMonitor.top &&
           fgRect.right >= mi.rcMonitor.right && fgRect.bottom >= mi.rcMonitor.bottom;
}

void NativeImeBadge::SyncBadges() {
    POINT cursor{};
    const bool hasCursor = GetCursorPos(&cursor) != FALSE;
    const bool darkNow = SystemDark(true);
    for (auto& b : badges_) {
        if (!b.hwnd) continue;
        const bool shouldShow = enabled_ && capsOn_ &&
                                IsTaskbarVisibleOnScreen(b.taskbar) &&
                                !IsMonitorFullscreen(b.taskbar) &&
                                (b.coverRect.right - b.coverRect.left >= 12) &&
                                (b.coverRect.bottom - b.coverRect.top >= 12);
        if (!shouldShow) {
            if (b.visible) {
                ShowWindow(b.hwnd, SW_HIDE);
                b.visible = false;
            }
            continue;
        }
        const bool hovered = hasCursor && PtInRect(&b.anchorRect, cursor) != FALSE;
        if (b.needsRender || b.lastDark != darkNow || b.lastHovered != hovered) {
            RenderBadge(b);
            b.needsRender = false;
            b.lastDark = darkNow;
            b.lastHovered = hovered;
        }
        SetWindowPos(b.hwnd, HWND_TOPMOST, b.coverRect.left, b.coverRect.top,
                     b.coverRect.right - b.coverRect.left, b.coverRect.bottom - b.coverRect.top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        b.visible = true;
    }
}

void NativeImeBadge::RenderBadge(BadgeWindow& badge) {
    const int w = badge.coverRect.right - badge.coverRect.left;
    const int h = badge.coverRect.bottom - badge.coverRect.top;
    if (w <= 0 || h <= 0) return;

    HDC screen = GetDC(nullptr);
    if (!screen) return;

    // Sample the native button's exposed background strips directly above & below coverRect
    // (staying inside the button's hover plate and away from the 1px top taskbar border).
    const float scale = static_cast<float>(badge.dpi ? badge.dpi : 96u) / 96.0f;
    const int sampleOffset = std::max(2, static_cast<int>(std::lround(3.0f * scale)));
    const int yTop = std::max<int>(badge.anchorRect.top + std::max(5, static_cast<int>(std::lround(6.0f * scale))),
                                   badge.coverRect.top - sampleOffset);
    const int yBot = std::min<int>(badge.anchorRect.bottom - std::max(5, static_cast<int>(std::lround(6.0f * scale))),
                                   badge.coverRect.bottom + sampleOffset);
    std::vector<COLORREF> topRow, botRow;
    bool gotTop = SampleScreenRow(screen, badge.coverRect.left, yTop, w, topRow);
    bool gotBot = SampleScreenRow(screen, badge.coverRect.left, yBot, w, botRow);

    const bool darkTaskbar = SystemDark(true);
    const COLORREF fallbackBg = darkTaskbar ? RGB(32, 32, 32) : RGB(238, 238, 238);

    // Guard against polluted samples (e.g. a popup menu temporarily covering the sample strip).
    if (gotTop && !topRow.empty()) {
        const COLORREF midTop = topRow[topRow.size() / 2];
        if (!IsColorPlausibleForTaskbar(midTop, darkTaskbar)) gotTop = false;
        else { badge.cachedTopBg = midTop; badge.hasSampledBg = true; }
    }
    if (gotBot && !botRow.empty()) {
        const COLORREF midBot = botRow[botRow.size() / 2];
        if (!IsColorPlausibleForTaskbar(midBot, darkTaskbar)) gotBot = false;
        else { badge.cachedBotBg = midBot; badge.hasSampledBg = true; }
    }
    const COLORREF safeTop = badge.hasSampledBg ? badge.cachedTopBg : fallbackBg;
    const COLORREF safeBot = badge.hasSampledBg ? badge.cachedBotBg : safeTop;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC mem = CreateCompatibleDC(screen);
    if (!dib || !mem || !bits) {
        if (mem) DeleteDC(mem);
        if (dib) DeleteObject(dib);
        ReleaseDC(nullptr, screen);
        return;
    }

    auto* px = static_cast<BYTE*>(bits);
    const double radius = std::clamp(3.0 * scale, 2.0, std::min(w, h) * 0.35);
    for (int y = 0; y < h; ++y) {
        const double t = h > 1 ? static_cast<double>(y) / static_cast<double>(h - 1) : 0.5;
        for (int x = 0; x < w; ++x) {
            const COLORREF cTop = (gotTop && x < static_cast<int>(topRow.size())) ? topRow[static_cast<size_t>(x)] : safeTop;
            const COLORREF cBot = (gotBot && x < static_cast<int>(botRow.size())) ? botRow[static_cast<size_t>(x)] : safeBot;
            const BYTE r = static_cast<BYTE>(std::lround(GetRValue(cTop) * (1.0 - t) + GetRValue(cBot) * t));
            const BYTE g = static_cast<BYTE>(std::lround(GetGValue(cTop) * (1.0 - t) + GetGValue(cBot) * t));
            const BYTE b = static_cast<BYTE>(std::lround(GetBValue(cTop) * (1.0 - t) + GetBValue(cBot) * t));

            int cov = 255;
            double cx = -1.0, cy = -1.0;
            if (x < radius && y < radius) { cx = radius; cy = radius; }
            else if (x >= w - radius && y < radius) { cx = w - radius; cy = radius; }
            else if (x < radius && y >= h - radius) { cx = radius; cy = h - radius; }
            else if (x >= w - radius && y >= h - radius) { cx = w - radius; cy = h - radius; }
            if (cx >= 0.0) {
                const double dx = (x + 0.5) - cx;
                const double dy = (y + 0.5) - cy;
                const double dist = radius - std::sqrt(dx * dx + dy * dy) + 0.5;
                cov = dist <= 0.0 ? 0 : dist >= 1.0 ? 255 : static_cast<int>(dist * 255.0);
            }
            BYTE* dst = px + (y * w + x) * 4;
            dst[0] = static_cast<BYTE>((static_cast<unsigned>(b) * cov) / 255u);
            dst[1] = static_cast<BYTE>((static_cast<unsigned>(g) * cov) / 255u);
            dst[2] = static_cast<BYTE>((static_cast<unsigned>(r) * cov) / 255u);
            dst[3] = static_cast<BYTE>(cov);
        }
    }

    HGDIOBJ old = SelectObject(mem, dib);
    {
        Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
        Gdiplus::Graphics g(&canvas);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        // Strictly monochrome Segoe UI Semilight matching native ChsIME 1px thin stroke weight & 14px cap height.
        const Gdiplus::Color ink = darkTaskbar
            ? Gdiplus::Color(255, 243, 244, 246)
            : Gdiplus::Color(255, 24, 25, 24);
        DrawExactHeightGlyph(g, L"A", L"Segoe UI Semilight", 14.0f * scale,
                             static_cast<float>(w), static_cast<float>(h), ink);
    }
    GdiFlush();

    POINT ptDst{badge.coverRect.left, badge.coverRect.top};
    POINT ptSrc{0, 0};
    SIZE sz{w, h};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(badge.hwnd, screen, &ptDst, &sz, mem, &ptSrc, 0, &blend, ULW_ALPHA);

    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

LRESULT CALLBACK NativeImeBadge::BadgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace indicator
