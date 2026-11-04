#include "config.h"
#include "com_support.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <io.h>
#include <utility>
#include <vector>
#include <algorithm>
#include <map>
#include "storage.h"
#include "battery.h"
#include <filesystem>

namespace indicator {
namespace {
std::wstring Read(const wchar_t* section, const wchar_t* key,
                  const wchar_t* fallback, const std::wstring& file) {
    if (file.empty()) return fallback;
    std::vector<wchar_t> value(512);
    for (;;) {
        const DWORD count = GetPrivateProfileStringW(section,key,fallback,value.data(),
                                                     static_cast<DWORD>(value.size()),file.c_str());
        if (count < value.size()-1 || value.size() >= 65536)
            return std::wstring(value.data(),count);
        value.resize(value.size()*2);
    }
}

std::wstring ConfigOverride(){std::vector<wchar_t> value(32768);auto n=GetEnvironmentVariableW(L"TRAYINDICATOR_CONFIG_PATH",value.data(),static_cast<DWORD>(value.size()));return n&&n<value.size()?std::wstring(value.data(),n):L"";}
std::wstring ConfigPath() {
    const auto overridePath=ConfigOverride();if(!overridePath.empty())return overridePath;
    const auto directory=BatteryDataDirectory();return (directory.empty()?ExecutableDirectory():directory)+L"\\config.ini";
}
std::wstring SettingsReadPath(){
    const auto path=ConfigPath();if(!ConfigOverride().empty()||GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return path;
    const auto directory=std::filesystem::path(ExecutableDirectory());
    const auto local=directory/L"config.ini";if(GetFileAttributesW(local.c_str())!=INVALID_FILE_ATTRIBUTES)return local.wstring();
    if(directory.filename()==L"x86"||directory.filename()==L"x64"){
        const auto legacy=directory.parent_path()/L"config.ini";if(GetFileAttributesW(legacy.c_str())!=INVALID_FILE_ATTRIBUTES)return legacy.wstring();}
    return path;
}
bool Commit(const std::vector<std::pair<std::wstring,std::wstring>>& values) {
    const auto path=ConfigPath();
    const auto source=SettingsReadPath();
    std::map<std::wstring,std::vector<std::pair<std::wstring,std::wstring>>> sections;
    std::vector<wchar_t> names(65536);
    GetPrivateProfileSectionNamesW(names.data(),static_cast<DWORD>(names.size()),source.c_str());
    for(const wchar_t* name=names.data();*name;name+=wcslen(name)+1){
        std::vector<wchar_t> data(65536);GetPrivateProfileSectionW(name,data.data(),static_cast<DWORD>(data.size()),source.c_str());
        auto& section=sections[_wcsicmp(name,L"Setting")==0?L"Setting":name];
        for(const wchar_t* item=data.data();*item;item+=wcslen(item)+1){const wchar_t* split=wcschr(item,L'=');if(split)section.emplace_back(std::wstring(item,split),split+1);}
    }
    auto& settings=sections[L"Setting"];
    for(const auto& [key,value]:values){
        settings.erase(std::remove_if(settings.begin(),settings.end(),[&](const auto& p){return _wcsicmp(p.first.c_str(),key.c_str())==0;}),settings.end());
        settings.emplace_back(key,value);
    }
    settings.erase(std::remove_if(settings.begin(),settings.end(),[](const auto& p){return _wcsicmp(p.first.c_str(),L"Language")==0||_wcsicmp(p.first.c_str(),L"PlaystationFull")==0;}),settings.end());
    std::wstring text=L"\ufeff";
    for(const auto& [section,items]:sections){text+=L"["+section+L"]\r\n";for(const auto& [key,value]:items){
        if(value.find_first_of(L"\r\n")!=std::wstring::npos)return false;text+=key+L"="+value+L"\r\n";}}
    CreateDirectoryW(std::filesystem::path(path).parent_path().c_str(),nullptr);
    if(!AtomicWriteBytes(path,std::string(reinterpret_cast<const char*>(text.data()),text.size()*sizeof(wchar_t))))return false;
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,path.c_str());return true;
}
}

std::wstring ExecutableDirectory() {
    std::vector<wchar_t> path(512);
    DWORD count = 0;
    for (;;) {
        count = GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
        if (!count) return L".";
        if (count < path.size()) break;
        if (path.size() >= 32768) return L".";
        path.resize(path.size()*2);
    }
    std::wstring result(path.data(),count);
    const auto slash = result.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : result.substr(0, slash);
}

Settings LoadSettings() {
    Settings s;
    const auto file = SettingsReadPath();
    const auto flag = [&](const wchar_t* key, bool fallback) {
        return Read(L"Setting", key, fallback ? L"1" : L"0", file) == L"1";
    };
    s.second = flag(L"Second", true);
    s.display = flag(L"Display", true);
    s.sound = flag(L"Sound", true);
    s.custom = flag(L"Custom", false);
    s.volume = flag(L"Volume", true);
    s.control = flag(L"Control", true);
    s.autoStart = flag(L"AutoStart", true);
    s.leftControl = flag(L"Rlctrl", true);
    s.language = Read(L"Setting",L"UiLanguage",L"zh-CN",file) == L"en-US"
        ? UiLanguage::English : UiLanguage::SimplifiedChinese;
    s.scrollKey = flag(L"Scrollkey", false);
    s.numLockOnStartup = flag(L"NumLockOnStartup",true);
    s.batteryAlerts = flag(L"BatteryAlerts",true);
    s.batteryDeviceId = Read(L"Setting",L"BatteryDeviceId",L"",file);
    s.batteryDeviceName = Read(L"Setting",L"BatteryDeviceName",L"",file);
    s.location = Read(L"Setting", L"Locate", L"rb", file);
    const auto number=[&](const wchar_t* key,int value,int minimum,int maximum){
        const auto raw=Read(L"Setting",key,std::to_wstring(value).c_str(),file);wchar_t* end=nullptr;
        const long parsed=wcstol(raw.c_str(),&end,10);return end!=raw.c_str()&&!*end?static_cast<int>(std::clamp(parsed,static_cast<long>(minimum),static_cast<long>(maximum))):value;};
    s.osdMode=number(L"OsdMode",0,0,2);s.osdLayout=number(L"OsdLayout",0,0,2);
    s.osdScale=number(L"OsdScale",100,50,300);s.osdOpacity=number(L"OsdOpacity",71,20,100);s.osdDuration=number(L"OsdDuration",2000,500,10000);
    s.osdTheme=number(L"OsdTheme",0,0,2);s.osdKeys=number(L"OsdKeys",7,1,7);s.osdPinned=number(L"OsdPinned",0,0,7);
    s.osdX=number(L"OsdX",100,-32768,32767);s.osdY=number(L"OsdY",100,-32768,32767);
    s.osdDraggable=flag(L"OsdDraggable",false);s.osdCustomPosition=flag(L"OsdCustomPosition",false);
    s.osdMonitor=Read(L"Setting",L"OsdMonitor",L"",file);
    s.independentTray=flag(L"IndependentTray",false);s.trayKeys=number(L"TrayKeys",7,1,7);s.pollSeconds=number(L"PollSeconds",10,0,60);
    s.hotkeyEnabled=flag(L"HotkeyEnabled",false);s.hotkeyModifiers=number(L"HotkeyModifiers",3,0,15);s.hotkeyKey=number(L"HotkeyKey",'B',1,254);
    s.lowBatteryThreshold=number(L"LowBatteryThreshold",20,5,50);s.batteryRefreshSeconds=number(L"BatteryRefreshSeconds",30,5,600);
    s.connectionAlerts=flag(L"ConnectionAlerts",false);s.batteryHistory=flag(L"BatteryHistory",true);
    s.disableKeys=flag(L"DisableKeys",false);s.blockFn=flag(L"BlockFn",false);s.bossEnabled=flag(L"BossEnabled",false);
    s.bossForeground=flag(L"BossForeground",true);s.muteOverlay=flag(L"MuteOverlay",true);
    s.bossHotkeyModifiers=number(L"BossHotkeyModifiers",3,0,15);s.bossHotkeyKey=number(L"BossHotkeyKey",'H',1,254);
    const auto disabled=Read(L"Setting",L"DisabledKeys",L"",file);
    for(size_t at=0;at<disabled.size();){wchar_t* end=nullptr;const long key=wcstol(disabled.c_str()+at,&end,10);
        if(end==disabled.c_str()+at)break;if(key>VK_XBUTTON2&&key<255&&std::find(s.disabledKeys.begin(),s.disabledKeys.end(),key)==s.disabledKeys.end())s.disabledKeys.push_back(static_cast<int>(key));
        at=end-disabled.c_str();if(at<disabled.size()&&disabled[at++ ]!=L',')break;}
    for(int i=0,count=number(L"BossProcessCount",0,0,100);i<count;++i){auto value=Read(L"Setting",(L"BossProcess"+std::to_wstring(i)).c_str(),L"",file);if(!value.empty())s.bossProcesses.push_back(value);}
    for(int i=0,count=number(L"BossTitleCount",0,0,100);i<count;++i){auto value=Read(L"Setting",(L"BossTitle"+std::to_wstring(i)).c_str(),L"",file);if(!value.empty())s.bossTitles.push_back(value);}

    return s;
}

bool SaveSettings(const Settings& s) {
    const auto stored=LoadSettings();if(s==stored)return true;
    if(s.autoStart!=stored.autoStart && !UpdateAutoStart(s))return false;
    std::vector<std::pair<std::wstring,std::wstring>> values{{L"Locate",s.location},{L"UiLanguage",s.language==UiLanguage::English?L"en-US":L"zh-CN"},
        {L"OsdMonitor",s.osdMonitor},{L"BatteryDeviceId",s.batteryDeviceId},{L"BatteryDeviceName",s.batteryDeviceName}};
    const std::pair<const wchar_t*, bool> flags[] = {
        {L"Display", s.display}, {L"Sound", s.sound}, {L"Second", s.second},
        {L"Volume", s.volume}, {L"Custom", s.custom}, {L"Control", s.control},
        {L"AutoStart", s.autoStart},
        {L"Scrollkey", s.scrollKey}, {L"Rlctrl", s.leftControl},
        {L"NumLockOnStartup",s.numLockOnStartup},{L"OsdDraggable",s.osdDraggable},{L"OsdCustomPosition",s.osdCustomPosition},
        {L"IndependentTray",s.independentTray},{L"HotkeyEnabled",s.hotkeyEnabled},{L"ConnectionAlerts",s.connectionAlerts},
        {L"BatteryHistory",s.batteryHistory},{L"BatteryAlerts",s.batteryAlerts},
        {L"DisableKeys",s.disableKeys},{L"BlockFn",s.blockFn},{L"BossEnabled",s.bossEnabled},{L"BossForeground",s.bossForeground},{L"MuteOverlay",s.muteOverlay}
    };
    for (const auto& flag : flags) {
        values.emplace_back(flag.first,flag.second?L"1":L"0");
    }
    const std::pair<const wchar_t*,int> numbers[]={{L"OsdMode",s.osdMode},{L"OsdLayout",s.osdLayout},{L"OsdScale",s.osdScale},{L"OsdOpacity",s.osdOpacity},
        {L"OsdDuration",s.osdDuration},{L"OsdTheme",s.osdTheme},{L"OsdKeys",s.osdKeys},{L"OsdPinned",s.osdPinned},{L"OsdX",s.osdX},{L"OsdY",s.osdY},
        {L"TrayKeys",s.trayKeys},{L"PollSeconds",s.pollSeconds},{L"HotkeyModifiers",s.hotkeyModifiers},{L"HotkeyKey",s.hotkeyKey},
        {L"LowBatteryThreshold",s.lowBatteryThreshold},{L"BatteryRefreshSeconds",s.batteryRefreshSeconds},
        {L"BossHotkeyModifiers",s.bossHotkeyModifiers},{L"BossHotkeyKey",s.bossHotkeyKey},
        {L"BossProcessCount",static_cast<int>(s.bossProcesses.size())},{L"BossTitleCount",static_cast<int>(s.bossTitles.size())}};
    for(auto value:numbers)values.emplace_back(value.first,std::to_wstring(value.second));
    std::wstring disabled;for(auto key:s.disabledKeys){if(!disabled.empty())disabled+=L",";disabled+=std::to_wstring(key);}values.emplace_back(L"DisabledKeys",disabled);
    for(size_t i=0;i<s.bossProcesses.size();++i)values.emplace_back(L"BossProcess"+std::to_wstring(i),s.bossProcesses[i]);
    for(size_t i=0;i<s.bossTitles.size();++i)values.emplace_back(L"BossTitle"+std::to_wstring(i),s.bossTitles[i]);
    if(Commit(values))return true;
    if(s.autoStart!=stored.autoStart)UpdateAutoStart(stored);return false;
}

bool SaveUiLanguage(UiLanguage language) {
    if (LoadSettings().language==language) return true;
    return Commit({{L"UiLanguage",language==UiLanguage::English?L"en-US":L"zh-CN"}});
}

bool SaveBatteryPreferences(const std::wstring& id,const std::wstring& name,bool alerts) {
    const auto stored=LoadSettings();
    if (stored.batteryDeviceId==id && stored.batteryDeviceName==name && stored.batteryAlerts==alerts) return true;
    return Commit({{L"BatteryDeviceId",id},{L"BatteryDeviceName",name},{L"BatteryAlerts",alerts?L"1":L"0"}});
}

Text LoadText(UiLanguage language) {
    Text t;
    if (language == UiLanguage::English) {
        t.tips = {
            L"Show notifications at the top left.",L"Show notifications at the top center.",
            L"Show notifications at the top right.",L"Show notifications at the middle left.",
            L"Show notifications at the center.",L"Show notifications at the middle right.",
            L"Show notifications at the bottom left.",L"Show notifications at the bottom center.",
            L"Show notifications at the bottom right.",L"Use the alternate set of tray icons.",
            L"Play a sound when Caps Lock changes.",L"Show lock-key and volume notifications. Ctrl summaries are controlled separately.",
            L"Start this program when you sign in to Windows.",
            L"Scroll up or down over the Windows taskbar to change system volume.",
            L"Load all 16 images from the skin folder next to the program.",
            L"Quickly press and release Ctrl twice to view the lock-key states without changing them.",
            L"Save settings and close.",L"Close without saving settings.",
            L"Use Scroll Lock to control system mute: on = muted, off = unmuted.",
            L"Checked: use left Ctrl. Unchecked: use right Ctrl.",
            L"At program startup only: checked enables Num Lock, unchecked disables it. Manual switching remains available."
        };
        t.location=L"Position";
        t.iconStyle=L"Use alternate tray icons";
        t.soundTips=L"Caps Lock sound";
        t.screenTips=L"Show lock-key and volume notifications";
        t.autoStart=L"Auto start";
        t.volumeControl=L"Taskbar wheel adjusts volume";
        t.customPhoto=L"Use skin";
        t.ctrlTips=L"Double-tap Ctrl to view lock-key states";
        t.scrollKeyEffect=L"Scroll Lock controls system mute";
        t.ctrlSide=L"Use left Ctrl (clear for right Ctrl)";
        t.ok=L"OK"; t.cancel=L"Cancel";
        t.about=L"About TrayIndicator"; t.option=L"Settings"; t.exit=L"Exit";
        t.title=L"TrayIndicator";
        t.developer=L"Developer: LmTec";
        t.basedOn=L"Based on: KeyboardIndicator";
        t.references=L"References:\nHaloBattery — battery icons and Bluetooth battery\nBattery-Indicator-for-Windows — device panel and hotkey\nCaplockNumlock — lock-key icons and state sync\nJXT-Lock-Indicator — on-screen display\nKeySentry — key blocking, boss key and mute status";
        t.saveError=L"Could not save settings or update the startup shortcut. Check file permissions.";
        t.aboutMenu=L"About";
        t.startupNum=L"Enable Num Lock on startup";
        t.batteryMenu=L"Battery";t.batteryNone=L"Do not show device battery";
        t.languageMenu=L"Language";
        t.batteryScanning=L"Detecting devices...";t.batteryEmpty=L"No connected wireless devices found";
        t.batteryUnknown=L"Battery unknown";t.batteryCharging=L"Charging";
        t.batteryOffline=L"Selected device is disconnected";t.batteryRefresh=L"Refresh device list";
        t.batteryAlerts=L"Smart low-battery alerts";t.batteryLowTitle=L"Low device battery";
    } else {
        t.tips = {
            L"在屏幕左上方显示提示。",L"在屏幕上方居中显示提示。",
            L"在屏幕右上方显示提示。",L"在屏幕左侧居中显示提示。",
            L"在屏幕中央显示提示。",L"在屏幕右侧居中显示提示。",
            L"在屏幕左下方显示提示。",L"在屏幕下方居中显示提示。",
            L"在屏幕右下方显示提示。",L"切换托盘图标的显示样式。",
            L"Caps Lock 开启或关闭时播放提示音。",L"显示锁定键和音量浮层；Ctrl 状态总览由独立选项控制。",
            L"登录 Windows 时自动启动本程序。",
            L"将鼠标放在 Windows 任务栏上，上滚增大系统音量，下滚减小。",
            L"使用程序旁 skin 文件夹中的全部 16 张图片。",
            L"快速按下并松开 Ctrl 两次，查看锁定键状态；不会切换这些按键。",
            L"保存设置并关闭。",L"关闭窗口，不保存本次更改。",
            L"按 Scroll Lock 控制系统静音：指示灯亮时静音，灭时取消静音。",
            L"勾选使用左 Ctrl；取消勾选使用右 Ctrl。",
            L"只在软件启动时设置一次：勾选开启 Num Lock，未勾选则关闭。之后仍可手动切换并显示状态。"
        };
        t.location=L"提示位置";
        t.iconStyle=L"使用第二套托盘图标";
        t.soundTips=L"Caps Lock 声音提示";
        t.screenTips=L"显示锁定键和音量提示";
        t.autoStart=L"开机启动";
        t.volumeControl=L"任务栏滚轮调节音量";
        t.customPhoto=L"自定义图片";
        t.ctrlTips=L"双击 Ctrl 查看锁定键状态";
        t.scrollKeyEffect=L"Scroll Lock 切换静音";
        t.ctrlSide=L"使用左 Ctrl（取消勾选则使用右 Ctrl）";
        t.ok=L"确定"; t.cancel=L"取消";
        t.about=L"关于 TrayIndicator"; t.option=L"设置"; t.exit=L"退出";
        t.title=L"TrayIndicator";
        t.developer=L"开发：LmTec";
        t.basedOn=L"基于：KeyboardIndicator";
        t.references=L"参考：\nHaloBattery（电量图标、蓝牙电量）\nBattery-Indicator-for-Windows（设备面板、快捷键）\nCaplockNumlock（锁定键图标、状态同步）\nJXT-Lock-Indicator（浮层）\nKeySentry（按键禁用、老板键、静音提示）";
        t.saveError=L"保存设置或更新启动快捷方式失败，请检查文件写入权限。";
        t.aboutMenu=L"关于";
        t.startupNum=L"启动时开启 Num Lock";
        t.batteryMenu=L"电量";t.batteryNone=L"不显示设备电量";
        t.languageMenu=L"语言";
        t.batteryScanning=L"正在检测设备…";t.batteryEmpty=L"未发现已连接的无线设备";
        t.batteryUnknown=L"电量未知";t.batteryCharging=L"充电中";
        t.batteryOffline=L"已选设备未连接";t.batteryRefresh=L"刷新设备列表";
        t.batteryAlerts=L"智能低电量提醒";t.batteryLowTitle=L"设备低电量提醒";
    }
    return t;
}

POINT TipPosition(const std::wstring& loc) {
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    POINT p{width / 2 - 60, height / 2 - 60};
    if (loc == L"lb") p = {20, height - 159};
    else if (loc == L"rb") p = {width - 130, height - 159};
    else if (loc == L"mb") p = {width / 2 - 60, height - 159};
    else if (loc == L"lt") p = {10, 10};
    else if (loc == L"rt") p = {width - 130, 10};
    else if (loc == L"mt") p = {width / 2 - 60, 10};
    else if (loc == L"ml") p = {10, height / 2 - 60};
    else if (loc == L"mr") p = {width - 130, height / 2 - 60};
    return p;
}

bool SkinAvailable() {
    const auto prefix = ExecutableDirectory() + L"\\skin\\";
    for (int i = 0; i < 16; ++i)
        if (_waccess((prefix + std::to_wstring(i) + L".bmp").c_str(), 0) < 0)
            return false;
    return true;
}

namespace {
std::wstring StartupLink(int folder,bool create,const wchar_t* filename=L"TrayIndicator.lnk") {
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr,folder | (create ? CSIDL_FLAG_CREATE : 0),
                               nullptr,SHGFP_TYPE_CURRENT,path))) return {};
    return std::wstring(path) + L"\\" + filename;
}

std::wstring StartupLinkTarget(const std::wstring& path) {
    if (path.empty() || _waccess(path.c_str(),0) < 0) return {};
    ComPointer<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(link.put())))) return {};
    ComPointer<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) ||
        FAILED(file->Load(path.c_str(),STGM_READ))) return {};
    wchar_t target[32768]{};
    if (FAILED(link->GetPath(target,32768,nullptr,SLGP_RAWPATH))) return {};
    return target;
}

bool OwnedStartupLink(const std::wstring& path) {
    const auto name=StartupLinkTarget(path);
    const auto slash = name.find_last_of(L"\\/");
    const auto filename=name.c_str()+(slash==std::wstring::npos ? 0 : slash+1);
    return _wcsicmp(filename,L"TrayIndicator.exe")==0 || _wcsicmp(filename,L"KeyboardIndicator.exe")==0;
}

bool RemoveStartupLink(const std::wstring& path) {
    if (!OwnedStartupLink(path)) return true;
    return DeleteFileW(path.c_str()) != FALSE;
}
}

bool UpdateAutoStart(const Settings& s) {
    ComApartment apartment;
    if (!apartment) return false;
    const auto userLink = StartupLink(CSIDL_STARTUP,s.autoStart);
    const auto commonLink = StartupLink(CSIDL_COMMON_STARTUP,false);
    const auto legacyUserLink=StartupLink(CSIDL_STARTUP,false,L"KeyboardIndicator.lnk");
    const auto legacyCommonLink=StartupLink(CSIDL_COMMON_STARTUP,false,L"KeyboardIndicator.lnk");
    if (userLink.empty()) return false;
    if (!s.autoStart) {
        const bool userRemoved = RemoveStartupLink(userLink);
        const bool commonRemoved = RemoveStartupLink(commonLink);
        const bool legacyUserRemoved=RemoveStartupLink(legacyUserLink);
        const bool legacyCommonRemoved=RemoveStartupLink(legacyCommonLink);
        return userRemoved && commonRemoved && legacyUserRemoved && legacyCommonRemoved;
    }
    if (!RemoveStartupLink(commonLink)) return false;
    if (_waccess(userLink.c_str(),0) >= 0 && !OwnedStartupLink(userLink)) return false;
    ComPointer<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(link.put())))) return false;
    const auto directory = ExecutableDirectory();
    wchar_t executable[32768]{};
    if (!GetModuleFileNameW(nullptr,executable,32768)) return false;
    if (FAILED(link->SetPath(executable)) ||
        FAILED(link->SetWorkingDirectory(directory.c_str()))) return false;
    ComPointer<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(file.put()))) ||
        FAILED(file->Save(userLink.c_str(),TRUE))) return false;
    return RemoveStartupLink(legacyUserLink) && RemoveStartupLink(legacyCommonLink);
}

void MigrateLegacyAutoStart(const Settings& s) {
    if (!s.autoStart) return;
    ComApartment apartment;
    if (!apartment) return;
    const auto oldTarget=ExecutableDirectory()+L"\\KeyboardIndicator.exe";
    for (int folder : {CSIDL_STARTUP,CSIDL_COMMON_STARTUP}) {
        const auto target=StartupLinkTarget(StartupLink(folder,false,L"KeyboardIndicator.lnk"));
        if (!target.empty() && _wcsicmp(target.c_str(),oldTarget.c_str())==0) {
            UpdateAutoStart(s);
            return;
        }
    }
    const auto directory=std::filesystem::path(ExecutableDirectory());
    if(directory.filename()==L"x86"||directory.filename()==L"x64"){
        const auto old=(directory.parent_path()/L"TrayIndicator.exe").wstring();
        const auto target=StartupLinkTarget(StartupLink(CSIDL_STARTUP,false));
        if(!target.empty()&&_wcsicmp(target.c_str(),old.c_str())==0)UpdateAutoStart(s);
    }
}
}
