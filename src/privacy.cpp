#define NOMINMAX
#include "privacy.h"
#include "battery.h"
#include "storage.h"
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <map>
#include <winver.h>
#pragma comment(lib,"version.lib")

namespace indicator {
namespace {
constexpr auto kHiddenProperty=L"TrayIndicator.HiddenWindow";
std::wstring Lower(std::wstring text){for(auto& c:text)c=static_cast<wchar_t>(towlower(c));return text;}
std::wstring RecoveryPath(){auto dir=BatteryDataDirectory();return dir.empty()?L"":dir+L"\\hidden-windows.txt";}
std::wstring ProcessPath(DWORD pid){
    auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);if(!process)return {};
    std::wstring path(32768,L'\0');DWORD size=static_cast<DWORD>(path.size());
    const bool ok=QueryFullProcessImageNameW(process,0,path.data(),&size)!=FALSE;CloseHandle(process);
    if(!ok)return {};path.resize(size);return Lower(path);
}
DWORD WindowProcess(HWND window){
    DWORD pid=0;GetWindowThreadProcessId(window,&pid);const auto path=ProcessPath(pid);
    if(path.substr(path.find_last_of(L"\\/")+1)!=L"applicationframehost.exe")return pid;
    struct Child{DWORD host,application;};Child child{pid,0};
    EnumChildWindows(window,[](HWND control,LPARAM data)->BOOL{auto& c=*reinterpret_cast<Child*>(data);wchar_t name[128]{};GetClassNameW(control,name,128);DWORD pid=0;GetWindowThreadProcessId(control,&pid);
        if(pid!=c.host&&_wcsicmp(name,L"Windows.UI.Core.CoreWindow")==0){c.application=pid;return FALSE;}return TRUE;},reinterpret_cast<LPARAM>(&child));
    return child.application?child.application:pid;
}
bool Candidate(HWND window){
    DWORD pid=0;GetWindowThreadProcessId(window,&pid);
    if(!IsWindowVisible(window)||pid==GetCurrentProcessId()||window==GetShellWindow()||window==GetDesktopWindow())return false;
    if(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOOLWINDOW)return false;
    wchar_t type[128]{};GetClassNameW(window,type,128);
    for(auto name:{L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",L"NotifyIconOverflowWindow",L"Progman",L"WorkerW",L"#32768"})
        if(_wcsicmp(type,name)==0)return false;
    return true;
}
bool Matches(HWND window,const Settings& settings){
    const auto pid=WindowProcess(window);const auto path=ProcessPath(pid);
    const auto split=path.find_last_of(L"\\/");const auto name=path.substr(split==path.npos?0:split+1);
    for(const auto& rule:settings.bossProcesses){const auto wanted=Lower(rule);if((wanted.find_first_of(L"\\/")==wanted.npos?name:path)==wanted)return true;}
    wchar_t title[4096]{};GetWindowTextW(window,title,4096);const auto text=Lower(title);
    for(const auto& rule:settings.bossTitles)if(!rule.empty()&&text.find(Lower(rule))!=text.npos)return true;
    return false;
}
std::vector<BYTE> UserSid(HANDLE process){
    HANDLE token=nullptr;if(!OpenProcessToken(process,TOKEN_QUERY,&token))return {};
    DWORD size=0;GetTokenInformation(token,TokenUser,nullptr,0,&size);std::vector<BYTE> bytes(size);
    const bool valid=size&&GetTokenInformation(token,TokenUser,bytes.data(),size,&size);CloseHandle(token);if(!valid)bytes.clear();return bytes;
}
std::wstring ApplicationName(const std::wstring& path,const std::wstring& fallback){
    DWORD ignored=0,size=GetFileVersionInfoSizeW(path.c_str(),&ignored);if(!size||size>4*1024*1024)return fallback;
    std::vector<BYTE> bytes(size);if(!GetFileVersionInfoW(path.c_str(),0,size,bytes.data()))return fallback;
    struct Language{WORD language,codepage;};Language* languages=nullptr;UINT count=0;
    if(!VerQueryValueW(bytes.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&languages),&count))return fallback;
    for(UINT i=0;i<count/sizeof(Language);++i){wchar_t query[128]{};swprintf_s(query,L"\\StringFileInfo\\%04x%04x\\FileDescription",languages[i].language,languages[i].codepage);
        wchar_t* text=nullptr;UINT length=0;if(VerQueryValueW(bytes.data(),query,reinterpret_cast<void**>(&text),&length)&&length>1)return text;}
    return fallback;
}
}
std::vector<UserApplication> EnumerateUserApplications(){
    struct Search{DWORD session;std::vector<BYTE> sid;std::map<std::wstring,UserApplication> apps;std::map<DWORD,bool> seen;};
    Search search{};ProcessIdToSessionId(GetCurrentProcessId(),&search.session);search.sid=UserSid(GetCurrentProcess());if(search.sid.empty())return {};
    EnumWindows([](HWND window,LPARAM data)->BOOL{
        auto& s=*reinterpret_cast<Search*>(data);if(!Candidate(window))return TRUE;
        wchar_t title[4096]{};GetWindowTextW(window,title,4096);if(!*title)return TRUE;
        DWORD pid=WindowProcess(window),session=0;if(s.seen.contains(pid))return TRUE;s.seen[pid]=true;
        if(!ProcessIdToSessionId(pid,&session)||session!=s.session)return TRUE;
        auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);if(!process)return TRUE;auto sid=UserSid(process);CloseHandle(process);
        if(sid.empty()||!EqualSid(reinterpret_cast<TOKEN_USER*>(s.sid.data())->User.Sid,reinterpret_cast<TOKEN_USER*>(sid.data())->User.Sid))return TRUE;
        const auto path=ProcessPath(pid);if(path.empty())return TRUE;const auto name=path.substr(path.find_last_of(L"\\/")+1);
        for(auto shell:{L"shellexperiencehost.exe",L"startmenuexperiencehost.exe",L"searchhost.exe",L"searchapp.exe",L"textinputhost.exe",L"lockapp.exe",L"sihost.exe",L"applicationframehost.exe"})if(name==shell)return TRUE;
        s.apps.try_emplace(path,UserApplication{path,ApplicationName(path,title),pid});return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    std::vector<UserApplication> result;for(auto& [path,app]:search.apps)result.push_back(std::move(app));
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});return result;
}
bool WindowPrivacy::Same(const Entry& entry){
    DWORD pid=0;GetWindowThreadProcessId(entry.window,&pid);
    return pid==entry.pid&&reinterpret_cast<ULONG_PTR>(GetPropW(entry.window,kHiddenProperty))==entry.tag;
}
bool WindowPrivacy::Save() const {
    const auto path=RecoveryPath();if(path.empty())return false;
    if(hidden_.empty()){return DeleteFileW(path.c_str())||GetLastError()==ERROR_FILE_NOT_FOUND;}
    const auto dir=BatteryDataDirectory();if(!CreateDirectoryW(dir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    std::ostringstream data;data<<"TrayIndicator hidden windows v1\n";
    for(const auto& entry:hidden_)data<<reinterpret_cast<ULONG_PTR>(entry.window)<<' '<<entry.pid<<' '<<entry.show<<' '<<entry.tag<<'\n';
    return AtomicWriteBytes(path,data.str());
}
bool WindowPrivacy::Toggle(const Settings& settings){
    Poll();
    if(!hidden_.empty()){Restore();return true;}
    std::vector<HWND> targets;
    if(settings.bossForeground){auto window=GetAncestor(GetForegroundWindow(),GA_ROOT);if(Candidate(window))targets.push_back(window);}
    struct Search {const Settings& settings;std::vector<HWND>& targets;};Search search{settings,targets};
    if(!settings.bossProcesses.empty()||!settings.bossTitles.empty())EnumWindows([](HWND window,LPARAM data)->BOOL{
        auto& search=*reinterpret_cast<Search*>(data);if(Candidate(window)&&Matches(window,search.settings))search.targets.push_back(window);return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    std::sort(targets.begin(),targets.end());targets.erase(std::unique(targets.begin(),targets.end()),targets.end());
    const DWORD tag=(GetTickCount()^GetCurrentProcessId())|1;
    for(auto window:targets){
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);WINDOWPLACEMENT placement{sizeof(placement)};
        if(!GetWindowPlacement(window,&placement)||!SetPropW(window,kHiddenProperty,reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(tag))))continue;
        hidden_.push_back({window,pid,static_cast<int>(placement.showCmd),tag});
    }
    if(hidden_.empty())return true;
    if(!Save()){for(const auto& entry:hidden_)if(Same(entry))RemovePropW(entry.window,kHiddenProperty);hidden_.clear();return false;}
    for(const auto& entry:hidden_)if(Same(entry)){
        DWORD_PTR ignored=0;SendMessageTimeoutW(entry.window,WM_CANCELMODE,0,0,SMTO_ABORTIFHUNG,30,&ignored);
        ShowWindowAsync(entry.window,SW_HIDE);
    }
    restoring_=false;return true;
}
void WindowPrivacy::Restore(){
    restoring_=true;
    for(const auto& entry:hidden_)if(Same(entry)){
        // Queue the restore even if an earlier asynchronous hide is still pending.
        // The target then receives hide followed by show in the same order.
        int show=entry.show==SW_SHOWMINIMIZED||entry.show==SW_MINIMIZE?SW_SHOWMINNOACTIVE:entry.show==SW_SHOWMAXIMIZED?SW_SHOWMAXIMIZED:SW_SHOWNOACTIVATE;
        ShowWindowAsync(entry.window,show);
    }
    Poll();
}
void WindowPrivacy::Poll(){
    const auto before=hidden_.size();
    std::erase_if(hidden_,[&](const Entry& entry){
        if(!Same(entry))return true;
        if(restoring_&&IsWindowVisible(entry.window)){RemovePropW(entry.window,kHiddenProperty);return true;}
        return false;
    });
    if(hidden_.size()!=before)Save();if(hidden_.empty())restoring_=false;
}
void WindowPrivacy::Recover(){
    const auto path=RecoveryPath();if(path.empty())return;
    std::ifstream input{std::filesystem::path(path)};std::string header;if(!std::getline(input,header)||header!="TrayIndicator hidden windows v1")return;
    ULONG_PTR window=0;DWORD pid=0,tag=0;int show=0;
    while(hidden_.size()<256&&input>>window>>pid>>show>>tag){
        Entry entry{reinterpret_cast<HWND>(window),pid,show,tag};if(Same(entry))hidden_.push_back(entry);
    }
    if(hidden_.empty())DeleteFileW(path.c_str());else Restore();
}
}
