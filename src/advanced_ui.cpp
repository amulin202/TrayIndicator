#define NOMINMAX
#include "advanced_ui.h"
#include "com_support.h"
#include "dialog_layout.h"
#include "icon_render.h"
#include "privacy.h"
#include "resource.h"
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")

namespace indicator {
namespace {
const wchar_t* Tr(UiLanguage language, const wchar_t* zh, const wchar_t* en) {
    return language == UiLanguage::English ? en : zh;
}

HWND advanced = nullptr, panel = nullptr;
HWND captureOwner = nullptr;
std::array<bool, 256> capturedDown{}, captureInitiallyHeld{};

struct Label { int id; const wchar_t* zh; const wchar_t* en; };

struct Advanced {
    Settings draft;
    std::vector<std::pair<HWND, int>> controls;
    std::vector<Label> labels;
    std::vector<std::wstring> monitors;
    bool accepted = false;
    HWND receiver = nullptr;
    HWND general = nullptr;
    DLGPROC generalProc = nullptr;
    std::function<bool(HWND, const Settings&)> commit;
    std::vector<int> keyCodes;
    std::vector<UserApplication> applications;
    HIMAGELIST appImages = nullptr;
    COLORREF tabColor = RGB(255, 255, 255);
    HBRUSH tabBrush = nullptr;
};

COLORREF SampleTabBodyColor(HWND tab) {
    if (IsHighContrast() || !IsAppThemed()) return GetSysColor(COLOR_3DFACE);
    COLORREF color = GetSysColor(COLOR_WINDOW);
    HTHEME theme = OpenThemeData(tab, L"TAB");
    if (!theme) return color;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 16, 16);
    if (mem && bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        RECT rc{0, 0, 16, 16};
        if (SUCCEEDED(DrawThemeBackground(theme, mem, 10 /*TABP_BODY*/, 0, &rc, nullptr))) {
            const COLORREF sampled = GetPixel(mem, 8, 8);
            if (sampled != CLR_INVALID) color = sampled;
        }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    if (screen) ReleaseDC(nullptr, screen);
    CloseThemeData(theme);
    return color;
}

void RefreshTabBrush(HWND d, Advanced& c) {
    if (c.tabBrush) { DeleteObject(c.tabBrush); c.tabBrush = nullptr; }
    c.tabColor = SampleTabBodyColor(GetDlgItem(d, IDC_SETTINGS_TABS));
    c.tabBrush = CreateSolidBrush(c.tabColor);
}

bool IsTabPageControl(const Advanced& c, HWND target) {
    for (const auto& [h, _] : c.controls) {
        if (h == target) return true;
    }
    return false;
}

using dialog_layout::Units;

// WCAG 2.1 relative luminance & contrast helpers (adapted from CapsNumTray's ActiveIconColor.cs, MIT).
double LinearChannel(int ch) {
    const double v = ch / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}
double RelativeLuminance(COLORREF c) {
    return 0.2126 * LinearChannel(GetRValue(c)) +
           0.7152 * LinearChannel(GetGValue(c)) +
           0.0722 * LinearChannel(GetBValue(c));
}
double ContrastRatio(double a, double b) {
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}
COLORREF EnsureReadableAccent(COLORREF c, bool darkTaskbar) {
    const double bg = RelativeLuminance(darkTaskbar ? RGB(0x20, 0x20, 0x20) : RGB(0xEE, 0xEE, 0xEE));
    const int end = darkTaskbar ? 255 : 0;
    for (int step = 0; step < 20; ++step) {
        const double t = step / 20.0;
        const auto mix = [&](int ch) { return static_cast<BYTE>(std::lround(ch + (end - ch) * t)); };
        const COLORREF candidate = RGB(mix(GetRValue(c)), mix(GetGValue(c)), mix(GetBValue(c)));
        if (ContrastRatio(RelativeLuminance(candidate), bg) >= 4.5) return candidate;
    }
    return RGB(end, end, end);
}
bool ReadSystemAccent(bool darkTaskbar, COLORREF& outColor) {
    DWORD prevalence = 0, sz = sizeof(prevalence);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"ColorPrevalence", RRF_RT_REG_DWORD, nullptr, &prevalence, &sz) == ERROR_SUCCESS &&
        prevalence == 1) {
        return false; // Taskbar itself is tinted with accent; fall back to monochrome.
    }
    BYTE palette[32]{};
    DWORD palSize = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, palette, &palSize) == ERROR_SUCCESS &&
        palSize >= 32) {
        const int idx = (darkTaskbar ? 1 : 4) * 4;
        outColor = RGB(palette[idx], palette[idx + 1], palette[idx + 2]);
        return true;
    }
    DWORD abgr = 0;
    sz = sizeof(abgr);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM",
                     L"AccentColor", RRF_RT_REG_DWORD, nullptr, &abgr, &sz) == ERROR_SUCCESS) {
        outColor = RGB(abgr & 0xFF, (abgr >> 8) & 0xFF, (abgr >> 16) & 0xFF);
        return true;
    }
    return false;
}

HICON RecolorOnIcon(HICON source, COLORREF target) {
    if (!source || target == RGB(0x42, 0xCA, 0x00)) return source;
    ICONINFO ii{};
    if (!GetIconInfo(source, &ii)) return source;
    BITMAP bm{};
    if (!ii.hbmColor || !GetObjectW(ii.hbmColor, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return source;
    }
    const int w = bm.bmWidth, h = bm.bmHeight;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!color || !pixels) {
        if (color) DeleteObject(color);
        DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        return source;
    }
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, ii.hbmColor, 0, h, pixels, &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);

    auto* px = static_cast<BYTE*>(pixels);
    const BYTE tr = GetRValue(target), tg = GetGValue(target), tb = GetBValue(target);
    for (int i = 0; i < w * h; ++i) {
        BYTE* p = px + i * 4;
        if (p[3] == 0) continue;
        if (p[0] < 12 && p[1] < 12 && p[2] < 12) {
            p[3] = 0; // Transparent cut-out for dark inner arrow on dark active colors.
            continue;
        }
        p[0] = tb;
        p[1] = tg;
        p[2] = tr;
    }
    ICONINFO outInfo{};
    outInfo.fIcon = TRUE;
    outInfo.hbmColor = color;
    outInfo.hbmMask = ii.hbmMask;
    HICON recolored = CreateIconIndirect(&outInfo);
    DeleteObject(color);
    DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (recolored) {
        DestroyIcon(source);
        return recolored;
    }
    return source;
}

std::wstring KeyCaption(int key, UiLanguage language, DWORD scan = 0, DWORD flags = 0) {
    if (key >= VK_F1 && key <= VK_F24) return L"F" + std::to_wstring(key - VK_F1 + 1);
    switch (key) {
    case VK_PAUSE: return L"Pause";
    case VK_SNAPSHOT: return L"Print Screen";
    case VK_VOLUME_MUTE: return Tr(language, L"静音", L"Mute");
    case VK_VOLUME_UP: return Tr(language, L"增大音量", L"Volume up");
    case VK_VOLUME_DOWN: return Tr(language, L"减小音量", L"Volume down");
    case VK_MEDIA_PLAY_PAUSE: return Tr(language, L"播放 / 暂停", L"Play / pause");
    case VK_MEDIA_STOP: return Tr(language, L"停止播放", L"Media stop");
    case VK_MEDIA_NEXT_TRACK: return Tr(language, L"下一曲", L"Next track");
    case VK_MEDIA_PREV_TRACK: return Tr(language, L"上一曲", L"Previous track");
    }
    if (!scan) scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
    LONG parameter = static_cast<LONG>((scan & 0xff) << 16);
    if ((scan & 0xff00) == 0xe000 || (flags & LLKHF_EXTENDED) || key == VK_NUMLOCK) parameter |= 1 << 24;
    wchar_t name[128]{};
    GetKeyNameTextW(parameter, name, 128);
    if (*name) return name;
    wchar_t fallback[32]{};
    swprintf_s(fallback, L"%s 0x%02X", Tr(language, L"按键", L"Key"), key);
    return fallback;
}

void EndCapture(HWND dialog) {
    const bool wasActive = captureOwner == dialog;
    if (wasActive) captureOwner = nullptr;
    auto* c = reinterpret_cast<Advanced*>(GetWindowLongPtrW(dialog, GWLP_USERDATA));
    if (!c) return;
    SetDlgItemTextW(dialog, IDC_CAPTURE_KEY, Tr(c->draft.language, L"捕获按键…", L"Capture key..."));
    if (wasActive) SetDlgItemTextW(dialog, IDC_CAPTURE_STATUS, Tr(c->draft.language, L"捕获已取消。", L"Capture cancelled."));
}

void UpdateFnHint(HWND dialog, Advanced& c) {
    std::wstring hint = Tr(c.draft.language,
                           L"兼容性有限：仅拦截 Windows 上报的 Fn 事件；固件内部处理的 Fn 及组合键可能不受影响。",
                           L"Compatibility varies: only Fn events reported to Windows can be blocked. Firmware-handled Fn keys and combinations may remain active.");
    if (FAILED(static_cast<HRESULT>(SendMessageW(c.receiver, kQueryFnStatus, 0, 0))))
        hint += Tr(c.draft.language, L" 当前系统接口不可用。", L" The system interface is currently unavailable.");
    SetDlgItemTextW(dialog, IDC_FN_HINT, hint.c_str());
}

void AddCapturedKey(HWND dialog, Advanced& c, int key, DWORD scan = 0, DWORD flags = 0, bool select = false) {
    auto it = std::find(c.keyCodes.begin(), c.keyCodes.end(), key);
    const int index = static_cast<int>(it - c.keyCodes.begin());
    auto list = GetDlgItem(dialog, IDC_KEYS_LIST);
    if (it == c.keyCodes.end()) {
        c.keyCodes.push_back(key);
        auto caption = KeyCaption(key, c.draft.language, scan, flags);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = index;
        item.pszText = caption.data();
        ListView_InsertItem(list, &item);
    }
    const bool checked = select ||
        std::find(c.draft.disabledKeys.begin(), c.draft.disabledKeys.end(), key) != c.draft.disabledKeys.end();
    ListView_SetCheckState(list, index, checked);
    if (select) {
        ListView_SetItemState(list, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, index, FALSE);
    }
}

void RefreshApplications(HWND dialog, Advanced& c, bool preserve) {
    ComApartment apartment;
    std::vector<std::wstring> selected = c.draft.bossProcesses;
    auto list = GetDlgItem(dialog, IDC_BOSS_APPS);
    if (preserve) {
        selected.clear();
        for (size_t i = 0; i < c.applications.size(); ++i)
            if (ListView_GetCheckState(list, static_cast<int>(i))) selected.push_back(c.applications[i].path);
    }
    c.applications = EnumerateUserApplications();
    const auto matches = [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) == 0 ||
               (a.find_first_of(L"\\/") == a.npos &&
                _wcsicmp(a.c_str(), b.substr(b.find_last_of(L"\\/") + 1).c_str()) == 0);
    };
    for (const auto& path : selected) {
        if (std::none_of(c.applications.begin(), c.applications.end(),
                         [&](const auto& app) { return matches(path, app.path); })) {
            auto name = path.substr(path.find_last_of(L"\\/") + 1);
            c.applications.push_back({path, name, 0});
        }
    }
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    ListView_SetImageList(list, nullptr, LVSIL_SMALL);
    if (c.appImages) ImageList_Destroy(c.appImages);
    const int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(dialog));
    c.appImages = ImageList_Create(size, size, ILC_COLOR32 | ILC_MASK, static_cast<int>(c.applications.size()), 4);
    ListView_SetImageList(list, c.appImages, LVSIL_SMALL);
    for (size_t i = 0; i < c.applications.size(); ++i) {
        const auto& app = c.applications[i];
        auto name = app.name;
        if (!app.processId)
            name += Tr(c.draft.language, L"（未运行或无可见窗口）", L" (not running or no visible window)");
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = name.data();
        SHFILEINFOW icon{};
        if (c.appImages && SHGetFileInfoW(app.path.c_str(), 0, &icon, sizeof(icon), SHGFI_ICON | SHGFI_SMALLICON) &&
            icon.hIcon) {
            item.iImage = ImageList_AddIcon(c.appImages, icon.hIcon);
            item.mask |= LVIF_IMAGE;
            DestroyIcon(icon.hIcon);
        }
        ListView_InsertItem(list, &item);
        auto process = app.path.substr(app.path.find_last_of(L"\\/") + 1);
        ListView_SetItemText(list, static_cast<int>(i), 1, process.data());
        ListView_SetCheckState(list, static_cast<int>(i),
                               std::any_of(selected.begin(), selected.end(),
                                           [&](const auto& path) { return matches(path, app.path); }));
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
}

void UpdateComboHeight(HWND d, HWND combo) {
    auto font = reinterpret_cast<HFONT>(SendMessageW(d, WM_GETFONT, 0, 0));
    auto dc = GetDC(combo);
    auto previous = font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    if (previous) SelectObject(dc, previous);
    ReleaseDC(combo, dc);
    const int padding = MulDiv(4, GetDpiForWindow(d), 96);
    SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), metrics.tmHeight + padding);
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, metrics.tmHeight + padding);
}

HWND Add(HWND d, Advanced& c, int page, int id, const wchar_t* type, DWORD style,
         const wchar_t* zh = L"", const wchar_t* en = L"") {
    auto r = Units(d, 0, 0, 54, _wcsicmp(type, WC_COMBOBOXW) == 0 ? 100 : 16);
    auto h = CreateWindowExW(_wcsicmp(type, WC_EDITW) == 0 ? WS_EX_CLIENTEDGE : 0, type,
                             Tr(c.draft.language, zh, en), WS_CHILD | WS_VISIBLE | style,
                             r.left, r.top, r.right - r.left, r.bottom - r.top, d,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    auto font = SendMessageW(d, WM_GETFONT, 0, 0);
    SendMessageW(h, WM_SETFONT, font, TRUE);
    if (_wcsicmp(type, WC_COMBOBOXW) == 0) UpdateComboHeight(d, h);
    c.controls.emplace_back(h, page + 1);
    if (*zh || *en) c.labels.push_back({id, zh, en});
    return h;
}

void Check(HWND d, int id, bool value) { CheckDlgButton(d, id, value ? BST_CHECKED : BST_UNCHECKED); }
bool Checked(HWND d, int id) { return IsDlgButtonChecked(d, id) == BST_CHECKED; }
void Number(HWND d, int id, int n) { SetDlgItemInt(d, id, n, TRUE); SendDlgItemMessageW(d, id, EM_SETLIMITTEXT, 6, 0); }
void Combo(HWND d, int id, std::initializer_list<const wchar_t*> items, int selected) {
    SendDlgItemMessageW(d, id, CB_RESETCONTENT, 0, 0);
    for (auto text : items) SendDlgItemMessageW(d, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendDlgItemMessageW(d, id, CB_SETCURSEL, selected, 0);
}
int Selected(HWND d, int id) { return static_cast<int>(SendDlgItemMessageW(d, id, CB_GETCURSEL, 0, 0)); }

void LayoutAdvanced(HWND d, bool center = false) {
    using namespace dialog_layout;
    const auto textWidth = [&](int id) { return TextWidth(d, id); };
    const auto buttonWidth = [&](int id) { return std::max(50, textWidth(id) + 12); };
    int labelWidth = 0, keyWidth = 0;
    for (int id : {1151, 1152, 1153, 1154, 1156, 1158, 1159}) labelWidth = std::max(labelWidth, textWidth(id));
    for (int id : {1110, 1111, 1112}) keyWidth = std::max(keyWidth, textWidth(id) + 14);
    const int input = 16 + labelWidth + 6, field = 42;
    int contentWidth = std::max({
        labelWidth + 6 + 3 * keyWidth + 8,
        labelWidth + 6 + field + 12 + textWidth(1155) + 6 + field,
        buttonWidth(1117) + 10 + buttonWidth(1118),
        textWidth(1161) + 8 + field,
        textWidth(1163) + 8 + field,
        textWidth(1164) + 8 + field,
        textWidth(IDC_ACTIVE_COLOR_LBL) + 8 + 110,
        textWidth(IDC_BATT_STYLE_LBL) + 8 + 120,
        textWidth(IDC_QUIET_HOURS) + 22 + 28 + 12 + 28
    });
    for (int id : {1116, 1119, 1120, 1126, 1132, 1133, 1134, IDC_WIN11_PROMOTE,
                   IDC_IME_MODE_LBL, IDC_HIDE_DEF_TRAY, IDC_BATT_SYSTEM,
                   IDC_BATT_AUTO_LOW, IDC_BATT_FULL_ALERT, IDC_BOSS_MUTE, IDC_BOSS_PAUSE})
        contentWidth = std::max(contentWidth, textWidth(id) + 20);
    for (int id : {IDC_IME_MODE_NONE, IDC_IME_MODE_COVER, IDC_IME_MODE_TRISTATE})
        contentWidth = std::max(contentWidth, textWidth(id) + 28);

    int tabsWidth = 0;
    for (int i = 0; i < 6; ++i) {
        wchar_t title[128]{};
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = title;
        item.cchTextMax = 128;
        TabCtrl_GetItem(GetDlgItem(d, IDC_SETTINGS_TABS), i, &item);
        tabsWidth += TextWidth(d, GetDlgItem(d, IDC_SETTINGS_TABS), title) + 18;
    }
    auto* c = reinterpret_cast<Advanced*>(GetWindowLongPtrW(d, GWLP_USERDATA));
    RECT general{};
    GetClientRect(c->general, &general);
    const auto base = Units(d, 0, 0, 4, 8);
    const int generalWidth = MulDiv(general.right, 4, base.right);
    const int generalHeight = MulDiv(general.bottom, 8, base.bottom);
    const int width = std::max({generalWidth + 32, contentWidth + 32, 290, tabsWidth + 12});
    const int right = width - 16;
    const auto place = [&](int id, int x, int y, int w, int h) { Place(d, id, x, y, w, h); };
    const auto note = [&](int id, int y) {
        const int height = TextHeight(d, id, width - 32);
        place(id, 16, y, width - 32, height);
        return y + height;
    };

    int maximumBottom = 0;
    for (int page = 0; page < 6; ++page) {
        int bottom = 0;
        if (page == 0) {
            const auto origin = Units(d, 16, 28, 0, 0);
            SetWindowPos(c->general, nullptr, origin.left, origin.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            bottom = 28 + generalHeight;
        } else if (page == 1) {
            for (int i = 0; i < 3; ++i) {
                place(1151 + i, 16, 32 + i * 20, labelWidth, 12);
                place(1101 + i, input, 28 + i * 20, right - input, 100);
            }
            const int opacityLabel = right - field - 6 - textWidth(1155);
            place(1154, 16, 92, labelWidth, 12); place(1104, input, 88, field, 16);
            place(1155, opacityLabel, 92, textWidth(1155), 12); place(1105, right - field, 88, field, 16);
            place(1156, 16, 112, labelWidth, 12); place(1106, input, 108, field, 16);
            place(1157, opacityLabel, 112, textWidth(1157), 12);
            const int theme = opacityLabel + textWidth(1157) + 6;
            place(1107, theme, 108, right - theme, 100);
            place(1158, 16, 132, labelWidth, 12); place(1159, 16, 150, labelWidth, 12);
            for (int i = 0; i < 3; ++i) {
                place(1110 + i, input + i * (keyWidth + 4), 130, keyWidth, 14);
                place(1113 + i, input + i * (keyWidth + 4), 148, keyWidth, 14);
            }
            place(1116, 16, 168, width - 32, 14);
            place(1119, 16, 186, width - 32, 14);
            place(1117, 16, 208, buttonWidth(1117), 16);
            place(1118, right - buttonWidth(1118), 208, buttonWidth(1118), 16);
            bottom = 224;
        } else if (page == 2) {
            place(1120, 16, 28, width - 32, 14);
            for (int i = 0; i < 3; ++i) place(1121 + i, 26 + i * (keyWidth + 6), 45, keyWidth, 14);
            int y = note(1160, 62) + 8;
            place(IDC_IME_MODE_LBL, 16, y, width - 32, 12); y += 14;
            place(IDC_IME_MODE_NONE, 24, y, width - 40, 14); y += 16;
            place(IDC_IME_MODE_COVER, 24, y, width - 40, 14); y += 16;
            place(IDC_IME_MODE_TRISTATE, 24, y, width - 40, 14); y += 18;
            place(IDC_HIDE_DEF_TRAY, 16, y, width - 32, 14); y += 17;
            y = note(IDC_IME_MODE_NOTE, y) + 7;
            const int colorLabelW = textWidth(IDC_ACTIVE_COLOR_LBL) + 6;
            place(IDC_ACTIVE_COLOR_LBL, 16, y + 3, colorLabelW, 12);
            place(IDC_ACTIVE_COLOR, 16 + colorLabelW + 4, y, right - (16 + colorLabelW + 4), 100);
            y += 20;
            place(IDC_WIN11_PROMOTE, 16, y, width - 32, 14);
            y += 18;
            place(1161, 16, y + 3, width - 32 - field - 8, 12);
            place(1125, right - field, y, field, 16);
            y += 21;
            place(1126, 16, y, width - 32, 14);
            y += 17;
            const int winWidth = textWidth(1128) + 14;
            place(1127, 16, y, width - 32 - winWidth - 10, 16);
            place(1128, right - winWidth, y, winWidth, 14);
            bottom = note(1162, y + 20);
        } else if (page == 3) {
            int y = 28;
            place(1163, 16, y + 3, width - 32 - field - 8, 12); place(1130, right - field, y, field, 16); y += 20;
            place(1164, 16, y + 3, width - 32 - field - 8, 12); place(1131, right - field, y, field, 16); y += 22;
            const int styleLabelW = textWidth(IDC_BATT_STYLE_LBL) + 6;
            place(IDC_BATT_STYLE_LBL, 16, y + 3, styleLabelW, 12);
            place(IDC_BATT_STYLE, 16 + styleLabelW + 4, y, right - (16 + styleLabelW + 4), 100); y += 22;
            for (int id : {IDC_BATT_SYSTEM, IDC_BATT_AUTO_LOW, 1132, 1133, IDC_BATT_FULL_ALERT, 1134}) {
                place(id, 16, y, width - 32, 14);
                y += 17;
            }
            const int hourW = 28;
            place(IDC_QUIET_HOURS, 16, y + 2, width - 32 - hourW * 2 - 14, 14);
            place(IDC_QUIET_START, right - hourW * 2 - 8, y, hourW, 15);
            place(IDC_QUIET_END, right - hourW, y, hourW, 15);
            y += 20;
            for (int id : {1165, 1166, 1167}) y = note(id, y) + 4;
            bottom = y - 4;
        } else if (page == 4) {
            const int captureWidth = std::max(74, textWidth(1302) + 12);
            place(1300, 16, 28, width - 42 - captureWidth, 14);
            place(1302, right - captureWidth, 26, captureWidth, 16);
            place(1303, 16, 50, width - 32, 14);
            const int hintHeight = TextHeight(d, 1314, width - 32);
            place(1314, 16, 70, width - 32, hintHeight);
            int y = 76 + hintHeight;
            place(1301, 16, y, width - 32, 84);
            ListView_SetColumnWidth(GetDlgItem(d, 1301), 0, Units(d, 0, 0, width - 42, 0).right);
            y = note(1312, y + 90) + 6;
            bottom = note(1311, y);
        } else {
            place(1320, 16, 28, width - 32, 14);
            place(1330, 16, 50, 64, 12);
            place(1321, 84, 46, width - 148, 16);
            place(1322, right - 42, 48, 42, 14);
            place(1323, 16, 68, width - 32, 14);
            const int halfW = (width - 36) / 2;
            place(IDC_BOSS_MUTE, 16, 86, halfW, 14);
            place(IDC_BOSS_PAUSE, 20 + halfW, 86, width - 36 - halfW, 14);
            place(1331, 16, 108, width - 114, 12);
            place(1326, right - 74, 104, 74, 16);
            place(1324, 16, 124, width - 32, 54);
            ListView_SetColumnWidth(GetDlgItem(d, 1324), 0, Units(d, 0, 0, (width - 42) * 2 / 3, 0).right);
            ListView_SetColumnWidth(GetDlgItem(d, 1324), 1, Units(d, 0, 0, (width - 42) / 3, 0).right);
            int y = note(1332, 184) + 4;
            place(1325, 16, y, width - 32, 24);
            bottom = note(1333, y + 30);
        }
        maximumBottom = std::max(maximumBottom, bottom);
    }

    const int listTop = 76 + TextHeight(d, 1314, width - 32);
    const int captureHeight = TextHeight(d, 1312, width - 32);
    const int noteHeight = TextHeight(d, 1311, width - 32);
    const int listHeight = std::max(60, maximumBottom - listTop - captureHeight - noteHeight - 12);
    place(1301, 16, listTop, width - 32, listHeight);
    place(1312, 16, listTop + listHeight + 6, width - 32, captureHeight);
    place(1311, 16, maximumBottom - noteHeight, width - 32, noteHeight);

    const int footer = maximumBottom + 12;
    place(IDC_SETTINGS_TABS, 6, 6, width - 12, maximumBottom + 2);
    place(3, width - 176, footer, 50, 16);
    place(1, width - 118, footer, 50, 16);
    place(2, width - 60, footer, 50, 16);
    Resize(d, width, footer + 26, center);
    if (IsWindowVisible(d)) {
        RedrawWindow(d, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

void Page(HWND d, Advanced& c, bool center = false) {
    EndCapture(d);
    const auto selected = TabCtrl_GetCurSel(GetDlgItem(d, IDC_SETTINGS_TABS));
    ShowWindow(c.general, selected == 0 ? SW_SHOW : SW_HIDE);
    for (auto [h, page] : c.controls) ShowWindow(h, page == selected ? SW_SHOW : SW_HIDE);
    LayoutAdvanced(d, center);
}

int ActiveColorIndex(const std::wstring& value) {
    if (_wcsicmp(value.c_str(), L"Monochrome") == 0) return 1;
    if (_wcsicmp(value.c_str(), L"Accent") == 0) return 2;
    return 0;
}

std::wstring ActiveColorFromIndex(int idx) {
    if (idx == 1) return L"Monochrome";
    if (idx == 2) return L"Accent";
    return L"Green";
}

void LocalizeAdvanced(HWND d, Advanced& c, bool first = false) {
    const auto l = c.draft.language;
    SetWindowTextW(d, Tr(l, L"设置 — TrayIndicator", L"Settings — TrayIndicator"));
    EndCapture(d);
    SetDlgItemTextW(d, 1, Tr(l, L"确定", L"OK"));
    SetDlgItemTextW(d, 2, Tr(l, L"取消", L"Cancel"));
    SetDlgItemTextW(d, 3, Tr(l, L"应用", L"Apply"));
    const wchar_t* tabs[] = {
        Tr(l, L"常规", L"General"), Tr(l, L"浮层", L"OSD"), Tr(l, L"托盘", L"Tray"),
        Tr(l, L"电量", L"Battery"), Tr(l, L"按键", L"Keys"), Tr(l, L"老板键", L"Boss key")
    };
    for (int i = 0; i < 6; ++i) {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<LPWSTR>(tabs[i]);
        if (first) TabCtrl_InsertItem(GetDlgItem(d, IDC_SETTINGS_TABS), i, &item);
        else TabCtrl_SetItem(GetDlgItem(d, IDC_SETTINGS_TABS), i, &item);
    }
    SendMessageW(c.general, kLocalizeGeneralSettings, 0, 0);
    for (auto label : c.labels) SetDlgItemTextW(d, label.id, Tr(l, label.zh, label.en));
    for (size_t i = 0; i < c.keyCodes.size(); ++i) {
        auto caption = KeyCaption(c.keyCodes[i], l);
        ListView_SetItemText(GetDlgItem(d, 1301), static_cast<int>(i), 0, caption.data());
    }
    for (size_t i = 0; i < c.applications.size(); ++i) {
        auto name = c.applications[i].name;
        if (!c.applications[i].processId)
            name += Tr(l, L"（未运行或无可见窗口）", L" (not running or no visible window)");
        ListView_SetItemText(GetDlgItem(d, 1324), static_cast<int>(i), 0, name.data());
    }
    UpdateFnHint(d, c);
    const int mode = first ? c.draft.osdMode : Selected(d, 1101);
    const int layout = first ? c.draft.osdLayout : Selected(d, 1102);
    const int theme = first ? c.draft.osdTheme : Selected(d, 1107);
    const int activeColor = first ? ActiveColorIndex(c.draft.activeIconColor) : Selected(d, IDC_ACTIVE_COLOR);
    const int battStyle = first ? c.draft.batteryIconStyle : Selected(d, IDC_BATT_STYLE);
    Combo(d, 1101, {Tr(l, L"切换时显示", L"Show on change"), Tr(l, L"始终显示", L"Always visible"), Tr(l, L"仅开启时显示", L"Show enabled locks"), Tr(l, L"全不显示", L"Never show")}, std::clamp(mode, 0, 3));
    Combo(d, 1102, {Tr(l, L"经典图片", L"Classic artwork"), Tr(l, L"文字横排", L"Horizontal labels"), Tr(l, L"文字竖排", L"Vertical labels")}, layout);
    Combo(d, 1107, {Tr(l, L"跟随系统", L"System"), Tr(l, L"浅色", L"Light"), Tr(l, L"深色", L"Dark")}, theme);
    Combo(d, IDC_ACTIVE_COLOR, {Tr(l, L"经典绿色", L"Green"), Tr(l, L"单色（跟随任务栏）", L"Monochrome"), Tr(l, L"Windows 强调色", L"Windows accent")}, activeColor);
    Combo(d, IDC_BATT_STYLE, {Tr(l, L"圆环 + 设备图标", L"Ring + device icon"), Tr(l, L"圆环 + 百分比", L"Ring + percentage"), Tr(l, L"大号百分比数字", L"Large percentage"), Tr(l, L"经典电池条 + 数字", L"Battery bar + number")}, battStyle);
    const int monitor = first ? 0 : Selected(d, 1103);
    SendDlgItemMessageW(d, 1103, CB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < c.monitors.size(); ++i) {
        auto name = i == 0 ? Tr(l, L"主显示器", L"Primary display")
            : i == 1 ? Tr(l, L"鼠标所在显示器", L"Display under pointer") : c.monitors[i].c_str();
        SendDlgItemMessageW(d, 1103, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
    int choose = monitor;
    if (first) {
        auto it = std::find(c.monitors.begin(), c.monitors.end(), c.draft.osdMonitor);
        if (it != c.monitors.end()) choose = static_cast<int>(it - c.monitors.begin());
    }
    SendDlgItemMessageW(d, 1103, CB_SETCURSEL, std::max(0, choose), 0);
    Page(d, c, first);
}

bool Collect(HWND d, Advanced& c, Settings& next) {
    next = c.draft;
    next.osdMode = std::clamp(Selected(d, 1101), 0, 3);
    next.osdLayout = Selected(d, 1102);
    next.osdTheme = Selected(d, 1107);
    next.activeIconColor = ActiveColorFromIndex(Selected(d, IDC_ACTIVE_COLOR));
    next.batteryIconStyle = std::clamp(Selected(d, IDC_BATT_STYLE), 0, 3);
    const int monitor = Selected(d, 1103);
    if (monitor >= 0 && monitor < static_cast<int>(c.monitors.size())) next.osdMonitor = c.monitors[monitor];

    struct Bound { int id, min, max; int* field; };
    Bound bounds[] = {
        {1104, 50, 300, &next.osdScale}, {1105, 20, 100, &next.osdOpacity},
        {1106, 500, 10000, &next.osdDuration}, {1125, 0, 60, &next.pollSeconds},
        {1130, 5, 50, &next.lowBatteryThreshold}, {1131, 5, 600, &next.batteryRefreshSeconds},
        {IDC_QUIET_START, 0, 23, &next.quietStartHour}, {IDC_QUIET_END, 0, 23, &next.quietEndHour}
    };
    for (auto b : bounds) {
        BOOL valid = FALSE;
        const int n = static_cast<int>(GetDlgItemInt(d, b.id, &valid, TRUE));
        if (!valid || n < b.min || n > b.max) {
            std::wstring message = Tr(next.language, L"请输入范围内的整数：", L"Enter a whole number in range: ") +
                                   std::to_wstring(b.min) + L"–" + std::to_wstring(b.max);
            MessageBoxW(d, message.c_str(), L"TrayIndicator", MB_OK | MB_ICONINFORMATION);
            for (auto [h, page] : c.controls) {
                if (GetDlgCtrlID(h) == b.id) {
                    TabCtrl_SetCurSel(GetDlgItem(d, IDC_SETTINGS_TABS), page);
                    Page(d, c);
                    SetFocus(h);
                    SendMessageW(h, EM_SETSEL, 0, -1);
                }
            }
            return false;
        }
        *b.field = n;
    }

    next.osdKeys = next.osdPinned = next.trayKeys = 0;
    const int bits[] = {2, 4, 1};
    for (int i = 0; i < 3; ++i) {
        if (Checked(d, 1110 + i)) next.osdKeys |= bits[i];
        if (Checked(d, 1113 + i)) next.osdPinned |= bits[i];
        if (Checked(d, 1121 + i)) next.trayKeys |= bits[i];
    }
    next.osdPinned &= next.osdKeys;
    next.osdDraggable = Checked(d, 1116);
    next.independentTray = Checked(d, 1120);
    if (next.independentTray && !next.trayKeys) {
        MessageBoxW(d, Tr(next.language, L"启用独立托盘图标时，请至少勾选一个锁定键。",
                          L"Select at least one lock key when separate tray icons are enabled."),
                    L"TrayIndicator", MB_OK | MB_ICONINFORMATION);
        TabCtrl_SetCurSel(GetDlgItem(d, IDC_SETTINGS_TABS), 2);
        Page(d, c);
        return false;
    }
    next.imeBadge = Checked(d, IDC_IME_MODE_COVER);
    next.imeTrayMode = Checked(d, IDC_IME_MODE_TRISTATE);
    next.hideDefaultTray = Checked(d, IDC_HIDE_DEF_TRAY);
    if (next.independentTray) {
        next.imeTrayMode = false;
        next.hideDefaultTray = false;
    } else if (next.imeTrayMode) {
        next.imeBadge = false;
        next.hideDefaultTray = false;
    }
    next.win11TrayPromote = Checked(d, IDC_WIN11_PROMOTE);
    next.hotkeyEnabled = Checked(d, 1126);
    const auto hotkey = SendDlgItemMessageW(d, 1127, HKM_GETHOTKEY, 0, 0);
    next.hotkeyKey = LOBYTE(hotkey);
    const auto modifiers = HIBYTE(hotkey);
    next.hotkeyModifiers = ((modifiers & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
                           ((modifiers & HOTKEYF_ALT) ? MOD_ALT : 0) |
                           ((modifiers & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) |
                           (Checked(d, 1128) ? MOD_WIN : 0);
    if (next.hotkeyEnabled && !next.hotkeyKey) {
        MessageBoxW(d, Tr(next.language, L"请设置快捷键。", L"Choose a hotkey."), L"TrayIndicator", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (!next.hotkeyKey) { next.hotkeyKey = c.draft.hotkeyKey; next.hotkeyModifiers = c.draft.hotkeyModifiers; }

    next.batteryAlerts = Checked(d, 1132);
    next.connectionAlerts = Checked(d, 1133);
    next.batteryHistory = Checked(d, 1134);
    next.includeSystemBattery = Checked(d, IDC_BATT_SYSTEM);
    next.batteryAutoLowest = Checked(d, IDC_BATT_AUTO_LOW);
    next.fullChargeAlerts = Checked(d, IDC_BATT_FULL_ALERT);
    next.quietHoursEnabled = Checked(d, IDC_QUIET_HOURS);

    next.muteOverlay = Checked(d, 1119);
    next.disableKeys = Checked(d, 1300);
    next.blockFn = Checked(d, 1303);
    next.bossEnabled = Checked(d, 1320);
    next.bossForeground = Checked(d, 1323);
    next.bossMute = Checked(d, IDC_BOSS_MUTE);
    next.bossPauseMedia = Checked(d, IDC_BOSS_PAUSE);

    next.disabledKeys.clear();
    for (size_t i = 0; i < c.keyCodes.size(); ++i)
        if (ListView_GetCheckState(GetDlgItem(d, 1301), static_cast<int>(i)))
            next.disabledKeys.push_back(c.keyCodes[i]);

    const auto boss = SendDlgItemMessageW(d, 1321, HKM_GETHOTKEY, 0, 0);
    next.bossHotkeyKey = LOBYTE(boss);
    const auto mods = HIBYTE(boss);
    next.bossHotkeyModifiers = ((mods & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
                               ((mods & HOTKEYF_ALT) ? MOD_ALT : 0) |
                               ((mods & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) |
                               (Checked(d, 1322) ? MOD_WIN : 0);

    auto lines = [](HWND edit) {
        auto text = dialog_layout::Caption(edit);
        std::vector<std::wstring> result;
        size_t start = 0;
        while (start < text.size()) {
            const auto end = text.find_first_of(L"\r\n", start);
            const auto line = text.substr(start, end == text.npos ? text.size() - start : end - start);
            const auto first = line.find_first_not_of(L" \t"), last = line.find_last_not_of(L" \t");
            if (first != line.npos) result.push_back(line.substr(first, last - first + 1));
            if (end == text.npos) break;
            start = end + 1;
        }
        return result;
    };
    next.bossProcesses.clear();
    for (size_t i = 0; i < c.applications.size(); ++i)
        if (ListView_GetCheckState(GetDlgItem(d, 1324), static_cast<int>(i)))
            next.bossProcesses.push_back(c.applications[i].path);
    next.bossTitles = lines(GetDlgItem(d, 1325));
    if (next.bossProcesses.size() > 100 || next.bossTitles.size() > 100 ||
        (next.bossEnabled && (!next.bossHotkeyKey || (!next.bossForeground && next.bossProcesses.empty() && next.bossTitles.empty())))) {
        MessageBoxW(d, Tr(next.language, L"请设置老板键快捷键及隐藏目标；每种目标最多 100 项。",
                          L"Choose a boss hotkey and a target. Each target list supports up to 100 entries."),
                    L"TrayIndicator", MB_OK | MB_ICONINFORMATION);
        TabCtrl_SetCurSel(GetDlgItem(d, IDC_SETTINGS_TABS), 5);
        Page(d, c);
        return false;
    }
    if (!next.bossHotkeyKey) { next.bossHotkeyKey = c.draft.bossHotkeyKey; next.bossHotkeyModifiers = c.draft.bossHotkeyModifiers; }
    if (!SendMessageW(c.general, kReadGeneralSettings, 0, reinterpret_cast<LPARAM>(&next))) return false;
    return true;
}

INT_PTR CALLBACK AdvancedProc(HWND d, UINT message, WPARAM wp, LPARAM lp) {
    auto* c = reinterpret_cast<Advanced*>(GetWindowLongPtrW(d, GWLP_USERDATA));
    if (message == WM_INITDIALOG) {
        c = reinterpret_cast<Advanced*>(lp);
        SetWindowLongPtrW(d, GWLP_USERDATA, lp);
        advanced = d;
        ApplyWindowChromeTheme(d);
        c->monitors = {L"", L"*cursor*"};
        if (!c->receiver) c->receiver = GetWindow(d, GW_OWNER);
        c->general = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_GENERAL_PAGE), d, c->generalProc, 0);
        if (!c->general) { EndDialog(d, 2); return TRUE; }
        EnableThemeDialogTexture(c->general, ETDT_ENABLETAB);
        RefreshTabBrush(d, *c);
        for (int depth = 0; c->receiver && depth < 16; ++depth) {
            auto owner = GetWindow(c->receiver, GW_OWNER);
            if (!owner) break;
            c->receiver = owner;
        }
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM p) -> BOOL {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(h, &info)) reinterpret_cast<Advanced*>(p)->monitors.push_back(info.szDevice);
            return TRUE;
        }, reinterpret_cast<LPARAM>(c));

        auto label = [&](int page, int id, const wchar_t* zh, const wchar_t* en) { return Add(d, *c, page, id, L"Static", SS_LEFT, zh, en); };
        auto combo = [&](int page, int id) { return Add(d, *c, page, id, WC_COMBOBOXW, CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL); };
        auto edit = [&](int page, int id, int value) { auto h = Add(d, *c, page, id, WC_EDITW, ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP); Number(d, id, value); return h; };
        auto check = [&](int page, int id, const wchar_t* zh, const wchar_t* en, bool value, DWORD extra = 0) {
            auto h = Add(d, *c, page, id, L"Button", BS_AUTOCHECKBOX | WS_TABSTOP | extra, zh, en);
            Check(d, id, value);
            return h;
        };
        auto radio = [&](int page, int id, const wchar_t* zh, const wchar_t* en, bool firstInGroup) {
            return Add(d, *c, page, id, L"Button",
                       BS_AUTORADIOBUTTON | (firstInGroup ? (WS_GROUP | WS_TABSTOP) : 0), zh, en);
        };

        // Page 1 (OSD)
        label(0, 1151, L"显示模式", L"Display mode"); combo(0, 1101);
        label(0, 1152, L"布局", L"Layout"); combo(0, 1102);
        label(0, 1153, L"显示器", L"Display"); combo(0, 1103);
        label(0, 1154, L"缩放（%）", L"Scale (%)"); edit(0, 1104, c->draft.osdScale);
        label(0, 1155, L"不透明度（%）", L"Opacity (%)"); edit(0, 1105, c->draft.osdOpacity);
        label(0, 1156, L"显示时长（毫秒）", L"Duration (ms)"); edit(0, 1106, c->draft.osdDuration);
        label(0, 1157, L"主题", L"Theme"); combo(0, 1107);
        label(0, 1158, L"显示的按键", L"Visible keys");
        label(0, 1159, L"单独常显", L"Always visible");
        const wchar_t* names[] = {L"Caps Lock", L"Num Lock", L"Scroll Lock"};
        const int bits[] = {2, 4, 1};
        for (int i = 0; i < 3; ++i) {
            check(0, 1110 + i, names[i], names[i], (c->draft.osdKeys & bits[i]) != 0);
            check(0, 1113 + i, names[i], names[i], (c->draft.osdPinned & bits[i]) != 0);
        }
        check(0, 1116, L"允许拖动浮层（关闭时鼠标穿透）", L"Allow dragging (otherwise clicks pass through)", c->draft.osdDraggable);
        check(0, 1119, L"显示物理静音键状态提示", L"Show physical mute-key status", c->draft.muteOverlay);
        Add(d, *c, 0, 1117, L"Button", BS_PUSHBUTTON | WS_TABSTOP, L"恢复所选显示器中的位置", L"Reset position on selected display");
        Add(d, *c, 0, 1118, L"Button", BS_PUSHBUTTON | WS_TABSTOP, L"预览（不保存）", L"Preview (no save)");

        // Page 2 (Tray)
        check(1, 1120, L"为各锁定键显示独立托盘图标", L"Use separate tray icons for lock keys", c->draft.independentTray);
        for (int i = 0; i < 3; ++i) check(1, 1121 + i, names[i], names[i], (c->draft.trayKeys & bits[i]) != 0);
        label(1, 1160, L"单击独立图标切换按键；右键仍打开主菜单。", L"Click a separate icon to toggle its key; right-click opens the menu.");
        label(1, IDC_IME_MODE_LBL, L"输入法与 Caps Lock 显示方式（Win11 极简模式）", L"Input method && Caps Lock indicator (minimal tray)");
        radio(1, IDC_IME_MODE_NONE, L"关闭（仅显示常规锁定键图标）", L"Off (standard lock-key icon only)", true);
        radio(1, IDC_IME_MODE_COVER, L"覆盖原生输入法图标（大写时无缝显示 A，点击穿透）", L"Cover native IME icon (show A on Caps Lock, click-through)", false);
        radio(1, IDC_IME_MODE_TRISTATE, L"三态合一图标（中 / 英 / A，自动隐藏并可恢复原生图标）", L"Tri-state icon (中 / EN / A, auto-hides && restores native icon)", false);
        const int imeChoice = (c->draft.imeTrayMode && !c->draft.independentTray) ? IDC_IME_MODE_TRISTATE
                            : c->draft.imeBadge ? IDC_IME_MODE_COVER : IDC_IME_MODE_NONE;
        CheckRadioButton(d, IDC_IME_MODE_NONE, IDC_IME_MODE_TRISTATE, imeChoice);
        check(1, IDC_HIDE_DEF_TRAY, L"隐藏默认锁定键托盘图标（重开程序可唤起设置）", L"Hide default lock-key tray icon (relaunch app for settings)", c->draft.hideDefaultTray, WS_GROUP);
        label(1, IDC_IME_MODE_NOTE, L"「覆盖原生」搭配「隐藏默认图标」可实现 0 新增图标；「三态合一」替代主图标并与独立/隐藏互斥。",
              L"Pair \"Cover native\" with \"Hide default icon\" for 0 added icons; tri-state replaces the main icon.");
        label(1, IDC_ACTIVE_COLOR_LBL, L"独立图标激活颜色", L"Separate icon active color");
        combo(1, IDC_ACTIVE_COLOR);
        check(1, IDC_WIN11_PROMOTE, L"Windows 11 首次自动显示到任务栏托盘", L"Auto-show icons on Windows 11 taskbar on first run", c->draft.win11TrayPromote);
        label(1, 1161, L"状态校验间隔（秒，0 表示自动 1 秒兜底）", L"State check interval (seconds, 0 = auto 1 s)");
        edit(1, 1125, c->draft.pollSeconds);
        check(1, 1126, L"启用设备面板快捷键", L"Enable a hotkey for the device panel", c->draft.hotkeyEnabled);
        Add(d, *c, 1, 1127, HOTKEY_CLASSW, WS_TABSTOP);
        check(1, 1128, L"Win", L"Win", (c->draft.hotkeyModifiers & MOD_WIN) != 0);
        const WORD modifiers = static_cast<WORD>(
            ((c->draft.hotkeyModifiers & MOD_CONTROL) ? HOTKEYF_CONTROL : 0) |
            ((c->draft.hotkeyModifiers & MOD_ALT) ? HOTKEYF_ALT : 0) |
            ((c->draft.hotkeyModifiers & MOD_SHIFT) ? HOTKEYF_SHIFT : 0));
        SendDlgItemMessageW(d, 1127, HKM_SETHOTKEY, MAKEWORD(c->draft.hotkeyKey, modifiers), 0);
        label(1, 1162, L"键盘钩子失效时自动轮询；恢复会话时重新同步。", L"Polling backs up a failed hook; states sync when the session resumes.");

        // Page 3 (Battery)
        label(2, 1163, L"低电量提醒阈值（5–50%）", L"Low-battery alert threshold (5–50%)"); edit(2, 1130, c->draft.lowBatteryThreshold);
        label(2, 1164, L"设备采集间隔（5–600 秒）", L"Device refresh interval (5–600 seconds)"); edit(2, 1131, c->draft.batteryRefreshSeconds);
        label(2, IDC_BATT_STYLE_LBL, L"托盘电量图标样式", L"Battery tray icon style"); combo(2, IDC_BATT_STYLE);
        check(2, IDC_BATT_SYSTEM, L"包含本机 / 笔记本系统电池", L"Include system / laptop battery", c->draft.includeSystemBattery);
        check(2, IDC_BATT_AUTO_LOW, L"托盘自动显示最低电量设备", L"Auto-show lowest-battery device in tray", c->draft.batteryAutoLowest);
        check(2, 1132, L"智能低电量与续航预警", L"Smart low-battery & runtime alerts", c->draft.batteryAlerts);
        check(2, 1133, L"设备连接与断开提醒", L"Notify when a device connects or disconnects", c->draft.connectionAlerts);
        check(2, IDC_BATT_FULL_ALERT, L"设备充满电提醒（观测到 100%）", L"Notify when a device finishes charging (100%)", c->draft.fullChargeAlerts);
        check(2, 1134, L"记录电量历史并估算剩余使用时间", L"Keep battery history and estimate remaining use", c->draft.batteryHistory);
        check(2, IDC_QUIET_HOURS, L"勿扰时段（小时 0–23，起 / 止）", L"Quiet hours (0–23, start / end)", c->draft.quietHoursEnabled);
        edit(2, IDC_QUIET_START, c->draft.quietStartHour);
        edit(2, IDC_QUIET_END, c->draft.quietEndHour);
        label(2, 1165, L"续航估算需要至少 30 分钟有效使用和 3% 电量下降。", L"Estimates need 30 minutes of valid use and a 3% battery drop.");
        label(2, 1166, L"支持 PnP、BLE GATT (0x2A19/0x2BED)、HID、WGI/XInput、WPD 与 ADB。", L"Reads PnP, BLE GATT (0x2A19/0x2BED), HID, WGI/XInput, WPD & ADB.");
        label(2, 1167, L"可将外部 JSON 外设配置放入数据目录 profiles 文件夹扩展 2.4G 设备。", L"Drop external JSON profiles into data\\profiles to extend 2.4G HID devices.");

        // Page 4 (Keys)
        check(3, 1300, L"启用按键禁用", L"Enable key blocking", c->draft.disableKeys);
        Add(d, *c, 3, 1302, L"Button", BS_PUSHBUTTON | WS_TABSTOP, L"捕获按键…", L"Capture key...");
        check(3, 1303, L"禁用 Fn（通用系统接口）", L"Block Fn (system interface)", c->draft.blockFn);
        label(3, 1314, L"", L"");
        label(3, 1312, L"勾选或捕获要禁用的按键，点“应用”或“确定”生效。", L"Check or capture keys, then choose Apply or OK.");
        label(3, 1311, L"可在托盘菜单暂停按键禁用。", L"Use the tray menu to pause key blocking.");
        auto keys = Add(d, *c, 3, 1301, WC_LISTVIEWW, WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL);
        ListView_SetExtendedListViewStyle(keys, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW column{};
        column.mask = LVCF_WIDTH;
        column.cx = 300;
        ListView_InsertColumn(keys, 0, &column);
        std::vector<int> keyCodes = {
            VK_CAPITAL, VK_NUMLOCK, VK_SCROLL, VK_INSERT, VK_DELETE, VK_LWIN, VK_RWIN, VK_APPS,
            VK_ESCAPE, VK_TAB, VK_BACK, VK_RETURN, VK_SPACE, VK_HOME, VK_END, VK_PRIOR, VK_NEXT,
            VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_PAUSE, VK_SNAPSHOT,
            VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU
        };
        for (int key = 'A'; key <= 'Z'; ++key) keyCodes.push_back(key);
        for (int key = '0'; key <= '9'; ++key) keyCodes.push_back(key);
        for (int key = VK_F1; key <= VK_F24; ++key) keyCodes.push_back(key);
        for (auto key : keyCodes) AddCapturedKey(d, *c, key);
        for (auto key : c->draft.disabledKeys) AddCapturedKey(d, *c, key);

        // Page 5 (Boss key)
        check(4, 1320, L"启用老板键", L"Enable boss key", c->draft.bossEnabled);
        label(4, 1330, L"快捷键", L"Hotkey");
        Add(d, *c, 4, 1321, HOTKEY_CLASSW, WS_TABSTOP);
        check(4, 1322, L"Win", L"Win", (c->draft.bossHotkeyModifiers & MOD_WIN) != 0);
        const WORD bossMods = static_cast<WORD>(
            ((c->draft.bossHotkeyModifiers & MOD_CONTROL) ? HOTKEYF_CONTROL : 0) |
            ((c->draft.bossHotkeyModifiers & MOD_ALT) ? HOTKEYF_ALT : 0) |
            ((c->draft.bossHotkeyModifiers & MOD_SHIFT) ? HOTKEYF_SHIFT : 0));
        SendDlgItemMessageW(d, 1321, HKM_SETHOTKEY, MAKEWORD(c->draft.bossHotkeyKey, bossMods), 0);
        check(4, 1323, L"同时隐藏当前前台窗口", L"Also hide the foreground window", c->draft.bossForeground);
        check(4, IDC_BOSS_MUTE, L"隐藏时自动静音（恢复时还原）", L"Mute audio when hiding", c->draft.bossMute);
        check(4, IDC_BOSS_PAUSE, L"隐藏前暂停媒体播放", L"Pause media before hiding", c->draft.bossPauseMedia);
        label(4, 1331, L"目标程序（勾选用户应用进程）", L"Target applications");
        Add(d, *c, 4, 1326, L"Button", BS_PUSHBUTTON | WS_TABSTOP, L"刷新进程", L"Refresh apps");
        auto apps = Add(d, *c, 4, 1324, WC_LISTVIEWW, WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL);
        ListView_SetExtendedListViewStyle(apps, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        for (int i = 0; i < 2; ++i) {
            LVCOLUMNW col{};
            col.mask = LVCF_WIDTH;
            col.cx = 180;
            ListView_InsertColumn(apps, i, &col);
        }
        label(4, 1332, L"窗口标题包含（每行一项）", L"Window title contains (one match per line)");
        auto field = Add(d, *c, 4, 1325, WC_EDITW, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN);
        SendMessageW(field, EM_SETLIMITTEXT, 8000, 0);
        std::wstring titles;
        for (const auto& line : c->draft.bossTitles) {
            if (!titles.empty()) titles += L"\r\n";
            titles += line;
        }
        SetWindowTextW(field, titles.c_str());
        label(4, 1333, L"再次触发或从托盘恢复窗口；退出及异常重启时自动恢复。",
              L"Press again or use the tray to restore. Windows also restore on exit and after an unexpected restart.");

        RefreshApplications(d, *c, false);
        LocalizeAdvanced(d, *c, true);
        return TRUE;
    }
    if (!c) return FALSE;
    if (message == WM_THEMECHANGED) {
        RefreshTabBrush(d, *c);
        RedrawWindow(d, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        return TRUE;
    }
    if ((message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN) && c->tabBrush) {
        HWND ctrl = reinterpret_cast<HWND>(lp);
        if (IsTabPageControl(*c, ctrl)) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, c->tabColor);
            return reinterpret_cast<INT_PTR>(c->tabBrush);
        }
    }
    if (message == WM_DPICHANGED) {
        // Return FALSE so DefDlgProc performs native PerMonitorV2 dialog/font rescaling,
        // then sync all dynamically created controls and layout on kAfterDpiChanged.
        PostMessageW(d, kAfterDpiChanged, wp, 0);
        return FALSE;
    }
    if (message == kAfterDpiChanged) {
        const auto font = SendMessageW(d, WM_GETFONT, 0, 0);
        if (font) {
            for (auto [h, _] : c->controls) {
                SendMessageW(h, WM_SETFONT, font, FALSE);
                wchar_t cls[32]{};
                if (GetClassNameW(h, cls, 32) && _wcsicmp(cls, WC_COMBOBOXW) == 0) UpdateComboHeight(d, h);
            }
            if (c->general && IsWindow(c->general)) {
                SendMessageW(c->general, WM_SETFONT, font, FALSE);
                EnumChildWindows(c->general, [](HWND child, LPARAM f) -> BOOL {
                    SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(f), FALSE);
                    return TRUE;
                }, static_cast<LPARAM>(font));
                SendMessageW(c->general, kLocalizeGeneralSettings, 0, 0);
            }
        }
        RefreshApplications(d, *c, true);
        LayoutAdvanced(d, false);
        return TRUE;
    }
    if (message == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) { EndCapture(d); return FALSE; }
    if (message == kCapturedKey) {
        EndCapture(d);
        const auto key = static_cast<int>(wp);
        if (key > VK_XBUTTON2 && key < 255) {
            AddCapturedKey(d, *c, key, LOWORD(lp), HIWORD(lp), true);
            auto status = std::wstring(Tr(c->draft.language, L"已捕获：", L"Captured: ")) +
                          KeyCaption(key, c->draft.language, LOWORD(lp), HIWORD(lp));
            SetDlgItemTextW(d, 1312, status.c_str());
        } else {
            SetDlgItemTextW(d, 1312, Tr(c->draft.language, L"捕获已取消。Fn 请直接使用独立选项。",
                                        L"Capture cancelled. Use the separate option for Fn."));
        }
        LayoutAdvanced(d);
        return TRUE;
    }
    if (message == WM_APP + 1) {
        c->draft.language = static_cast<UiLanguage>(wp);
        LocalizeAdvanced(d, *c);
        return TRUE;
    }
    if (message == WM_NOTIFY && reinterpret_cast<NMHDR*>(lp)->idFrom == IDC_SETTINGS_TABS &&
        reinterpret_cast<NMHDR*>(lp)->code == TCN_SELCHANGE) {
        Page(d, *c);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        switch (LOWORD(wp)) {
        case 1:
        case 3: {
            EndCapture(d);
            Settings next;
            if (Collect(d, *c, next) && c->commit(d, next)) {
                c->draft = next;
                c->accepted = true;
                if (LOWORD(wp) == 1) EndDialog(d, 1);
                else { UpdateFnHint(d, *c); LayoutAdvanced(d); }
            }
            return TRUE;
        }
        case 2: EndDialog(d, 2); return TRUE;
        case 1117: c->draft.osdCustomPosition = false; return TRUE;
        case 1118: {
            Settings preview;
            if (Collect(d, *c, preview)) SendMessageW(c->receiver, kPreviewOsd, 1, reinterpret_cast<LPARAM>(&preview));
            return TRUE;
        }
        case 1302:
            if (captureOwner == d) {
                EndCapture(d);
                SetDlgItemTextW(d, 1312, Tr(c->draft.language, L"捕获已取消。", L"Capture cancelled."));
            } else if (SendMessageW(c->receiver, kEnsureCaptureHook, 0, 0)) {
                for (size_t key = 0; key < captureInitiallyHeld.size(); ++key)
                    captureInitiallyHeld[key] = (GetAsyncKeyState(static_cast<int>(key)) & 0x8000) != 0;
                captureOwner = d;
                SetDlgItemTextW(d, 1302, Tr(c->draft.language, L"取消捕获", L"Cancel capture"));
                SetDlgItemTextW(d, 1312, Tr(c->draft.language, L"请按一个按键，Esc 取消；Fn 使用独立选项。",
                                            L"Press one key; Esc cancels. Use the separate Fn option."));
            } else {
                SetDlgItemTextW(d, 1312, Tr(c->draft.language, L"键盘钩子不可用，捕获未启动。",
                                            L"Keyboard hook unavailable; capture did not start."));
            }
            LayoutAdvanced(d);
            return TRUE;
        case 1120:
            if (Checked(d, 1120)) {
                Check(d, IDC_HIDE_DEF_TRAY, false);
                if (Checked(d, IDC_IME_MODE_TRISTATE))
                    CheckRadioButton(d, IDC_IME_MODE_NONE, IDC_IME_MODE_TRISTATE, IDC_IME_MODE_NONE);
            }
            return TRUE;
        case IDC_IME_MODE_TRISTATE:
            if (Checked(d, IDC_IME_MODE_TRISTATE)) {
                Check(d, 1120, false);
                Check(d, IDC_HIDE_DEF_TRAY, false);
            }
            return TRUE;
        case IDC_HIDE_DEF_TRAY:
            if (Checked(d, IDC_HIDE_DEF_TRAY)) {
                Check(d, 1120, false);
                if (Checked(d, IDC_IME_MODE_TRISTATE))
                    CheckRadioButton(d, IDC_IME_MODE_NONE, IDC_IME_MODE_TRISTATE, IDC_IME_MODE_NONE);
            }
            return TRUE;
        case 1326: RefreshApplications(d, *c, true); return TRUE;
        }
    }
    if (message == WM_CLOSE) { EndDialog(d, 2); return TRUE; }
    if (message == WM_DESTROY) {
        EndCapture(d);
        if (c->tabBrush) { DeleteObject(c->tabBrush); c->tabBrush = nullptr; }
        if (c->appImages) {
            ListView_SetImageList(GetDlgItem(d, 1324), nullptr, LVSIL_SMALL);
            ImageList_Destroy(c->appImages);
            c->appImages = nullptr;
        }
        SendMessageW(c->receiver, kPreviewOsd, 0, 0);
        advanced = nullptr;
        return TRUE;
    }
    return FALSE;
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    if (void* ptr = GlobalLock(mem)) {
        CopyMemory(ptr, text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    } else {
        GlobalFree(mem);
    }
    CloseClipboard();
    return true;
}

bool PromptAliasDialog(HWND owner, UiLanguage l, std::wstring& value) {
    // Simple modal inline prompt using a tiny dynamic dialog template.
    struct PromptState { std::wstring* value; UiLanguage lang; bool ok = false; };
    PromptState state{&value, l, false};
    alignas(4) std::vector<BYTE> buf(512, 0);
    auto* tmpl = reinterpret_cast<DLGTEMPLATE*>(buf.data());
    tmpl->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT;
    tmpl->cx = 210; tmpl->cy = 68;
    BYTE* p = buf.data() + sizeof(DLGTEMPLATE);
    p += 4; // menu=0, class=0
    const wchar_t* title = Tr(l, L"设备别名", L"Device alias");
    const size_t tlen = (wcslen(title) + 1) * sizeof(wchar_t);
    CopyMemory(p, title, tlen); p += tlen;
    *reinterpret_cast<WORD*>(p) = 9; p += 2;
    const wchar_t* font = L"Segoe UI";
    CopyMemory(p, font, (wcslen(font) + 1) * sizeof(wchar_t));

    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), tmpl, owner,
        [](HWND d, UINT msg, WPARAM wp, LPARAM lp) -> INT_PTR {
            auto* st = reinterpret_cast<PromptState*>(GetWindowLongPtrW(d, GWLP_USERDATA));
            if (msg == WM_INITDIALOG) {
                st = reinterpret_cast<PromptState*>(lp);
                SetWindowLongPtrW(d, GWLP_USERDATA, lp);
                ApplyWindowChromeTheme(d);
                auto f = SendMessageW(d, WM_GETFONT, 0, 0);
                const auto rEdit = Units(d, 10, 12, 190, 16);
                HWND ed = CreateWindowExW(WS_EX_CLIENTEDGE, WC_EDITW, st->value->c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                          rEdit.left, rEdit.top, rEdit.right - rEdit.left, rEdit.bottom - rEdit.top,
                                          d, reinterpret_cast<HMENU>(101), GetModuleHandleW(nullptr), nullptr);
                SendMessageW(ed, WM_SETFONT, f, TRUE);
                SendMessageW(ed, EM_SETLIMITTEXT, 64, 0);
                const auto rOk = Units(d, 96, 42, 48, 16);
                HWND bOk = CreateWindowExW(0, L"Button", Tr(st->lang, L"确定", L"OK"),
                                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                           rOk.left, rOk.top, rOk.right - rOk.left, rOk.bottom - rOk.top,
                                           d, reinterpret_cast<HMENU>(IDOK), GetModuleHandleW(nullptr), nullptr);
                SendMessageW(bOk, WM_SETFONT, f, TRUE);
                const auto rCan = Units(d, 152, 42, 48, 16);
                HWND bCan = CreateWindowExW(0, L"Button", Tr(st->lang, L"取消", L"Cancel"),
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                            rCan.left, rCan.top, rCan.right - rCan.left, rCan.bottom - rCan.top,
                                            d, reinterpret_cast<HMENU>(IDCANCEL), GetModuleHandleW(nullptr), nullptr);
                SendMessageW(bCan, WM_SETFONT, f, TRUE);
                SetFocus(ed);
                SendMessageW(ed, EM_SETSEL, 0, -1);
                return FALSE;
            }
            if (!st) return FALSE;
            if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
                *st->value = dialog_layout::Caption(GetDlgItem(d, 101));
                st->ok = true;
                EndDialog(d, IDOK);
                return TRUE;
            }
            if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
                EndDialog(d, IDCANCEL);
                return TRUE;
            }
            return FALSE;
        }, reinterpret_cast<LPARAM>(&state));
    return state.ok;
}

struct Panel {
    Settings settings;
    std::function<BatterySnapshot()> snapshot;
    std::function<void(const BatteryDevice&)> select;
    std::function<void()> refresh;
    std::function<void(bool)> pause;
    std::function<void(const std::map<std::wstring, std::wstring>&, const std::vector<std::wstring>&)> updateMeta;
    std::vector<BatteryDevice> rows;
    bool paused = false;
};

void LayoutPanel(HWND d) {
    RECT r{};
    GetClientRect(d, &r);
    const auto margin = Units(d, 6, 6, 12, 43);
    const int width = r.right, height = r.bottom;
    const int listW = std::max<int>(100, width - 2 * margin.left);
    SetWindowPos(GetDlgItem(d, IDC_PANEL_LIST), nullptr, margin.left, margin.top,
                 listW, std::max<int>(60, height - margin.bottom), SWP_NOZORDER);
    RECT list{};
    GetClientRect(GetDlgItem(d, IDC_PANEL_LIST), &list);
    const int shares[] = {30, 39, 21, 10};
    int used = 0;
    for (int i = 0; i < 4; ++i) {
        const int column = i == 3 ? std::max<int>(30, list.right - 4 - used) : (list.right - 4) * shares[i] / 100;
        ListView_SetColumnWidth(GetDlgItem(d, IDC_PANEL_LIST), i, column);
        used += column;
    }
    const auto foot = Units(d, 6, 201, 408, 14);
    const int btnY = height - Units(d, 0, 0, 0, 23).bottom;
    SetWindowPos(GetDlgItem(d, IDC_PANEL_STATUS), nullptr, foot.left,
                 height - Units(d, 0, 0, 0, 41).bottom, listW, foot.bottom - foot.top, SWP_NOZORDER);

    const int gap = Units(d, 0, 0, 6, 0).right;
    const int btnH = Units(d, 0, 0, 0, 16).bottom;
    const auto btnWidth = [&](int id) {
        const int dluW = std::max(50, dialog_layout::TextWidth(d, id) + 14);
        return Units(d, 0, 0, dluW, 0).right;
    };
    int leftX = margin.left;
    for (int id : {IDC_PANEL_REFRESH, IDC_PANEL_PAUSE, IDC_PANEL_TOGGLE, IDC_PANEL_COPY_DIAG}) {
        HWND btn = GetDlgItem(d, id);
        if (!btn) continue;
        const int bw = btnWidth(id);
        SetWindowPos(btn, nullptr, leftX, btnY, bw, btnH, SWP_NOZORDER);
        leftX += bw + gap;
    }
    // Keep Close button right-aligned and DPI-sized at any window width.
    if (HWND closeBtn = GetDlgItem(d, 2)) {
        const int bw = btnWidth(2);
        SetWindowPos(closeBtn, nullptr, std::max<int>(leftX, static_cast<int>(width - margin.left - bw)), btnY, bw, btnH, SWP_NOZORDER);
    }
}

void PresentPanel(HWND d, Panel& c) {
    const auto l = c.settings.language;
    SetWindowTextW(d, Tr(l, L"设备电量 — TrayIndicator", L"Device battery — TrayIndicator"));
    SetDlgItemTextW(d, IDC_PANEL_REFRESH, Tr(l, L"刷新", L"Refresh"));
    SetDlgItemTextW(d, IDC_PANEL_PAUSE, c.paused ? Tr(l, L"继续采集", L"Resume") : Tr(l, L"暂停采集", L"Pause"));
    SetDlgItemTextW(d, IDC_PANEL_TOGGLE, Tr(l, L"切换托盘显示", L"Toggle tray display"));
    SetDlgItemTextW(d, IDC_PANEL_COPY_DIAG, Tr(l, L"复制诊断", L"Copy diagnostics"));
    SetDlgItemTextW(d, 2, Tr(l, L"关闭", L"Close"));

    const wchar_t* columns[] = {
        Tr(l, L"设备", L"Device"), Tr(l, L"电量", L"Battery"),
        Tr(l, L"来源", L"Source"), Tr(l, L"采集于", L"Observed")
    };
    auto list = GetDlgItem(d, IDC_PANEL_LIST);
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT;
        col.pszText = const_cast<LPWSTR>(columns[i]);
        ListView_SetColumn(list, i, &col);
    }
    auto snapshot = c.snapshot();
    std::wstring selected;
    const int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (index >= 0 && index < static_cast<int>(c.rows.size())) selected = c.rows[index].id;
    if (selected.empty()) selected = c.settings.batteryDeviceId;

    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    c.rows.clear();
    for (auto& device : snapshot.devices) {
        if (std::find(c.settings.hiddenBatteryIds.begin(), c.settings.hiddenBatteryIds.end(), device.id) !=
            c.settings.hiddenBatteryIds.end()) continue;
        c.rows.push_back(std::move(device));
    }
    const ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < c.rows.size(); ++i) {
        const auto& device = c.rows[i];
        auto name = DeviceName(device, l, &c.settings.batteryAliases);
        if (device.disconnected) name += Tr(l, L"（上次已知）", L" (last known)");
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = name.data();
        ListView_InsertItem(list, &item);
        auto battery = DescribeBattery(device, l);
        ListView_SetItemText(list, static_cast<int>(i), 1, battery.data());
        ListView_SetItemText(list, static_cast<int>(i), 2, const_cast<LPWSTR>(device.source.c_str()));
        const auto secs = device.readAt && now >= device.readAt ? (now - device.readAt) / 1000 : 0;
        auto age = std::to_wstring(secs) + Tr(l, L" 秒前", L" s ago");
        ListView_SetItemText(list, static_cast<int>(i), 3, age.data());
        if (device.id == selected)
            ListView_SetItemState(list, static_cast<int>(i), LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);

    const wchar_t* status = c.paused ? Tr(l, L"已暂停采集，当前显示上次读数。", L"Paused; showing the last readings.")
        : !snapshot.error.empty() ? Tr(l, L"采集失败，保留上次读数。", L"Scan failed; showing the last readings.")
        : snapshot.scanning ? Tr(l, L"正在检测设备…", L"Detecting devices...")
        : c.rows.empty() ? Tr(l, L"未发现已连接的无线设备。", L"No connected wireless devices found.")
        : Tr(l, L"双击或点按钮切换托盘显示；右键设备可重命名或隐藏。",
             L"Double-click to toggle tray display; right-click a device to rename or hide.");
    SetDlgItemTextW(d, IDC_PANEL_STATUS, status);
}

INT_PTR CALLBACK PanelProc(HWND d, UINT message, WPARAM wp, LPARAM lp) {
    auto* c = reinterpret_cast<Panel*>(GetWindowLongPtrW(d, GWLP_USERDATA));
    if (message == WM_INITDIALOG) {
        c = reinterpret_cast<Panel*>(lp);
        SetWindowLongPtrW(d, GWLP_USERDATA, lp);
        panel = d;
        ApplyWindowChromeTheme(d);
        auto list = GetDlgItem(d, IDC_PANEL_LIST);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        const int widths[] = {230, 320, 190, 100};
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW col{};
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.cx = widths[i];
            col.pszText = const_cast<LPWSTR>(L"");
            ListView_InsertColumn(list, i, &col);
        }
        auto font = SendMessageW(d, WM_GETFONT, 0, 0);
        auto r = Units(d, 150, 219, 104, 16);
        HWND bToggle = CreateWindowExW(0, L"Button", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                       r.left, r.top, r.right - r.left, r.bottom - r.top, d,
                                       reinterpret_cast<HMENU>(IDC_PANEL_TOGGLE), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(bToggle, WM_SETFONT, font, TRUE);
        auto rDiag = Units(d, 260, 219, 82, 16);
        HWND bDiag = CreateWindowExW(0, L"Button", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     rDiag.left, rDiag.top, rDiag.right - rDiag.left, rDiag.bottom - rDiag.top, d,
                                     reinterpret_cast<HMENU>(IDC_PANEL_COPY_DIAG), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(bDiag, WM_SETFONT, font, TRUE);
        PresentPanel(d, *c);
        LayoutPanel(d);
        RECT pr{};
        GetWindowRect(d, &pr);
        const int pw = pr.right - pr.left, ph = pr.bottom - pr.top;
        POINT pt{};
        GetCursorPos(&pt);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            const int margin = MulDiv(10, static_cast<int>(GetDpiForWindow(d) ? GetDpiForWindow(d) : 96), 96);
            const int px = std::max<int>(mi.rcWork.left, mi.rcWork.right - pw - margin);
            const int py = std::max<int>(mi.rcWork.top, mi.rcWork.bottom - ph - margin);
            SetWindowPos(d, nullptr, px, py, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        SetTimer(d, 1, 1000, nullptr);
        return TRUE;
    }
    if (!c) return FALSE;
    if (message == WM_TIMER && wp == 1) {
        // Keep the "Observed N s ago" column live without re-scanning.
        auto list = GetDlgItem(d, IDC_PANEL_LIST);
        const ULONGLONG now = GetTickCount64();
        const auto l = c->settings.language;
        for (size_t i = 0; i < c->rows.size(); ++i) {
            const auto secs = c->rows[i].readAt && now >= c->rows[i].readAt ? (now - c->rows[i].readAt) / 1000 : 0;
            auto age = std::to_wstring(secs) + Tr(l, L" 秒前", L" s ago");
            ListView_SetItemText(list, static_cast<int>(i), 3, age.data());
        }
        return TRUE;
    }
    if (message == WM_SIZE) { LayoutPanel(d); return TRUE; }
    if (message == WM_DPICHANGED) {
        PostMessageW(d, kAfterDpiChanged, wp, 0);
        return FALSE;
    }
    if (message == kAfterDpiChanged) {
        const auto font = SendMessageW(d, WM_GETFONT, 0, 0);
        if (font) {
            for (int id : {IDC_PANEL_TOGGLE, IDC_PANEL_COPY_DIAG}) {
                if (HWND btn = GetDlgItem(d, id)) SendMessageW(btn, WM_SETFONT, font, FALSE);
            }
        }
        LayoutPanel(d);
        RedrawWindow(d, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        return TRUE;
    }
    if (message == WM_GETMINMAXINFO) {
        auto* min = reinterpret_cast<MINMAXINFO*>(lp);
        auto r = Units(d, 0, 0, 440, 200);
        AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongPtrW(d, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(d, GWL_EXSTYLE)));
        min->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
        return TRUE;
    }
    if (message == WM_NOTIFY && reinterpret_cast<NMHDR*>(lp)->idFrom == IDC_PANEL_LIST &&
        reinterpret_cast<NMHDR*>(lp)->code == NM_RCLICK) {
        const auto l = c->settings.language;
        const int idx = ListView_GetNextItem(GetDlgItem(d, IDC_PANEL_LIST), -1, LVNI_SELECTED);
        HMENU menu = CreatePopupMenu();
        if (menu) {
            if (idx >= 0 && idx < static_cast<int>(c->rows.size())) {
                AppendMenuW(menu, MF_STRING, 5001, Tr(l, L"切换托盘显示", L"Toggle tray display"));
                AppendMenuW(menu, MF_STRING, 5002, Tr(l, L"重命名别名…", L"Rename alias..."));
                if (c->settings.batteryAliases.contains(c->rows[idx].id))
                    AppendMenuW(menu, MF_STRING, 5003, Tr(l, L"恢复原始名称", L"Clear alias"));
                AppendMenuW(menu, MF_STRING, 5004, Tr(l, L"隐藏此设备", L"Hide device"));
            }
            if (!c->settings.hiddenBatteryIds.empty()) {
                if (GetMenuItemCount(menu) > 0) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, 5005, Tr(l, L"显示所有已隐藏设备", L"Unhide all devices"));
            }
            if (GetMenuItemCount(menu) > 0) {
                POINT pt{};
                GetCursorPos(&pt);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, d, nullptr);
                if (cmd == 5001 && idx >= 0) {
                    auto device = c->rows[idx];
                    if (device.id == c->settings.batteryDeviceId) device = {};
                    c->select(device);
                } else if (cmd == 5002 && idx >= 0) {
                    std::wstring alias = DeviceName(c->rows[idx], l, &c->settings.batteryAliases);
                    if (PromptAliasDialog(d, l, alias)) {
                        if (alias.empty()) c->settings.batteryAliases.erase(c->rows[idx].id);
                        else c->settings.batteryAliases[c->rows[idx].id] = alias;
                        if (c->updateMeta) c->updateMeta(c->settings.batteryAliases, c->settings.hiddenBatteryIds);
                        PresentPanel(d, *c);
                    }
                } else if (cmd == 5003 && idx >= 0) {
                    c->settings.batteryAliases.erase(c->rows[idx].id);
                    if (c->updateMeta) c->updateMeta(c->settings.batteryAliases, c->settings.hiddenBatteryIds);
                    PresentPanel(d, *c);
                } else if (cmd == 5004 && idx >= 0) {
                    c->settings.hiddenBatteryIds.push_back(c->rows[idx].id);
                    if (c->updateMeta) c->updateMeta(c->settings.batteryAliases, c->settings.hiddenBatteryIds);
                    PresentPanel(d, *c);
                } else if (cmd == 5005) {
                    c->settings.hiddenBatteryIds.clear();
                    if (c->updateMeta) c->updateMeta(c->settings.batteryAliases, c->settings.hiddenBatteryIds);
                    PresentPanel(d, *c);
                }
            }
            DestroyMenu(menu);
        }
        return TRUE;
    }

    bool activate = message == WM_COMMAND && LOWORD(wp) == IDC_PANEL_TOGGLE;
    if (message == WM_NOTIFY && reinterpret_cast<NMHDR*>(lp)->idFrom == IDC_PANEL_LIST &&
        reinterpret_cast<NMHDR*>(lp)->code == NM_DBLCLK) activate = true;
    if (activate) {
        const int index = ListView_GetNextItem(GetDlgItem(d, IDC_PANEL_LIST), -1, LVNI_SELECTED);
        if (index >= 0 && index < static_cast<int>(c->rows.size())) {
            auto device = c->rows[index];
            if (device.id == c->settings.batteryDeviceId) device = {};
            c->select(device);
        }
        return TRUE;
    }
    if (message == WM_COMMAND) {
        switch (LOWORD(wp)) {
        case IDC_PANEL_REFRESH: c->refresh(); return TRUE;
        case IDC_PANEL_PAUSE: c->pause(!c->paused); return TRUE;
        case IDC_PANEL_COPY_DIAG: {
            const auto report = FormatBatteryDiagnosticReport(c->snapshot());
            if (CopyTextToClipboard(d, report)) {
                SetDlgItemTextW(d, IDC_PANEL_STATUS, Tr(c->settings.language,
                                                        L"已复制脱敏诊断报告到剪贴板。",
                                                        L"Copied anonymized diagnostic report to clipboard."));
            }
            return TRUE;
        }
        case 2: DestroyWindow(d); return TRUE;
        }
    }
    if (message == WM_CLOSE) { DestroyWindow(d); return TRUE; }
    if (message == WM_DESTROY) {
        KillTimer(d, 1);
        panel = nullptr;
        delete c;
        SetWindowLongPtrW(d, GWLP_USERDATA, 0);
        return TRUE;
    }
    return FALSE;
}
}

bool CaptureKeyInput(DWORD key, DWORD scan, DWORD flags, bool down, bool up) {
    if (key >= capturedDown.size() || (flags & LLKHF_INJECTED)) return false;
    if (capturedDown[key]) { if (up) capturedDown[key] = false; return true; }
    if (!captureOwner) return false;
    if (!IsWindow(captureOwner) || GetAncestor(GetForegroundWindow(), GA_ROOT) != captureOwner) {
        EndCapture(captureOwner);
        return false;
    }
    if (captureInitiallyHeld[key]) { if (up) captureInitiallyHeld[key] = false; return false; }
    if (down) {
        auto owner = captureOwner;
        captureOwner = nullptr;
        capturedDown[key] = true;
        PostMessageW(owner, kCapturedKey, key == VK_ESCAPE ? 0 : key,
                     static_cast<LPARAM>((scan & 0xffff) | (flags << 16)));
        return true;
    }
    return false;
}

bool EditSettings(HWND owner, Settings& draft, DLGPROC generalProc, std::function<bool(HWND, const Settings&)> commit) {
    if (advanced && IsWindow(advanced)) {
        ShowWindow(advanced, SW_SHOWNORMAL);
        SetForegroundWindow(advanced);
        return false;
    }
    Advanced state;
    state.draft = draft;
    state.receiver = owner;
    state.generalProc = generalProc;
    state.commit = std::move(commit);
    // Pass nullptr as Win32 owner so the dialog does not inherit the hidden layered
    // OSD overlay's HWND_TOPMOST or (0,0)/corner position.
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, AdvancedProc,
                    reinterpret_cast<LPARAM>(&state));
    if (state.accepted) draft = state.draft;
    return state.accepted;
}

std::wstring DeviceName(const BatteryDevice& d, UiLanguage l, const std::map<std::wstring, std::wstring>* aliases) {
    if (aliases) {
        if (auto it = aliases->find(d.id); it != aliases->end() && !it->second.empty()) return it->second;
    }
    if (d.id == L"sys:battery") return Tr(l, L"系统电池", L"System Battery");
    if (d.source == L"Windows HID" && d.kind == BatteryKind::Keyboard) return d.name + Tr(l, L"（键盘）", L" (Keyboard)");
    if (d.source == L"Windows HID" && d.kind == BatteryKind::Mouse) return d.name + Tr(l, L"（鼠标）", L" (Mouse)");
    return d.name;
}

void LocalizeAuxiliary(UiLanguage language) {
    if (advanced) SendMessageW(advanced, WM_APP + 1, static_cast<WPARAM>(language), 0);
    if (panel) {
        auto* c = reinterpret_cast<Panel*>(GetWindowLongPtrW(panel, GWLP_USERDATA));
        if (c) { c->settings.language = language; PresentPanel(panel, *c); LayoutPanel(panel); }
    }
}

std::wstring DescribeBattery(const BatteryDevice& d, UiLanguage l) {
    std::wstring text = d.percent < 0 ? Tr(l, L"电量未知", L"Battery unknown") : std::to_wstring(d.percent) + L"%";
    if (d.percent < 0 && d.source == L"Windows HID") text += Tr(l, L"（设备未报告）", L" (not reported by device)");
    if (d.percent < 0 && d.source == L"USB receiver") text += Tr(l, L"（接收器未上报子设备电量）", L" (receiver has no per-device battery data)");
    if (d.percent < 0 && d.source == L"Windows PnP" && d.kind == BatteryKind::Phone) text += Tr(l, L"（等待 Android 连接）", L" (awaiting Android connection)");
    if (d.approximate && d.percent >= 0) text += Tr(l, L"（约）", L" (approx.)");
    if (d.charging) text += Tr(l, L" · 充电中", L" · Charging");
    if (!d.components.empty()) {
        text.clear();
        for (const auto& p : d.components) {
            if (!text.empty()) text += L" / ";
            text += p.name == L"left" ? Tr(l, L"左耳 ", L"L ")
                  : p.name == L"right" ? Tr(l, L"右耳 ", L"R ") : Tr(l, L"充电盒 ", L"Case ");
            text += p.percent < 0 ? L"?" : std::to_wstring(p.percent) + L"%";
            if (p.charging) text += Tr(l, L" 充电", L" charging");
        }
    }
    if (d.secondsLeft >= 0) {
        const int totalMins = static_cast<int>(d.secondsLeft / 60.0 + 0.5);
        const int hours = totalMins / 60;
        const int mins = totalMins % 60;
        if (hours < 1) {
            text += Tr(l, L" · 约余 ", L" · ~") + std::to_wstring(std::max(1, mins)) + Tr(l, L" 分钟", L" min left");
        } else {
            text += Tr(l, L" · 约余 ", L" · ~") + std::to_wstring(hours) + Tr(l, L" 小时 ", L" h ") +
                    std::to_wstring(mins) + Tr(l, L" 分", L" m");
        }
    }
    return text;
}

bool SystemDark(bool taskbar) {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 taskbar ? L"SystemUsesLightTheme" : L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return !light;
}

bool IsHighContrast() {
    HIGHCONTRASTW hc{sizeof(hc)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void ApplyWindowChromeTheme(HWND hwnd) {
    if (!hwnd || IsHighContrast() || !SystemDark(false)) return;
    const BOOL dark = TRUE;
    // Attribute 20 on Win10 20H1+/Win11, fallback to legacy attribute 19 on Win10 1809–19H2.
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
}

COLORREF ResolveActiveIconColor(const std::wstring& mode, bool darkTaskbar) {
    const COLORREF mono = darkTaskbar ? RGB(0xFE, 0xFE, 0xFE) : RGB(0x30, 0x30, 0x30);
    if (_wcsicmp(mode.c_str(), L"Monochrome") == 0) return mono;
    if (_wcsicmp(mode.c_str(), L"Accent") == 0) {
        COLORREF accent = 0;
        return ReadSystemAccent(darkTaskbar, accent) ? EnsureReadableAccent(accent, darkTaskbar) : mono;
    }
    if (mode.size() == 7 && mode[0] == L'#') {
        wchar_t* end = nullptr;
        const unsigned long rgb = wcstoul(mode.c_str() + 1, &end, 16);
        if (end && *end == 0) return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    }
    return RGB(0x42, 0xCA, 0x00);
}

HICON KeyIcon(wchar_t letter, bool on, bool dark, const std::wstring& activeColor) {
    const int key = letter == L'C' ? 0 : letter == L'N' ? 1 : 2;
    const int resource = 3100 + key * 3 + (on ? 0 : dark ? 1 : 2);
    const int size = TrayIconSize();
    auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource),
                                              IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    if (on && icon) icon = RecolorOnIcon(icon, ResolveActiveIconColor(activeColor, dark));
    return icon;
}

void ShowBatteryPanel(HWND owner, const Settings& settings,
                      std::function<BatterySnapshot()> snapshot,
                      std::function<void(const BatteryDevice&)> select,
                      std::function<void()> refresh,
                      std::function<void(bool)> pause,
                      std::function<void(const std::map<std::wstring, std::wstring>&, const std::vector<std::wstring>&)> updateMeta) {
    (void)owner;
    if (!panel) {
        auto* c = new Panel{settings, std::move(snapshot), std::move(select), std::move(refresh),
                            std::move(pause), std::move(updateMeta)};
        if (!CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_BATTERY_PANEL), nullptr,
                                PanelProc, reinterpret_cast<LPARAM>(c))) {
            delete c;
            return;
        }
    }
    ShowWindow(panel, SW_SHOWNORMAL);
    SetForegroundWindow(panel);
}

void UpdateBatteryPanel(const Settings& settings, bool paused) {
    if (panel) {
        auto* c = reinterpret_cast<Panel*>(GetWindowLongPtrW(panel, GWLP_USERDATA));
        if (c) { c->settings = settings; c->paused = paused; PresentPanel(panel, *c); }
    }
}

void CloseBatteryPanel() { if (panel) DestroyWindow(panel); }
bool HandleAuxiliaryMessage(MSG& message) { return panel && IsDialogMessageW(panel, &message); }
HWND ActiveSettingsWindow() { return (advanced && IsWindow(advanced) && IsWindowVisible(advanced)) ? advanced : nullptr; }
}
