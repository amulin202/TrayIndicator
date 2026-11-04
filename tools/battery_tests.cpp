#define NOMINMAX
#include "../src/battery.h"
#include <winrt/base.h>
#include <cmath>
#include <filesystem>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace indicator;

void ExtendedTests(){
    assert(NormalizeHidBattery(0,0,100,0x85,0x64)==0);
    assert(NormalizeHidBattery(100,0,100,0x85,0x64)==100);
    assert(NormalizeHidBattery(255,0,100,0x85,0x64)==-1);
    assert(NormalizeHidBattery(128,0,255,6,0x20)==50);
    assert(NormalizeHidBattery(101,0,100,6,0x20)==-1);
    assert(NormalizeHidBattery(20,0,0,6,0x20)==-1);
    assert(NormalizeHidBattery(20,0,100,0x85,0x66)==-1);
    BatteryDevice phone;
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 66\nscale: 100\nstatus: 2\n",phone));
    assert(phone.name==L"Generic phone"&&phone.percent==66&&phone.charging&&phone.id==L"mobile:serial");
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 40\nscale: 80\nstatus: 3\n",phone)&&phone.percent==50&&!phone.charging);
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 255\nscale: 100\n",phone)&&phone.percent==-1);
    assert(ParseAndroidBattery("SERIAL\nGeneric phone\nlevel: 10\nscale: 0\n",phone)&&phone.percent==-1);
    assert(!ParseAndroidBattery("SERIAL\n",phone));
    assert(!ParseAndroidBattery("VIRTUAL\nVirtual device\nqemu: 1\nlevel: 100\nscale: 100\n",phone));
    assert(!ParseAndroidBattery("VIRTUAL\nVirtual device\nboot_qemu: true\nlevel: 100\nscale: 100\n",phone));
    assert(!ParseAndroidBattery("TV\nNo battery\npresent: false\nlevel: 0\nscale: 100\n",phone));
    BatteryDevice tablet;assert(ParseAndroidBattery("TABLET\nTablet\ncharacteristics: tablet\nlevel: 78\nscale: 100\n",tablet)&&tablet.kind==BatteryKind::Portable);
    BatteryDevice other;
    assert(ParseAndroidBattery("OTHER-SERIAL\nPhone Alpha\nlevel: 27\nscale: 100\nstatus: 3\n",other));
    assert(other.name==L"Phone Alpha"&&other.id==L"mobile:other-serial"&&other.percent==27&&!other.charging);
    assert(ParseAndroidBattery("OTHER-SERIAL\n移动设备乙\nlevel: 81\nscale: 100\nstatus: 2\n",other));
    assert(other.name==L"移动设备乙"&&other.id==L"mobile:other-serial"&&other.percent==81&&other.charging);
    assert(phone.name==L"Generic phone"&&phone.id==L"mobile:serial");
    std::cout<<"PASS: standard HID percentage/range/unknown validation; generic authorized Android model, identity, charge status and scale parsing.\n";
    BatteryHistory history;BatteryDevice mouse{L"estimate-test",L"Mouse",L"test",90};
    history.Observe({mouse},1000);assert(history.SecondsLeft(mouse)<0);
    for(int i=1;i<=3;++i){mouse.percent=90-i*2;history.Observe({mouse},1000+i*600);}
    assert(std::abs(history.SecondsLeft(mouse)-25200)<1);
    wchar_t temp[MAX_PATH]{},unique[MAX_PATH]{};GetTempPathW(MAX_PATH,temp);GetTempFileNameW(temp,L"tri",0,unique);DeleteFileW(unique);assert(CreateDirectoryW(unique,nullptr));
    auto path=std::wstring(unique)+L"\\history.json";history.Save(path,2800,true);BatteryHistory restored;restored.Load(path);assert(std::abs(restored.SecondsLeft(mouse)-25200)<1);
    DeleteFileW(path.c_str());RemoveDirectoryW(unique);
    mouse.approximate=true;assert(history.SecondsLeft(mouse)<0);mouse.approximate=false;mouse.charging=true;history.Observe({mouse},3000);assert(history.SecondsLeft(mouse)<0);
    ConnectionPolicy connections;mouse.charging=false;assert(connections.Observe({},true,true).empty());assert(connections.Observe({mouse},true,true).empty());assert(connections.Observe({},true,true).empty());
    assert(connections.Observe({mouse},true,true).empty());auto changes=connections.Observe({mouse},true,true);assert(changes.size()==1&&changes[0].second);
    assert(connections.Observe({},false,true).empty());assert(connections.Observe({},true,true).empty());changes=connections.Observe({},true,true);assert(changes.size()==1&&!changes[0].second);
    LowBatteryPolicy custom;mouse.percent=35;assert(custom.Observe({mouse},1000,true,40).empty());assert(custom.Observe({mouse},31000,true,40).size()==1);
    LowBatteryPolicy criticalOnly;mouse.percent=8;assert(criticalOnly.Observe({mouse},1000,true,5).empty());assert(criticalOnly.Observe({mouse},31000,true,5).empty());
    mouse.components={{L"left",2,true},{L"right",80,false},{L"case",100,false}};LowBatteryPolicy mixed;assert(mixed.Observe({mouse},1000,true).empty());assert(mixed.Observe({mouse},31000,true).empty());
    std::cout<<"PASS: battery history/estimate/persistence, charging suppression, connection debounce, error isolation and alert thresholds.\n";
}

int wmain(int argc,wchar_t** argv) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    ExtendedTests();
    LowBatteryPolicy policy;
    BatteryDevice mouse{L"mouse-a",L"Wireless mouse",L"test",18,false,false,false,BatteryKind::Mouse};
    assert(policy.Observe({mouse},1000,true).empty());
    assert(policy.Observe({mouse},31000,true).size()==1);
    assert(policy.Observe({mouse},61000,true).empty());
    assert(policy.Observe({},91000,true).empty());
    assert(policy.Observe({mouse},121000,true).empty());
    mouse.percent=10;
    assert(policy.Observe({mouse},151000,true).empty());
    auto warning=policy.Observe({mouse},181000,true);assert(warning.size()==1 && warning[0].stage==2);
    mouse.percent=5;
    assert(policy.Observe({mouse},211000,true).empty());
    warning=policy.Observe({mouse},241000,true);assert(warning.size()==1 && warning[0].stage==3);
    assert(policy.Observe({mouse},271000,true).empty());
    mouse.charging=true;assert(policy.Observe({mouse},301000,true).empty());
    mouse.percent=80;mouse.charging=false;assert(policy.Observe({mouse},331000,true).empty());
    mouse.percent=19;assert(policy.Observe({mouse},361000,true).empty());
    assert(policy.Observe({mouse},391000,true).size()==1);
    mouse.percent=-1;assert(policy.Observe({mouse},421000,true).empty());
    assert(policy.Observe({mouse},451000,true).empty());
    mouse.percent=8;assert(policy.Observe({mouse},481000,false).empty());
    assert(policy.Observe({mouse},511000,false).empty());
    BatteryDevice second=mouse;second.id=L"mouse-b";second.percent=40;
    std::vector<BatteryDevice> duplicates{mouse,second,second};
    second.percent=75;duplicates.push_back(second);
    MergeBatteryDevices(duplicates);assert(duplicates.size()==2);
    BatteryDevice unknown=mouse;unknown.percent=-1;
    BatteryDevice exact=mouse;exact.percent=85;
    std::vector<BatteryDevice> readings{unknown,exact};MergeBatteryDevices(readings);
    assert(readings.size()==1 && readings[0].percent==85);
    auto cached=exact;cached.percent=60;cached.source=L"Windows PnP";exact.source=L"Windows HID";
    readings={cached,exact};MergeBatteryDevices(readings);assert(readings.size()==1&&readings[0].percent==85);
    std::cout<<"PASS: low battery debounce, escalation, charging suppression, reconnect cooldown, recovery, unknown values, disabled alerts and device deduplication.\n";
    {
        const std::wstring container=L"{01234567-89AB-CDEF-0123-456789ABCDEF}";
        BatteryDevice receiver;receiver.id=L"hid:"+container;receiver.name=L"USB Receiver";receiver.source=L"USB receiver";receiver.kind=BatteryKind::Unknown;
        BatteryDevice key=receiver;key.id+=L":keyboard";key.name=L"Keyboard";key.source=L"Windows HID";key.kind=BatteryKind::Keyboard;key.percent=48;
        BatteryDevice cachedRoot=key;cachedRoot.id=L"pnp:"+container;cachedRoot.source=L"Windows PnP";cachedRoot.percent=40;
        std::vector<BatteryDevice> reported{receiver,key,cachedRoot};MergeBatteryDevices(reported);
        assert(reported.size()==1&&reported[0].id==key.id&&reported[0].percent==48);
        auto pointer=key;pointer.id=L"hid:"+container+L":mouse";pointer.name=L"Mouse";pointer.kind=BatteryKind::Mouse;pointer.percent=66;
        reported={receiver,key,pointer,cachedRoot};MergeBatteryDevices(reported);assert(reported.size()==2);
        reported={receiver,receiver};MergeBatteryDevices(reported);assert(reported.size()==1&&reported[0].kind==BatteryKind::Unknown);
        std::cout<<"PASS: receiver collections stay one unknown device; PnP/HID containers deduplicate; independently reported child batteries remain separate.\n";
    }
    {
        BatteryIconRenderer renderer(GetModuleHandleW(nullptr));
        for (int kind=0;kind<8;++kind) {
            mouse.kind=static_cast<BatteryKind>(kind);
            for (int level : {-1,0,5,20,50,100}) {
                mouse.percent=level;
                const auto icon=renderer.Render(mouse);assert(icon);
                ICONINFO info{};assert(GetIconInfo(icon,&info));
                BITMAP details{};assert(GetObjectW(info.hbmColor,sizeof(details),&details));
                auto taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);const auto dpi=taskbar?GetDpiForWindow(taskbar):GetDpiForSystem();
                assert(details.bmWidth==std::max(16,GetSystemMetricsForDpi(SM_CXSMICON,dpi?dpi:96))&&details.bmHeight==details.bmWidth&&details.bmBitsPixel==32);
                if(kind==0&&level==50){BITMAPINFO header{};header.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);header.bmiHeader.biWidth=details.bmWidth;header.bmiHeader.biHeight=-details.bmHeight;header.bmiHeader.biPlanes=1;header.bmiHeader.biBitCount=32;header.bmiHeader.biCompression=BI_RGB;
                    std::vector<DWORD> pixels(details.bmWidth*details.bmHeight);auto dc=GetDC(nullptr);assert(GetDIBits(dc,info.hbmColor,0,details.bmHeight,pixels.data(),&header,DIB_RGB_COLORS));ReleaseDC(nullptr,dc);
                    bool clear=false,soft=false,solid=false;for(auto pixel:pixels){auto alpha=pixel>>24;clear|=alpha==0;soft|=alpha>0&&alpha<255;solid|=alpha==255;}assert(clear&&soft&&solid);}
                if (info.hbmColor) DeleteObject(info.hbmColor);
                if (info.hbmMask) DeleteObject(info.hbmMask);
                DestroyIcon(icon);
            }
        }
        mouse.percent=50;mouse.charging=true;
        const auto initial=renderer.Render(mouse);assert(initial);DestroyIcon(initial);
        const DWORD before=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        for (int i=0;i<100;++i) { const auto icon=renderer.Render(mouse);assert(icon);DestroyIcon(icon); }
        const DWORD after=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        assert(before==after);
        std::cout<<"PASS: HaloBattery pictograms, all device kinds and battery levels, charging, and 100 icon cycles without GDI growth.\n";
    }
    if (argc>1 && std::wstring(argv[1])==L"--probe") {
        HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        const auto devices=ScanBatteryDevices(stop);CloseHandle(stop);
        std::cout<<"LIVE_DEVICE_COUNT="<<devices.size()<<"\n";
        for (const auto& device:devices) std::wcout<<device.name<<L" | "<<device.percent<<L" | "<<device.source<<L"\n";
    }
    return 0;
}
