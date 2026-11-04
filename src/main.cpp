#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <process.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include "config.h"
#include "audio.h"
#include "battery.h"
#include "advanced_ui.h"
#include "overlay.h"
#include "dialog_layout.h"
#include "privacy.h"
#include "fn_keys.h"
#include "version_info.h"
#include <wtsapi32.h>
#include <optional>
#include <map>
#include <memory>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace indicator {
namespace {
constexpr UINT kTrayMessage = WM_APP;
constexpr UINT kShowTip = WM_APP + 5, kHideTip = WM_APP + 6;
constexpr UINT kRefreshLocks = WM_APP + 7, kAdjustVolume = WM_APP + 9, kSetMute = WM_APP + 10;
constexpr UINT kPhysicalMute=WM_APP+23,kToggleBlockedKeys=0x8030,kBossToggle=0x8031,kRestoreWindows=0x8032;
constexpr UINT kOption = 0x8001, kExit = 0x8003, kAbout = 0x8007;
constexpr UINT kLanguageChinese = 0x8010, kLanguageEnglish = 0x8011;
constexpr UINT kBatteryNone=0x8020,kBatteryRefresh=0x8021,kBatteryAlerts=0x8022;
constexpr UINT kBatteryPanel=0x8023,kBatteryPause=0x8024;
constexpr UINT kBatteryFirst=0x9000,kBatteryLast=0x9fff,kBatteryUpdated=WM_APP+11;
constexpr ULONG_PTR kScrollSyncTag = 0x4b494d55;
constexpr ULONG_PTR kStartupNumTag = 0x4b494e55;
constexpr wchar_t kMutex[] = L"{32177921-9F67-42e7-BE1F-73F104777885}--\u7f8e\u4e3d\u4eba\u751f";
constexpr const wchar_t* kLocations[] = {L"lt",L"mt",L"rt",L"ml",L"",L"mr",L"lb",L"mb",L"rb"};
constexpr int kTipControls[] = {1003,1004,1005,1006,1007,1008,1009,1010,1011,
                               1025,1022,1024,1023,1026,1021,1020,1,1002,1032,1033,1034};
constexpr int kImageWidth = 121, kImageHeight = 122;

HINSTANCE instance = nullptr;
HWND window = nullptr;
HWND optionsDialog = nullptr, aboutDialog = nullptr;
std::array<HWND,21> tooltipWindows{};
HHOOK keyboardHook = nullptr, mouseHook = nullptr;
HANDLE mutexHandle = nullptr;
NOTIFYICONDATAW tray{};
Settings settings;
std::optional<Settings> previewSettings;
bool tipTransient=true,batteryPaused=false,hotkeyRegistered=false,bossHotkeyRegistered=false,dragging=false;
WindowPrivacy privacy;
FnKeyBlocker fnBlocker;
std::array<bool,256> blockedKeys{};
std::optional<bool> muteStatus;
unsigned muteVolume=0;
POINT dragOrigin{},dragWindow{};
std::array<NOTIFYICONDATAW,3> keyTrays{};
ConnectionPolicy connectionPolicy;
Text text;
POINT position{};
UINT taskbarCreated = 0;
std::array<HBITMAP,16> skin{};
std::array<HBITMAP,162> bitmaps{};
HDC frameDC = nullptr;
HBITMAP frameBitmap = nullptr;
HGDIOBJ previousFrameBitmap = nullptr;
bool frameReady = false;
unsigned locks = 0;
int changedKey = 0;
bool smartTip = false, volumeTip = false;
enum class FadePhase { Hidden, In, Hold, Out };
FadePhase fadePhase = FadePhase::Hidden;
int opacity = 0, wheelRemainder = 0;
std::array<bool,256> pressed{};
bool controlHeld = false, controlChord = false, controlTapPending = false;
DWORD lastControlRelease = 0;
BatteryMonitor batteryMonitor;
LowBatteryPolicy batteryPolicy;
std::unique_ptr<BatteryIconRenderer> batteryRenderer;
NOTIFYICONDATAW batteryTray{};
HICON batteryIcon=nullptr;
bool batteryTrayVisible=false;
HMENU batteryMenu=nullptr;
std::map<UINT,BatteryDevice> batteryCommands;
std::wstring batteryFingerprint;

INT_PTR CALLBACK OptionProc(HWND,UINT,WPARAM,LPARAM);
INT_PTR CALLBACK AboutProc(HWND,UINT,WPARAM,LPARAM);
INT_PTR CALLBACK MainProc(HWND,UINT,WPARAM,LPARAM);
void CALLBACK FadeTimer(HWND,UINT,UINT_PTR,DWORD);
void PopulateBatteryMenu();
void RefreshBatteryTray(bool force=false);
void UpdateIndependentTrays();
void RefreshPersistentTip();
void OpenBatteryPanel();
void ResetControlTap();
LRESULT CALLBACK KeyboardProc(int,WPARAM,LPARAM);
const Settings& TipSettings(){return previewSettings?*previewSettings:settings;}
int MaximumOpacity(){return TipSettings().osdOpacity*255/100;}
BatteryOptions BatteryConfiguration(){return {settings.batteryRefreshSeconds,settings.batteryHistory,batteryPaused};}

unsigned ReadLocks() {
    return ((GetKeyState(VK_NUMLOCK)&1) ? 4u : 0u) |
           ((GetKeyState(VK_CAPITAL)&1) ? 2u : 0u) |
           ((GetKeyState(VK_SCROLL)&1) ? 1u : 0u);
}

HBITMAP Bitmap(int id) {
    if (id < 0 || id >= static_cast<int>(bitmaps.size())) return nullptr;
    if (!bitmaps[id]) bitmaps[id] = static_cast<HBITMAP>(LoadImageW(instance,
        MAKEINTRESOURCEW(id),IMAGE_BITMAP,0,0,LR_LOADTRANSPARENT));
    return bitmaps[id];
}

void LoadSkin() {
    for (auto& bitmap : skin) {
        if (bitmap) DeleteObject(bitmap);
        bitmap = nullptr;
    }
    if (!settings.custom) return;
    if (!SkinAvailable()) { settings.custom = false; return; }
    const auto prefix = ExecutableDirectory() + L"\\skin\\";
    for (int i = 0; i < 16; ++i) {
        const auto path = prefix + std::to_wstring(i) + L".bmp";
        skin[i] = static_cast<HBITMAP>(LoadImageW(nullptr,path.c_str(),IMAGE_BITMAP,0,0,
                                                LR_LOADFROMFILE | LR_CREATEDIBSECTION));
        if (!skin[i]) {
            for (auto& item : skin) { if (item) DeleteObject(item); item = nullptr; }
            settings.custom = false;
            return;
        }
    }
}

bool CreateFrame() {
    const HDC screen = GetDC(window);
    if (!screen) return false;
    frameDC = CreateCompatibleDC(screen);
    frameBitmap = CreateCompatibleBitmap(screen,kImageWidth,kImageHeight);
    ReleaseDC(window,screen);
    if (!frameDC || !frameBitmap) return false;
    previousFrameBitmap = SelectObject(frameDC,frameBitmap);
    return previousFrameBitmap && previousFrameBitmap != HGDI_ERROR;
}

void ReleaseGraphics() {
    if (frameDC && previousFrameBitmap && previousFrameBitmap != HGDI_ERROR)
        SelectObject(frameDC,previousFrameBitmap);
    if (frameBitmap) DeleteObject(frameBitmap);
    if (frameDC) DeleteDC(frameDC);
    frameBitmap = nullptr;
    frameDC = nullptr;
    previousFrameBitmap = nullptr;
    frameReady = false;
    for (auto& bitmap : bitmaps) { if (bitmap) DeleteObject(bitmap); bitmap = nullptr; }
    for (auto& bitmap : skin) { if (bitmap) DeleteObject(bitmap); bitmap = nullptr; }
}

bool DrawBitmap(HBITMAP bitmap) {
    if (!bitmap || !frameDC) return false;
    HDC source = CreateCompatibleDC(frameDC);
    if (!source) return false;
    const auto previous = SelectObject(source,bitmap);
    bool drawn = false;
    if (previous && previous != HGDI_ERROR) {
        drawn = StretchBlt(frameDC,0,0,kImageWidth,kImageHeight,source,0,0,
                           kImageWidth,kImageHeight,SRCCOPY) != FALSE;
        SelectObject(source,previous);
    }
    DeleteDC(source);
    return drawn;
}

void PaintTip(HWND dialog,HDC dc) {
    if(volumeTip){PaintMuteOverlay(dialog,dc,TipSettings(),muteStatus.value_or(false),muteVolume);return;}
    PaintOverlay(dialog,dc,TipSettings(),locks,tipTransient,frameDC,frameReady,volumeTip);
}

bool DrawLockTip() {
    muteStatus.reset();
    if(TipSettings().osdMode || TipSettings().osdPinned)smartTip=true;
    HBITMAP bitmap = nullptr;
    if (smartTip) {
        bitmap = settings.custom ? skin[8+(locks&7)] : Bitmap(150+(locks&7));
    } else {
        int image = std::clamp(changedKey,0,5);
        if (image < 2 && settings.scrollKey) image += 6;
        bitmap = settings.custom ? skin[image] : Bitmap(140+image);
    }
    const bool drawn = DrawBitmap(bitmap);
    smartTip = false;
    return drawn;
}

bool DrawVolumeTip() {
    unsigned percent=0;bool muted=false;
    if(!ReadVolume(percent)||!ReadMute(muted))return false;
    muteVolume=percent;muteStatus=muted;return true;
}

void HideTip() {
    KillTimer(window,3);
    KillTimer(window,4);
    fadePhase = FadePhase::Hidden;
    opacity = 0;
    ShowWindow(window,SW_HIDE);
    previewSettings.reset();
}

void CALLBACK HoldTimer(HWND,UINT,UINT_PTR,DWORD) {
    KillTimer(window,3);
    previewSettings.reset();tipTransient=false;
    if(settings.display&&OverlayMask(settings,locks,false)){RefreshPersistentTip();return;}
    fadePhase = FadePhase::Out;
    SetTimer(window,4,15,FadeTimer);
}

void CALLBACK FadeTimer(HWND,UINT,UINT_PTR,DWORD) {
    if (fadePhase == FadePhase::In) {
        opacity = std::min(MaximumOpacity(),opacity+9);
        SetLayeredWindowAttributes(window,RGB(240,240,240),static_cast<BYTE>(opacity),LWA_ALPHA);
        if (opacity == MaximumOpacity()) { KillTimer(window,4); fadePhase = FadePhase::Hold; }
    } else if (fadePhase == FadePhase::Out) {
        opacity = std::max(0,opacity-9);
        SetLayeredWindowAttributes(window,RGB(240,240,240),static_cast<BYTE>(opacity),LWA_ALPHA);
        if (!opacity) HideTip();
    }
}

void ShowTip() {
    tipTransient=true;
    if(!volumeTip&&!OverlayMask(TipSettings(),locks,true)){HideTip();return;}
    if (!(volumeTip ? DrawVolumeTip() : DrawLockTip())) return;
    frameReady = true;
    KillTimer(window,3);
    KillTimer(window,4);
    if (!IsWindowVisible(window) || fadePhase == FadePhase::Hidden) opacity = 0;
    opacity=std::min(opacity,MaximumOpacity());
    SetLayeredWindowAttributes(window,RGB(240,240,240),static_cast<BYTE>(opacity),LWA_ALPHA);
    PositionOverlay(window,TipSettings(),locks,tipTransient,volumeTip);
    ShowWindow(window,SW_SHOWNOACTIVATE);
    InvalidateRect(window,nullptr,FALSE);
    UpdateWindow(window);
    fadePhase = opacity < MaximumOpacity() ? FadePhase::In : FadePhase::Hold;
    if (fadePhase == FadePhase::In) SetTimer(window,4,15,FadeTimer);
    SetTimer(window,3,TipSettings().osdDuration,HoldTimer);
}

void RefreshPersistentTip(){
    if(previewSettings)return;
    if(!settings.display||!OverlayMask(settings,locks,false)){if(!tipTransient)HideTip();return;}
    KillTimer(window,3);KillTimer(window,4);tipTransient=false;smartTip=true;volumeTip=false;DrawLockTip();frameReady=true;
    opacity=MaximumOpacity();fadePhase=FadePhase::Hold;PositionOverlay(window,settings,locks,false);
    SetLayeredWindowAttributes(window,0,static_cast<BYTE>(opacity),LWA_ALPHA);ShowWindow(window,SW_SHOWNOACTIVATE);InvalidateRect(window,nullptr,FALSE);
}

void RemoveIndependentTrays(){for(auto& item:keyTrays)if(item.hIcon){Shell_NotifyIconW(NIM_DELETE,&item);DestroyIcon(item.hIcon);item={};}}
void UpdateIndependentTrays(){
    if(!settings.independentTray){RemoveIndependentTrays();return;}
    const unsigned bits[]={2,4,1};const wchar_t letters[]={L'C',L'N',L'S'};const wchar_t* names[]={L"Caps Lock",L"Num Lock",L"Scroll Lock"};
    const bool dark=SystemDark();
    for(int i=0;i<3;++i){auto& item=keyTrays[i];if(!(settings.trayKeys&bits[i])){if(item.hIcon){Shell_NotifyIconW(NIM_DELETE,&item);DestroyIcon(item.hIcon);item={};}continue;}
        auto icon=KeyIcon(letters[i],(locks&bits[i])!=0,dark);if(!icon)continue;auto old=item.hIcon;
        item.cbSize=sizeof(item);item.hWnd=window;item.uID=3+i;item.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;item.uCallbackMessage=kTrayMessage;item.hIcon=icon;
        auto tip=std::wstring(names[i])+L": "+(settings.language==UiLanguage::English?((locks&bits[i])?L"ON":L"OFF"):((locks&bits[i])?L"开":L"关"));lstrcpynW(item.szTip,tip.c_str(),128);
        if(!Shell_NotifyIconW(old?NIM_MODIFY:NIM_ADD,&item))Shell_NotifyIconW(NIM_ADD,&item);if(old)DestroyIcon(old);
    }
}
NOTIFYICONDATAW NotificationBase(){if(settings.independentTray)for(const auto& item:keyTrays)if(item.hIcon)return item;return tray;}

void RefreshTrayImage() {
    tray.hIcon = static_cast<HICON>(LoadImageW(instance,
        MAKEINTRESOURCEW((settings.second ? 120 : 111)+(locks&7)),IMAGE_ICON,0,0,
        LR_SHARED | LR_DEFAULTSIZE));
    lstrcpynW(tray.szTip,text.title.c_str(),128);
}

void AddTrayIcon() {
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = kTrayMessage;
    RefreshTrayImage();
    if(settings.independentTray){Shell_NotifyIconW(NIM_DELETE,&tray);UpdateIndependentTrays();return;}
    RemoveIndependentTrays();
    if (!Shell_NotifyIconW(NIM_ADD,&tray)) Shell_NotifyIconW(NIM_MODIFY,&tray);
}

void UpdateTray() {
    AddTrayIcon();
    if (settings.display) SendMessageW(window,kShowTip,0,0);
}

std::wstring BatteryLevelText(const BatteryDevice& device) {
    if(device.source==L"USB receiver"||!device.components.empty()||device.secondsLeft>=0||(device.approximate&&device.source!=L"XInput"))return DescribeBattery(device,settings.language);
    const bool english=settings.language==UiLanguage::English;
    std::wstring level;
    if (device.approximate && device.percent>=0) {
        level=device.percent==0 ? (english ? L"Empty" : L"电量耗尽") :
              device.percent<=20 ? (english ? L"Low" : L"电量低") :
              device.percent<=60 ? (english ? L"Medium" : L"电量中等") : (english ? L"High" : L"电量较高");
        level+=english ? L" (estimated)" : L"（系统档位）";
    } else level=device.percent<0 ? text.batteryUnknown : std::to_wstring(device.percent)+L"%";
    if (device.charging) level+=L" · "+text.batteryCharging;
    return level;
}

void RemoveBatteryTray() {
    if (batteryTrayVisible) Shell_NotifyIconW(NIM_DELETE,&batteryTray);
    batteryTrayVisible=false;
    if (batteryIcon) DestroyIcon(batteryIcon);
    batteryIcon=nullptr;
    batteryFingerprint.clear();
}

void RefreshBatteryTray(bool force) {
    const auto snapshot=batteryMonitor.Snapshot();
    const auto found=std::find_if(snapshot.devices.begin(),snapshot.devices.end(),[](const auto& item) {
        return item.id==settings.batteryDeviceId;
    });
    if (settings.batteryDeviceId.empty() || found==snapshot.devices.end()) { RemoveBatteryTray();return; }
    const auto& device=*found;
    const auto fingerprint=device.id+L":"+std::to_wstring(device.percent)+L":"+
        std::to_wstring(device.charging)+L":"+std::to_wstring(static_cast<int>(device.kind));
    HICON previous=nullptr;
    if (force || !batteryIcon || fingerprint!=batteryFingerprint) {
        const auto icon=batteryRenderer ? batteryRenderer->Render(device) : nullptr;
        if (icon) { previous=batteryIcon;batteryIcon=icon;batteryFingerprint=fingerprint; }
    }
    if (!batteryIcon) return;
    batteryTray={};batteryTray.cbSize=sizeof(batteryTray);batteryTray.hWnd=window;
    batteryTray.uID=2;batteryTray.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;
    batteryTray.uCallbackMessage=kTrayMessage;batteryTray.hIcon=batteryIcon;
    const auto tip=DeviceName(device,settings.language)+L"\n"+BatteryLevelText(device);
    lstrcpynW(batteryTray.szTip,tip.c_str(),128);
    bool shown=Shell_NotifyIconW(batteryTrayVisible ? NIM_MODIFY : NIM_ADD,&batteryTray)!=FALSE;
    if (!shown && batteryTrayVisible) shown=Shell_NotifyIconW(NIM_ADD,&batteryTray)!=FALSE;
    batteryTrayVisible=shown;
    if (previous) DestroyIcon(previous);
}

void PopulateBatteryMenu() {
    if (!batteryMenu || !IsMenu(batteryMenu)) return;
    while (GetMenuItemCount(batteryMenu)>0) DeleteMenu(batteryMenu,0,MF_BYPOSITION);
    batteryCommands.clear();
    AppendMenuW(batteryMenu,MF_STRING|(settings.batteryDeviceId.empty()?MF_CHECKED:0),kBatteryNone,text.batteryNone.c_str());
    AppendMenuW(batteryMenu,MF_SEPARATOR,0,nullptr);
    const auto snapshot=batteryMonitor.Snapshot();
    if (snapshot.devices.empty()) {
        AppendMenuW(batteryMenu,MF_STRING|MF_GRAYED,0,snapshot.scanning ? text.batteryScanning.c_str() : text.batteryEmpty.c_str());
    } else {
        UINT command=kBatteryFirst;
        for (const auto& device:snapshot.devices) {
            if (command>kBatteryLast) break;
            batteryCommands.emplace(command,device);
            const auto caption=DeviceName(device,settings.language)+L" — "+BatteryLevelText(device);
            AppendMenuW(batteryMenu,MF_STRING|(device.id==settings.batteryDeviceId?MF_CHECKED:0),command,caption.c_str());
            ++command;
        }
    }
    if (!settings.batteryDeviceId.empty() && std::none_of(snapshot.devices.begin(),snapshot.devices.end(),[](const auto& device) {
        return device.id==settings.batteryDeviceId;
    })) {
        const auto caption=text.batteryOffline+(settings.batteryDeviceName.empty() ? L"" : L"："+settings.batteryDeviceName);
        AppendMenuW(batteryMenu,MF_STRING|MF_GRAYED,0,caption.c_str());
    }
    AppendMenuW(batteryMenu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(batteryMenu,MF_STRING,kBatteryRefresh,text.batteryRefresh.c_str());
    AppendMenuW(batteryMenu,MF_STRING|(settings.batteryAlerts?MF_CHECKED:0),kBatteryAlerts,text.batteryAlerts.c_str());
    AppendMenuW(batteryMenu,MF_STRING,kBatteryPanel,settings.language==UiLanguage::English?L"Device panel...":L"设备面板…");
    AppendMenuW(batteryMenu,MF_STRING|(batteryPaused?MF_CHECKED:0),kBatteryPause,settings.language==UiLanguage::English?L"Pause collection":L"暂停采集");
}

void UpdateBatteryDevices() {
    RefreshBatteryTray();
    UpdateBatteryPanel(settings,batteryPaused);
    if (batteryMenu && IsMenu(batteryMenu) && batteryCommands.empty()) PopulateBatteryMenu();
    const auto snapshot=batteryMonitor.Snapshot();
    if(!snapshot.error.empty()||batteryPaused)return;
    const auto changes=connectionPolicy.Observe(snapshot.devices,true,settings.connectionAlerts);
    if(!changes.empty()){
        auto notice=NotificationBase();notice.uFlags=NIF_INFO;notice.dwInfoFlags=NIIF_INFO|NIIF_RESPECT_QUIET_TIME;
        std::wstring body;for(size_t i=0;i<changes.size()&&i<3;++i){if(!body.empty())body+=L"\n";body+=changes[i].first.name+(changes[i].second?(settings.language==UiLanguage::English?L" connected":L" 已连接"):(settings.language==UiLanguage::English?L" disconnected":L" 已断开"));}
        lstrcpynW(notice.szInfoTitle,L"TrayIndicator",64);lstrcpynW(notice.szInfo,body.c_str(),256);Shell_NotifyIconW(NIM_MODIFY,&notice);
    }
    const auto warnings=batteryPolicy.Observe(snapshot.devices,GetTickCount64(),settings.batteryAlerts,settings.lowBatteryThreshold);
    if (warnings.empty()) return;
    NOTIFYICONDATAW notification=NotificationBase();
    notification.uFlags=NIF_INFO;notification.dwInfoFlags=NIIF_WARNING|NIIF_RESPECT_QUIET_TIME;
    std::wstring body;
    for (size_t i=0;i<warnings.size() && i<3;++i) {
        if (!body.empty()) body+=L"\n";
        body+=warnings[i].device.name+L"："+BatteryLevelText(warnings[i].device);
    }
    body+=settings.language==UiLanguage::English ? L"\nPlease check whether charging is needed." : L"\n请检查是否需要充电。";
    lstrcpynW(notification.szInfoTitle,text.batteryLowTitle.c_str(),64);
    lstrcpynW(notification.szInfo,body.c_str(),256);
    Shell_NotifyIconW(NIM_MODIFY,&notification);
}

void SelectBattery(const std::wstring& id,const std::wstring& name,bool alerts) {
    if (!SaveBatteryPreferences(id,name,alerts)) {
        MessageBoxW(window,text.saveError.c_str(),text.title.c_str(),MB_OK|MB_ICONERROR);return;
    }
    settings.batteryDeviceId=id;settings.batteryDeviceName=name;settings.batteryAlerts=alerts;
    if (!alerts) batteryPolicy.Observe(batteryMonitor.Snapshot().devices,GetTickCount64(),false);
    RefreshBatteryTray();
    UpdateBatteryPanel(settings,batteryPaused);
}

void OpenBatteryPanel(){
    ShowBatteryPanel(window,settings,[]{return batteryMonitor.Snapshot();},[](const BatteryDevice& d){SelectBattery(d.id,d.name,settings.batteryAlerts);},
        []{batteryMonitor.Refresh();},[](bool pause){batteryPaused=pause;batteryMonitor.Configure(BatteryConfiguration());UpdateBatteryPanel(settings,batteryPaused);});
    UpdateBatteryPanel(settings,batteryPaused);
}

bool ConfigureHotkey(const Settings& next){
    if(hotkeyRegistered)UnregisterHotKey(window,1);hotkeyRegistered=false;
    if(bossHotkeyRegistered)UnregisterHotKey(window,2);bossHotkeyRegistered=false;
    if(next.hotkeyEnabled){hotkeyRegistered=RegisterHotKey(window,1,next.hotkeyModifiers|MOD_NOREPEAT,next.hotkeyKey)!=FALSE;if(!hotkeyRegistered)return false;}
    if(next.bossEnabled){bossHotkeyRegistered=RegisterHotKey(window,2,next.bossHotkeyModifiers|MOD_NOREPEAT,next.bossHotkeyKey)!=FALSE;if(!bossHotkeyRegistered)return false;}
    return true;
}
void ConfigurePolling(){KillTimer(window,9);if(settings.pollSeconds||!keyboardHook)SetTimer(window,9,static_cast<UINT>((settings.pollSeconds?settings.pollSeconds:1)*1000),nullptr);}
void Resynchronize(bool reinstall){
    ResetControlTap();for(size_t key=0;key<pressed.size();++key)pressed[key]=(GetAsyncKeyState(static_cast<int>(key))&0x8000)!=0;
    locks=ReadLocks();
    if(reinstall){if(keyboardHook)UnhookWindowsHookEx(keyboardHook);keyboardHook=SetWindowsHookExW(WH_KEYBOARD_LL,KeyboardProc,instance,0);ConfigurePolling();}
    AddTrayIcon();RefreshBatteryTray(true);batteryMonitor.Refresh();RefreshPersistentTip();
}

void ApplyStartupNumLock() {
    if (((GetKeyState(VK_NUMLOCK)&1)!=0)==settings.numLockOnStartup) return;
    INPUT input[2]{};
    for (auto& event:input) {
        event.type=INPUT_KEYBOARD;event.ki.wVk=VK_NUMLOCK;
        event.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;event.ki.dwExtraInfo=kStartupNumTag;
    }
    input[1].ki.dwFlags|=KEYEVENTF_KEYUP;
    SendInput(2,input,sizeof(INPUT));
}

void SyncScrollMute() {
    bool muted = false;
    if (!ReadMute(muted) || muted == ((GetKeyState(VK_SCROLL)&1) != 0)) return;
    INPUT input[2]{};
    for (auto& event : input) {
        event.type = INPUT_KEYBOARD;
        event.ki.wVk = VK_SCROLL;
        event.ki.dwExtraInfo = kScrollSyncTag;
    }
    input[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2,input,sizeof(INPUT));
}

unsigned __stdcall SoundThread(void* frequency) {
    Beep(static_cast<DWORD>(reinterpret_cast<UINT_PTR>(frequency)),250);
    return 0;
}

void ResetControlTap() {
    controlHeld = false;
    controlChord = false;
    controlTapPending = false;
    KillTimer(window,8);
}

void CALLBACK ControlTimer(HWND,UINT,UINT_PTR,DWORD) {
    controlTapPending = false;
    KillTimer(window,8);
}

LRESULT CALLBACK KeyboardProc(int code,WPARAM message,LPARAM parameter) {
    if (code != HC_ACTION || !parameter)
        return CallNextHookEx(nullptr,code,message,parameter);
    const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(parameter);
    const DWORD vk = key->vkCode;
    if (vk >= pressed.size()) return CallNextHookEx(nullptr,code,message,parameter);
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
    if(CaptureKeyInput(vk,key->scanCode,key->flags,down,up)){if(up){pressed[vk]=false;blockedKeys[vk]=false;}return 1;}
    // KeySentry's blocking rule leaves generated synchronization input intact.
    // Track swallowed presses so a settings change cannot leak a matching release,
    // or swallow a release whose press was already delivered to another application.
    if(!(key->flags&LLKHF_INJECTED)){
        if(blockedKeys[vk]){if(up){blockedKeys[vk]=false;pressed[vk]=false;}return 1;}
        if(settings.disableKeys&&!pressed[vk]&&std::find(settings.disabledKeys.begin(),settings.disabledKeys.end(),static_cast<int>(vk))!=settings.disabledKeys.end()){
            if(down)blockedKeys[vk]=true;return 1;
        }
    }
    const DWORD selectedControl = settings.leftControl ? VK_LCONTROL : VK_RCONTROL;
    if (down) {
        const bool repeated = pressed[vk];
        pressed[vk] = true;
        if(vk==VK_VOLUME_MUTE&&!repeated&&!(key->flags&LLKHF_INJECTED)&&(settings.scrollKey||(settings.display&&settings.muteOverlay)))PostMessageW(window,kPhysicalMute,0,0);
        if (vk == selectedControl && settings.control) {
            if (!repeated) { controlHeld = true; controlChord = false; }
        } else {
            if (controlHeld) controlChord = true;
            controlTapPending = false;
        }
        const unsigned bit = vk == VK_NUMLOCK ? 4u : vk == VK_CAPITAL ? 2u : vk == VK_SCROLL ? 1u : 0u;
        if (bit && !repeated) {
            const bool on = (GetKeyState(static_cast<int>(vk))&1) == 0;
            locks = on ? (locks|bit) : (locks&~bit);
            changedKey = vk == VK_CAPITAL ? (on ? 3 : 2) :
                         vk == VK_NUMLOCK ? (on ? 5 : 4) : (on ? 0 : 1);
            if(vk==VK_SCROLL&&key->dwExtraInfo==kScrollSyncTag)AddTrayIcon();
            else{volumeTip=false;smartTip=false;UpdateTray();}
            if (vk == VK_CAPITAL && settings.sound) {
                const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr,0,SoundThread,
                    reinterpret_cast<void*>(static_cast<UINT_PTR>(on ? 2048 : 768)),0,nullptr));
                if (thread) CloseHandle(thread);
            }
            if (vk == VK_SCROLL && settings.scrollKey && key->dwExtraInfo != kScrollSyncTag)
                PostMessageW(window,kSetMute,on,0);
        }
    } else if (up) {
        pressed[vk] = false;
        if (vk == VK_NUMLOCK || vk == VK_CAPITAL || vk == VK_SCROLL)
            PostMessageW(window,kRefreshLocks,0,0);
        if (vk == selectedControl) {
            if (settings.control && controlHeld && !controlChord) {
                const DWORD now = GetTickCount();
                if (controlTapPending && now-lastControlRelease <= 300) {
                    controlTapPending = false;
                    KillTimer(window,8);
                    smartTip = true;
                    volumeTip = false;
                    SendMessageW(window,kShowTip,0,0);
                } else {
                    controlTapPending = true;
                    lastControlRelease = now;
                    SetTimer(window,8,300,ControlTimer);
                }
            }
            controlHeld = false;
            controlChord = false;
        }
    }
    return CallNextHookEx(nullptr,code,message,parameter);
}

bool IsTaskbarWindow(HWND under) {
    const auto root = GetAncestor(under,GA_ROOT);
    wchar_t name[64]{};
    if (!root || !IsWindowVisible(root) || !GetClassNameW(root,name,64)) return false;
    return lstrcmpW(name,L"Shell_TrayWnd") == 0 || lstrcmpW(name,L"Shell_SecondaryTrayWnd") == 0;
}

LRESULT CALLBACK MouseProc(int code,WPARAM message,LPARAM parameter) {
    if (settings.volume && code == HC_ACTION && message == WM_MOUSEWHEEL && parameter) {
        const auto* mouse = reinterpret_cast<const MSLLHOOKSTRUCT*>(parameter);
        if (IsTaskbarWindow(WindowFromPoint(mouse->pt))) {
            PostMessageW(window,kAdjustVolume,static_cast<WPARAM>(HIWORD(mouse->mouseData)),0);
            return 1;
        }
    }
    return CallNextHookEx(nullptr,code,message,parameter);
}

HWND AddTooltip(HWND dialog,int control,const std::wstring& tip) {
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&controls);
    HWND tooltip = CreateWindowExW(0,TOOLTIPS_CLASSW,nullptr,WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,dialog,nullptr,instance,nullptr);
    if (!tooltip) return nullptr;
    SendMessageW(tooltip,TTM_SETMAXTIPWIDTH,0,360);
    SendMessageW(tooltip,TTM_ACTIVATE,TRUE,0);
    TOOLINFOW tool{};
    tool.cbSize = static_cast<UINT>(offsetof(TOOLINFOW,lParam));
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = dialog;
    tool.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(dialog,control));
    tool.hinst = instance;
    tool.lpszText = const_cast<wchar_t*>(tip.c_str());
    if (!SendMessageW(tooltip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool))) {
        DestroyWindow(tooltip);
        return nullptr;
    }
    return tooltip;
}

void ClearTooltips() {
    for (auto& tooltip : tooltipWindows) {
        if (tooltip && IsWindow(tooltip)) DestroyWindow(tooltip);
        tooltip = nullptr;
    }
}

void LayoutOptions(HWND dialog) {
    using namespace dialog_layout;
    const bool custom=SkinAvailable();ShowWindow(GetDlgItem(dialog,1021),custom?SW_SHOW:SW_HIDE);
    const int positionWidth=std::max(74,TextWidth(dialog,-1)+12),right=10+positionWidth+10;
    int topWidth=0;for(int id:{1025,1022,1024,1021})if(id!=1021||custom)topWidth=std::max(topWidth,TextWidth(dialog,id)+14);
    const int leftWidth=std::max(TextWidth(dialog,1023),TextWidth(dialog,1026))+14;
    const int rightWidth=std::max(TextWidth(dialog,1034),TextWidth(dialog,1032))+14;
    const int width=std::max({right+topWidth+10,20+leftWidth+10+rightWidth,TextWidth(dialog,1020)+34,TextWidth(dialog,1033)+46});
    Place(dialog,-1,10,8,positionWidth,64);
    for(int i=0;i<9;++i)Place(dialog,1003+i,20+(i%3)*(positionWidth-24)/2,26+(i/3)*16,12,10);
    int y=12;for(int id:{1025,1022,1024,1021})if(id!=1021||custom){Place(dialog,id,right,y,width-right-10,14);y+=18;}
    y=std::max(72,y-4)+8;
    for(int id:{1023,1034,1026,1032,1020}){Place(dialog,id,10,y,width-20,14);y+=20;}
    Place(dialog,1033,22,y,width-32,14);y+=20;
    Resize(dialog,width,y);
}

void LocalizeOptions(HWND dialog) {
    ClearTooltips();
    for (size_t i = 0; i < text.tips.size(); ++i)
        tooltipWindows[i] = AddTooltip(dialog,kTipControls[i],text.tips[i]);
    const std::pair<int,const std::wstring*> labels[] = {
        {-1,&text.location},{1025,&text.iconStyle},{1022,&text.soundTips},
        {1024,&text.screenTips},{1023,&text.autoStart},{1026,&text.volumeControl},
        {1021,&text.customPhoto},{1020,&text.ctrlTips},{1032,&text.scrollKeyEffect},
        {1033,&text.ctrlSide},{1034,&text.startupNum},{IDOK,&text.ok},{1002,&text.cancel}
    };
    for (const auto& label : labels)
        SetWindowTextW(GetDlgItem(dialog,label.first),label.second->c_str());
    SetWindowTextW(dialog,text.option.c_str());
    LayoutOptions(dialog);
}

void LocalizeAbout(HWND dialog) {
    using namespace dialog_layout;
    SetDlgItemTextW(dialog,1045,L"TrayIndicator");
    auto version=ProgramVersion();auto versionText=(settings.language==UiLanguage::English?L"Version: ":L"版本：")+version;
    SetDlgItemTextW(dialog,1046,versionText.c_str());
    SendDlgItemMessageW(dialog,1044,STM_SETICON,reinterpret_cast<WPARAM>(LoadImageW(instance,MAKEINTRESOURCEW(113),IMAGE_ICON,32,32,LR_SHARED)),0);
    SetDlgItemTextW(dialog,1040,text.developer.c_str());SetDlgItemTextW(dialog,1041,text.basedOn.c_str());SetDlgItemTextW(dialog,1042,text.references.c_str());
    SetDlgItemTextW(dialog,IDOK,text.ok.c_str());SetWindowTextW(dialog,text.about.c_str());
    int width=std::max({180,TextWidth(dialog,1040)+16,TextWidth(dialog,1041)+16,
                       TextWidth(dialog,1045)+56,TextWidth(dialog,1046)+56});
    auto referenceControl=GetDlgItem(dialog,1042);
    for(size_t start=0;start<text.references.size();){
        auto end=text.references.find(L'\n',start);
        width=std::max(width,TextWidth(dialog,referenceControl,text.references.substr(start,end-start))+16);
        if(end==std::wstring::npos)break;
        start=end+1;
    }
    Place(dialog,1044,8,8,24,24);Place(dialog,1045,40,8,width-48,12);Place(dialog,1046,40,22,width-48,12);
    int y=40;
    for(int id:{1040,1041,1042}){
        const int height=TextHeight(dialog,id,width-16);
        Place(dialog,id,8,y,width-16,height);y+=height+3;
    }
    Place(dialog,IDOK,width-58,y+3,50,16);Resize(dialog,width,y+27);
}

void SwitchLanguage(UiLanguage language) {
    if (!SaveUiLanguage(language)) {
        MessageBoxW(window,text.saveError.c_str(),text.title.c_str(),MB_OK | MB_ICONERROR);
        return;
    }
    ClearTooltips();
    settings.language = language;
    text = LoadText(language);
    if (optionsDialog && IsWindow(optionsDialog)) LocalizeOptions(optionsDialog);
    if (aboutDialog && IsWindow(aboutDialog)) LocalizeAbout(aboutDialog);
    AddTrayIcon();LocalizeAuxiliary(language);
    if(IsWindowVisible(window)){InvalidateRect(window,nullptr,FALSE);UpdateWindow(window);}
    RefreshBatteryTray();
}

INT_PTR CALLBACK OptionProc(HWND dialog,UINT message,WPARAM,LPARAM lp) {
    if (message == WM_INITDIALOG) {
        optionsDialog = dialog;
        const std::pair<int,bool> checks[] = {
            {1025,settings.second},{1022,settings.sound},{1024,settings.display},
            {1023,settings.autoStart},{1021,settings.custom},{1026,settings.volume},
            {1020,settings.control},{1032,settings.scrollKey},
            {1033,settings.leftControl},{1034,settings.numLockOnStartup}
        };
        for (const auto& check : checks)
            if (check.second) CheckDlgButton(dialog,check.first,BST_CHECKED);
        int selected = 1007;
        for (int i = 0; i < 9; ++i)
            if (settings.location == kLocations[i]) selected = 1003+i;
        CheckRadioButton(dialog,1003,1011,selected);
        LocalizeOptions(dialog);
        return TRUE;
    }
    if (message == WM_DESTROY) {
        ClearTooltips();
        if (optionsDialog == dialog) optionsDialog = nullptr;
        return TRUE;
    }
    if (message == kLocalizeGeneralSettings) { LocalizeOptions(dialog);return TRUE; }
    if (message != kReadGeneralSettings) return FALSE;
    const auto checked = [&](int id) { return IsDlgButtonChecked(dialog,id) != 0; };
    auto& next = *reinterpret_cast<Settings*>(lp);
    next.language=settings.language;
    next.second = checked(1025);
    next.sound = checked(1022);
    next.display = checked(1024);
    next.autoStart = checked(1023);
    next.custom = checked(1021);
    next.volume = checked(1026);
    next.control = checked(1020);
    next.scrollKey = checked(1032);
    next.leftControl = checked(1033);
    next.numLockOnStartup = checked(1034);
    for (int i = 0; i < 9; ++i)
        if (checked(1003+i)) next.location = kLocations[i];
    if(next.location!=settings.location)next.osdCustomPosition=false;
    return TRUE;
}

bool CommitSettings(HWND dialog,const Settings& next) {
    if (next==settings) return true;
    if(!ConfigureHotkey(next)){
        ConfigureHotkey(settings);MessageBoxW(dialog,settings.language==UiLanguage::English?L"The hotkey is already in use. Choose a different combination.":L"快捷键已被占用，请选择其他组合。",L"TrayIndicator",MB_OK|MB_ICONINFORMATION);return false;
    }
    if (!SaveSettings(next)) {
        ConfigureHotkey(settings);
        MessageBoxW(dialog,text.saveError.c_str(),text.title.c_str(),MB_OK | MB_ICONERROR);
        return false;
    }
    settings = next;
    fnBlocker.Configure(settings.disableKeys&&settings.blockFn);
    if(!settings.bossEnabled)privacy.Restore();
    position = TipPosition(settings.location);
    ResetControlTap();
    LoadSkin();
    previewSettings.reset();ConfigurePolling();batteryMonitor.Configure(BatteryConfiguration());
    UpdateBatteryPanel(settings,batteryPaused);
    if(!settings.display)HideTip();
    volumeTip = false;
    smartTip = true;
    UpdateTray();
    if (settings.scrollKey) SyncScrollMute();
    return TRUE;
}

void OpenSettings(HWND owner) {
    Settings draft=settings;EditSettings(owner,draft,OptionProc,CommitSettings);
}

INT_PTR CALLBACK AboutProc(HWND dialog,UINT message,WPARAM wp,LPARAM) {
    if (message == WM_INITDIALOG) {
        aboutDialog = dialog;
        LocalizeAbout(dialog);
        return TRUE;
    }
    if (message == WM_DESTROY) {
        if (aboutDialog == dialog) aboutDialog = nullptr;
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == IDOK)) {
        EndDialog(dialog,message == WM_COMMAND ? IDOK : LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}

void PopupMenu(HWND owner) {
    POINT cursor{};
    GetCursorPos(&cursor);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    InsertMenuW(menu,UINT_MAX,MF_BYPOSITION,kAbout,text.aboutMenu.c_str());
    InsertMenuW(menu,UINT_MAX,MF_BYPOSITION,kOption,text.option.c_str());
    HMENU languages = CreatePopupMenu();
    if (languages) {
        AppendMenuW(languages,MF_STRING,kLanguageChinese,L"简体中文");
        AppendMenuW(languages,MF_STRING,kLanguageEnglish,L"English");
        CheckMenuRadioItem(languages,kLanguageChinese,kLanguageEnglish,
            settings.language == UiLanguage::English ? kLanguageEnglish : kLanguageChinese,MF_BYCOMMAND);
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(languages),text.languageMenu.c_str());
    }
    batteryMenu=CreatePopupMenu();
    if (batteryMenu) {
        PopulateBatteryMenu();
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(batteryMenu),text.batteryMenu.c_str());
    }
    if(!settings.disabledKeys.empty()||settings.blockFn)AppendMenuW(menu,MF_STRING|(settings.disableKeys?MF_CHECKED:0),kToggleBlockedKeys,settings.language==UiLanguage::English?L"Block selected keys":L"按键禁用");
    if(settings.bossEnabled)AppendMenuW(menu,MF_STRING,kBossToggle,settings.language==UiLanguage::English?L"Hide / restore windows":L"隐藏 / 恢复窗口");
    if(privacy.HasHidden())AppendMenuW(menu,MF_STRING,kRestoreWindows,settings.language==UiLanguage::English?L"Restore hidden windows":L"恢复隐藏窗口");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    InsertMenuW(menu,UINT_MAX,MF_BYPOSITION,kExit,text.exit.c_str());
    SetForegroundWindow(owner);
    TrackPopupMenu(menu,TPM_RIGHTBUTTON,cursor.x,cursor.y,0,owner,nullptr);
    // WM_COMMAND may be queued until TrackPopupMenu returns. Keep the device
    // snapshot alive until the next popup is populated.
    batteryMenu=nullptr;
    DestroyMenu(menu);
}

INT_PTR CALLBACK MainProc(HWND dialog,UINT message,WPARAM wp,LPARAM lp) {
    if (taskbarCreated && message == taskbarCreated) {
        locks = ReadLocks();
        AddTrayIcon();
        batteryTrayVisible=false;RefreshBatteryTray(true);
        return TRUE;
    }
    switch (message) {
    case WM_INITMENUPOPUP:
        if (reinterpret_cast<HMENU>(wp)==batteryMenu && batteryMenu) {
            PopulateBatteryMenu();
            const auto snapshot=batteryMonitor.Snapshot();
            if (GetTickCount64()-snapshot.completedAt>1000) batteryMonitor.Refresh();
        }
        return TRUE;
    case WM_DEVICECHANGE:
        batteryMonitor.Refresh();return TRUE;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        AddTrayIcon();RefreshBatteryTray(true);RefreshPersistentTip();return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if(!dragging&&IsWindowVisible(window)){PositionOverlay(window,TipSettings(),locks,tipTransient,volumeTip);InvalidateRect(window,nullptr,FALSE);}return TRUE;
    case WM_POWERBROADCAST:
        if(wp==PBT_APMRESUMEAUTOMATIC||wp==PBT_APMRESUMESUSPEND||wp==PBT_APMRESUMECRITICAL)SetTimer(window,10,250,nullptr);
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if(wp==WTS_SESSION_UNLOCK||wp==WTS_CONSOLE_CONNECT||wp==WTS_REMOTE_CONNECT)SetTimer(window,10,250,nullptr);
        return TRUE;
    case WM_HOTKEY:
        if(wp==1)OpenBatteryPanel();
        if(wp==2&&settings.bossEnabled&&!privacy.Toggle(settings))MessageBoxW(window,text.saveError.c_str(),L"TrayIndicator",MB_OK|MB_ICONERROR);
        return TRUE;
    case WM_TIMER:
        if(wp==12){KillTimer(window,12);if(settings.scrollKey)SyncScrollMute();bool muted=false;if(settings.display&&settings.muteOverlay&&ReadMute(muted)){
            muteVolume=0;ReadVolume(muteVolume);muteStatus=muted;volumeTip=true;smartTip=false;ShowTip();}return TRUE;}
        if(wp==13){privacy.Poll();return TRUE;}
        if(wp==11){
            KillTimer(window,11);locks=ReadLocks();AddTrayIcon();
            if(!tipTransient)RefreshPersistentTip();
            else if(!volumeTip&&settings.osdMode==2){
                if(!OverlayMask(TipSettings(),locks,true))HideTip();
                else if(IsWindowVisible(window)){smartTip=true;DrawLockTip();PositionOverlay(window,TipSettings(),locks,true);InvalidateRect(window,nullptr,FALSE);}
            }
            return TRUE;
        }
        if(wp==10){KillTimer(window,10);Resynchronize(true);return TRUE;}
        if(wp==9){auto actual=ReadLocks();if(actual!=locks){locks=actual;AddTrayIcon();if(settings.display){smartTip=true;volumeTip=false;ShowTip();}}return TRUE;}
        break;
    case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        if(TipSettings().osdDraggable){dragging=true;GetCursorPos(&dragOrigin);RECT r{};GetWindowRect(window,&r);dragWindow={r.left,r.top};SetCapture(window);}return TRUE;
    case WM_MOUSEMOVE:
        if(dragging){POINT p{};GetCursorPos(&p);SetWindowPos(window,nullptr,dragWindow.x+p.x-dragOrigin.x,dragWindow.y+p.y-dragOrigin.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);}return TRUE;
    case WM_LBUTTONUP:
        if(dragging){dragging=false;ReleaseCapture();RECT r{};GetWindowRect(window,&r);Settings next=settings;next.osdX=r.left;next.osdY=r.top;next.osdCustomPosition=true;
            MONITORINFOEXW info{};info.cbSize=sizeof(info);if(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&info))next.osdMonitor=info.szDevice;
            if(SaveSettings(next))settings=next;else{PositionOverlay(window,settings,locks,tipTransient);MessageBoxW(window,text.saveError.c_str(),L"TrayIndicator",MB_OK|MB_ICONERROR);}}return TRUE;
    case WM_CAPTURECHANGED:dragging=false;return TRUE;
    case kPreviewOsd:
        if(wp&&lp){previewSettings=*reinterpret_cast<const Settings*>(lp);smartTip=true;volumeTip=false;ShowTip();}
        else{HideTip();tipTransient=false;RefreshPersistentTip();}return TRUE;
    case WM_INITDIALOG: {
        const auto icon = reinterpret_cast<LPARAM>(LoadImageW(instance,MAKEINTRESOURCEW(113),
            IMAGE_ICON,0,0,LR_SHARED | LR_DEFAULTSIZE));
        SendMessageW(dialog,WM_SETICON,ICON_BIG,icon);
        SendMessageW(dialog,WM_SETICON,ICON_SMALL,icon);
        SetWindowLongW(dialog,GWL_EXSTYLE,GetWindowLongW(dialog,GWL_EXSTYLE) | WS_EX_LAYERED);
        SetWindowRgn(dialog,CreateRoundRectRgn(0,0,122,123,20,20),TRUE);
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(dialog,&paint);
        PaintTip(dialog,dc);
        EndPaint(dialog,&paint);
        return TRUE;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_PRINTCLIENT:
    case WM_PRINT: PaintTip(dialog,reinterpret_cast<HDC>(wp)); return TRUE;
    case WM_CLOSE: DestroyWindow(dialog); return TRUE;
    case WM_DESTROY:
        fnBlocker.Stop();
        privacy.Restore();if(bossHotkeyRegistered)UnregisterHotKey(window,2);
        CloseBatteryPanel();WTSUnRegisterSessionNotification(window);if(hotkeyRegistered)UnregisterHotKey(window,1);RemoveIndependentTrays();
        batteryMonitor.Stop();RemoveBatteryTray();batteryRenderer.reset();
        Shell_NotifyIconW(NIM_DELETE,&tray);
        if (keyboardHook) { UnhookWindowsHookEx(keyboardHook); keyboardHook = nullptr; }
        if (mouseHook) { UnhookWindowsHookEx(mouseHook); mouseHook = nullptr; }
        for (UINT_PTR timer : {3u,4u,8u,9u,10u,11u,12u,13u}) KillTimer(dialog,timer);
        ReleaseGraphics();
        PostQuitMessage(0);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wp)>=kBatteryFirst && LOWORD(wp)<=kBatteryLast) {
            const auto found=batteryCommands.find(LOWORD(wp));
            if (found!=batteryCommands.end()) {
                if (found->second.id==settings.batteryDeviceId) SelectBattery(L"",L"",settings.batteryAlerts);
                else SelectBattery(found->second.id,found->second.name,settings.batteryAlerts);
            }
            return TRUE;
        }
        switch (LOWORD(wp)) {
        case IDOK: HideTip(); break;
        case kOption: OpenSettings(dialog); break;
        case kToggleBlockedKeys:{Settings next=settings;next.disableKeys=!next.disableKeys;CommitSettings(dialog,next);break;}
        case kBossToggle:if(settings.bossEnabled&&!privacy.Toggle(settings))MessageBoxW(window,text.saveError.c_str(),L"TrayIndicator",MB_OK|MB_ICONERROR);break;
        case kRestoreWindows:privacy.Restore();break;
        case kExit: DestroyWindow(dialog); break;
        case kAbout: DialogBoxParamW(instance,MAKEINTRESOURCEW(103),dialog,AboutProc,0); break;
        case kLanguageChinese: SwitchLanguage(UiLanguage::SimplifiedChinese); break;
        case kLanguageEnglish: SwitchLanguage(UiLanguage::English); break;
        case kBatteryNone:SelectBattery(L"",L"",settings.batteryAlerts);break;
        case kBatteryRefresh:batteryMonitor.Refresh();break;
        case kBatteryAlerts:SelectBattery(settings.batteryDeviceId,settings.batteryDeviceName,!settings.batteryAlerts);break;
        case kBatteryPanel:OpenBatteryPanel();break;
        case kBatteryPause:batteryPaused=!batteryPaused;batteryMonitor.Configure(BatteryConfiguration());UpdateBatteryPanel(settings,batteryPaused);break;
        }
        return TRUE;
    case kTrayMessage:
        if (lp == WM_CONTEXTMENU || lp == WM_RBUTTONDOWN) PopupMenu(dialog);
        else if(lp==WM_LBUTTONUP&&wp>=3&&wp<=5){
            const WORD keys[]={VK_CAPITAL,VK_NUMLOCK,VK_SCROLL};INPUT events[2]{};for(auto& e:events){e.type=INPUT_KEYBOARD;e.ki.wVk=keys[wp-3];if(e.ki.wVk==VK_NUMLOCK)e.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;}events[1].ki.dwFlags|=KEYEVENTF_KEYUP;SendInput(2,events,sizeof(INPUT));
        }
        else if(lp==WM_LBUTTONDBLCLK&&wp==2)OpenBatteryPanel();
        else if (lp == WM_LBUTTONDBLCLK)
            OpenSettings(dialog);
        return TRUE;
    case kShowTip: ShowTip(); return TRUE;
    case kHideTip: HideTip(); return TRUE;
    case kBatteryUpdated:UpdateBatteryDevices();return TRUE;
    case kRefreshLocks:
        // The foreground thread finishes updating toggle state after the hook returns.
        // Reading immediately on key-up can replace the correct prediction with old state.
        SetTimer(window,11,50,nullptr);
        return TRUE;
    case kSetMute:
        if (settings.scrollKey) SetMute(wp != 0);
        return TRUE;
    case kPhysicalMute:SetTimer(window,12,60,nullptr);return TRUE;
    case kQueryFnStatus:SetWindowLongPtrW(dialog,DWLP_MSGRESULT,static_cast<LONG_PTR>(fnBlocker.Status()));return TRUE;
    case kEnsureCaptureHook:Resynchronize(true);SetWindowLongPtrW(dialog,DWLP_MSGRESULT,keyboardHook!=nullptr);return TRUE;
    case kAdjustVolume: {
        if (!settings.volume) return TRUE;
        wheelRemainder += static_cast<short>(wp);
        bool changed = false;
        while (wheelRemainder >= WHEEL_DELTA) {
            changed = StepVolume(true) || changed;
            wheelRemainder -= WHEEL_DELTA;
        }
        while (wheelRemainder <= -WHEEL_DELTA) {
            changed = StepVolume(false) || changed;
            wheelRemainder += WHEEL_DELTA;
        }
        if (changed && settings.display) { muteStatus.reset();volumeTip = true; smartTip = false; ShowTip(); }
        return TRUE;
    }
    }
    return FALSE;
}
}

int Run(HINSTANCE module) {
    instance = module;
    if(auto dpi=reinterpret_cast<BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT)>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetProcessDpiAwarenessContext")))dpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    mutexHandle = CreateMutexW(nullptr,FALSE,kMutex);
    if (!mutexHandle) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mutexHandle); return 0; }
    settings = LoadSettings();
    MigrateLegacyAutoStart(settings);
    position = TipPosition(settings.location);
    text = LoadText(settings.language);
    LoadSkin();
    locks = ReadLocks();
    for (int key = 0; key < static_cast<int>(pressed.size()); ++key)
        pressed[key] = (GetAsyncKeyState(key)&0x8000) != 0;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    InitCommonControls();
    window = CreateDialogParamW(instance,MAKEINTRESOURCEW(102),nullptr,MainProc,0);
    if (!window || !CreateFrame()) {
        if (window) DestroyWindow(window);
        else ReleaseGraphics();
        CloseHandle(mutexHandle);
        return 1;
    }
    AddTrayIcon();
    privacy.Recover();SetTimer(window,13,250,nullptr);
    fnBlocker.Configure(settings.disableKeys&&settings.blockFn);
    keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL,KeyboardProc,instance,0);
    mouseHook = SetWindowsHookExW(WH_MOUSE_LL,MouseProc,instance,0);
    ConfigurePolling();WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
    if(!ConfigureHotkey(settings))MessageBoxW(window,settings.language==UiLanguage::English?L"The configured hotkey is already in use.":L"已配置的快捷键被其他程序占用。",L"TrayIndicator",MB_OK|MB_ICONINFORMATION);
    ApplyStartupNumLock();
    batteryRenderer.reset(new BatteryIconRenderer(instance));
    batteryMonitor.Configure(BatteryConfiguration());batteryMonitor.Start(window,kBatteryUpdated);
    if (settings.scrollKey) SyncScrollMute();
    smartTip = settings.control;
    UpdateTray();
    MSG message{};
    BOOL received = 0;
    while ((received = GetMessageW(&message,nullptr,0,0)) > 0) {
        if (!HandleAuxiliaryMessage(message) && !IsDialogMessageW(window,&message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    CloseHandle(mutexHandle);
    return received < 0 ? 1 : static_cast<int>(message.wParam);
}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    return indicator::Run(instance);
}
