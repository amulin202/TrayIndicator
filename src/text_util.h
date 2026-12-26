#pragma once
#include <windows.h>
#include <shlobj.h>
#include <cwctype>
#include <string>

namespace indicator {
inline std::wstring ToLower(std::wstring text) {
    for (auto& ch : text) ch = static_cast<wchar_t>(towlower(ch));
    return text;
}

inline std::wstring ToUpper(std::wstring text) {
    for (auto& ch : text) ch = static_cast<wchar_t>(towupper(ch));
    return text;
}

inline std::wstring ParentDirectory(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}

inline std::wstring FileNamePart(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

inline bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    const int rc = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    return rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS;
}
}
