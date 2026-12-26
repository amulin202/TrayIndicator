#pragma once
#include <windows.h>
#include <string>

namespace indicator {
inline bool AtomicWriteBytes(const std::wstring& path, const std::string& bytes) {
    const auto temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(GetTickCount64()) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD count = 0;
    bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) != FALSE &&
              count == bytes.size();
    if (ok) ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (ok) ok = MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!ok) DeleteFileW(temp.c_str());
    return ok;
}

inline bool ReadFileBytes(const std::wstring& path, std::string& out, size_t maxBytes = 4 * 1024 * 1024) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(file, &sz) || sz.QuadPart < 0 || static_cast<unsigned long long>(sz.QuadPart) > maxBytes) {
        CloseHandle(file);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    size_t done = 0;
    while (done < out.size()) {
        DWORD chunk = 0;
        if (!ReadFile(file, out.data() + done, static_cast<DWORD>(out.size() - done), &chunk, nullptr) || !chunk) {
            CloseHandle(file);
            out.clear();
            return false;
        }
        done += chunk;
    }
    CloseHandle(file);
    return true;
}
}
