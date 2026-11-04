#pragma once
#include <windows.h>
#include <winver.h>
#include <string>
namespace indicator {
inline std::wstring ProgramVersion(){
    auto instance=GetModuleHandleW(nullptr);auto resource=FindResourceW(instance,MAKEINTRESOURCEW(1),RT_VERSION);if(!resource)return {};
    auto loaded=LoadResource(instance,resource);auto bytes=LockResource(loaded);VS_FIXEDFILEINFO* version=nullptr;UINT size=0;
    if(!bytes||!VerQueryValueW(bytes,L"\\",reinterpret_cast<void**>(&version),&size)||size<sizeof(*version)||version->dwSignature!=0xfeef04bd)return {};
    return std::to_wstring(HIWORD(version->dwFileVersionMS))+L"."+std::to_wstring(LOWORD(version->dwFileVersionMS))+L"."+
        std::to_wstring(HIWORD(version->dwFileVersionLS))+L"."+std::to_wstring(LOWORD(version->dwFileVersionLS));
}
}
#pragma comment(lib,"version.lib")
