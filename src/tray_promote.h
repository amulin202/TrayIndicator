#pragma once
#include <windows.h>
#include <set>
#include <string>
#include <vector>

namespace indicator {
// Adapted from CapsNumTray's TrayIconPromoter.cs (MIT).
// Promotes this executable's Windows 11 22H2+ NotifyIconSettings subkeys on
// first registration while strictly respecting an explicit IsPromoted=0 choice.
class TrayIconPromoter {
public:
    static bool IsWindows11() {
        DWORD build = 0, size = sizeof(build);
        wchar_t text[32]{};
        DWORD textSize = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                         L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, text, &textSize) == ERROR_SUCCESS) {
            build = static_cast<DWORD>(_wtoi(text));
        }
        (void)size;
        return build >= 22000;
    }

    static std::set<std::wstring> CaptureBaseline() {
        std::set<std::wstring> keys;
        if (!IsWindows11()) return keys;
        HKEY root = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) != ERROR_SUCCESS)
            return keys;
        wchar_t name[256]{};
        for (DWORD idx = 0;; ++idx) {
            DWORD len = _countof(name);
            if (RegEnumKeyExW(root, idx, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            keys.emplace(name, len);
        }
        RegCloseKey(root);
        return keys;
    }

    static bool TryPromote(const std::wstring& exePath, const std::set<std::wstring>* baseline) {
        if (!IsWindows11() || exePath.empty()) return false;
        HKEY root = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) != ERROR_SUCCESS)
            return false;
        bool identified = false;
        std::vector<std::wstring> orphans;
        wchar_t subName[256]{};
        for (DWORD idx = 0;; ++idx) {
            DWORD len = _countof(subName);
            if (RegEnumKeyExW(root, idx, subName, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY sub = nullptr;
            if (RegOpenKeyExW(root, subName, 0, KEY_READ | KEY_SET_VALUE, &sub) != ERROR_SUCCESS) continue;
            wchar_t path[1024]{};
            DWORD type = 0, cb = sizeof(path) - sizeof(wchar_t);
            const bool hasPath = RegQueryValueExW(sub, L"ExecutablePath", nullptr, &type,
                                                  reinterpret_cast<LPBYTE>(path), &cb) == ERROR_SUCCESS &&
                                 type == REG_SZ && path[0] != 0;
            if (hasPath) {
                if (_wcsicmp(path, exePath.c_str()) == 0) {
                    identified = true;
                    DWORD cur = 0, curCb = sizeof(cur), curType = 0;
                    const bool hasPromoted = RegQueryValueExW(sub, L"IsPromoted", nullptr, &curType,
                                                              reinterpret_cast<LPBYTE>(&cur), &curCb) == ERROR_SUCCESS &&
                                             curType == REG_DWORD;
                    if (!hasPromoted) {
                        DWORD one = 1;
                        RegSetValueExW(sub, L"IsPromoted", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
                    }
                }
            } else if (baseline && !baseline->contains(subName)) {
                DWORD snapType = 0, snapCb = 0;
                if (RegQueryValueExW(sub, L"IconSnapshot", nullptr, &snapType, nullptr, &snapCb) == ERROR_SUCCESS &&
                    snapType == REG_BINARY && snapCb > 0) {
                    orphans.emplace_back(subName, len);
                }
            }
            RegCloseKey(sub);
        }
        if (!identified && orphans.size() == 1) {
            HKEY sub = nullptr;
            if (RegOpenKeyExW(root, orphans[0].c_str(), 0, KEY_READ | KEY_SET_VALUE, &sub) == ERROR_SUCCESS) {
                DWORD cur = 0, curCb = sizeof(cur), curType = 0;
                const bool userHidden = RegQueryValueExW(sub, L"IsPromoted", nullptr, &curType,
                                                         reinterpret_cast<LPBYTE>(&cur), &curCb) == ERROR_SUCCESS &&
                                        curType == REG_DWORD && cur == 0;
                if (!userHidden) {
                    RegSetValueExW(sub, L"ExecutablePath", 0, REG_SZ,
                                   reinterpret_cast<const BYTE*>(exePath.c_str()),
                                   static_cast<DWORD>((exePath.size() + 1) * sizeof(wchar_t)));
                    DWORD one = 1;
                    RegSetValueExW(sub, L"IsPromoted", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
                }
                identified = true;
                RegCloseKey(sub);
            }
        }
        RegCloseKey(root);
        return identified;
    }
};
}
