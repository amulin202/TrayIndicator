#define NOMINMAX
#include "battery.h"
#include <setupapi.h>
#include <devpkey.h>
#include <hidsdi.h>
#include <hidclass.h>
#include <hidusage.h>
#include <algorithm>
#include <map>
#include <optional>
#include <cwctype>
#include "device_identity.h"
#pragma comment(lib,"hid.lib")

namespace indicator {
int NormalizeHidBattery(ULONG value,LONG minimum,LONG maximum,USHORT page,USHORT usage) {
    if(page==0x85 && usage==0x64)return value<=100?static_cast<int>(value):-1;
    if(!((page==6&&usage==0x20)||(page==0x0d&&usage==0x3b)))return -1;
    if(minimum<0||maximum<=minimum||value>static_cast<ULONG>(maximum)||value<static_cast<ULONG>(minimum))return -1;
    return static_cast<int>((static_cast<unsigned long long>(value)-minimum)*100/(maximum-minimum));
}
namespace {
using Bytes=std::vector<BYTE>;
struct Handle {HANDLE value=INVALID_HANDLE_VALUE;~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}};
struct Parsed {PHIDP_PREPARSED_DATA value=nullptr;~Parsed(){if(value)HidD_FreePreparsedData(value);}};
bool Stopped(HANDLE stop){return WaitForSingleObject(stop,0)==WAIT_OBJECT_0;}
std::wstring Lower(std::wstring s){for(auto& c:s)c=static_cast<wchar_t>(towlower(c));return s;}
bool ReadReport(HANDLE handle,HANDLE stop,Bytes& data,HIDP_REPORT_TYPE type) {
    if(Stopped(stop)||data.empty()||data.size()>4096)return false;
    OVERLAPPED operation{};operation.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!operation.hEvent)return false;
    DWORD count=0;
    const auto code=type==HidP_Feature?IOCTL_HID_GET_FEATURE:IOCTL_HID_GET_INPUT_REPORT;
    BOOL ok=DeviceIoControl(handle,code,data.data(),static_cast<DWORD>(data.size()),data.data(),static_cast<DWORD>(data.size()),&count,&operation);
    if(!ok&&GetLastError()==ERROR_IO_PENDING){HANDLE waits[]={stop,operation.hEvent};
        if(WaitForMultipleObjects(2,waits,FALSE,180)!=WAIT_OBJECT_0+1){CancelIoEx(handle,&operation);GetOverlappedResult(handle,&operation,&count,TRUE);ok=FALSE;}
        else ok=GetOverlappedResult(handle,&operation,&count,FALSE);}
    CloseHandle(operation.hEvent);if(!ok||!count)return false;if(count<data.size())data.resize(count);return true;
}
bool Contains(const HIDP_VALUE_CAPS& cap,USHORT usage){return cap.IsRange?usage>=cap.Range.UsageMin&&usage<=cap.Range.UsageMax:usage==cap.NotRange.Usage;}
bool BatteryCapability(PHIDP_PREPARSED_DATA parsed,const HIDP_CAPS& caps){
    for(auto type:{HidP_Feature,HidP_Input}){USHORT count=type==HidP_Feature?caps.NumberFeatureValueCaps:caps.NumberInputValueCaps;if(!count||count>1024)continue;
        std::vector<HIDP_VALUE_CAPS> values(count);if(HidP_GetValueCaps(type,values.data(),&count,parsed)!=HIDP_STATUS_SUCCESS)continue;
        for(USHORT i=0;i<count;++i){const auto& cap=values[i];if((cap.UsagePage==6&&Contains(cap,0x20))||(cap.UsagePage==0x0d&&Contains(cap,0x3b))||
            (cap.UsagePage==0x85&&(Contains(cap,0x64)||Contains(cap,0x66)||Contains(cap,0x67))))return true;}}
    return false;
}
void StandardBattery(HANDLE handle,HANDLE stop,PHIDP_PREPARSED_DATA parsed,const HIDP_CAPS& caps,BatteryDevice& device) {
    std::map<USHORT,std::pair<std::optional<ULONG>,std::optional<ULONG>>> capacities;bool charging=false;
    for(auto type:{HidP_Feature,HidP_Input}){
        const auto total=type==HidP_Feature?caps.NumberFeatureValueCaps:caps.NumberInputValueCaps;if(!total||total>1024)continue;
        std::vector<HIDP_VALUE_CAPS> values(total);USHORT count=total;
        if(HidP_GetValueCaps(type,values.data(),&count,parsed)!=HIDP_STATUS_SUCCESS)continue;values.resize(count);
        std::map<BYTE,Bytes> reports;
        for(const auto& cap:values){if(Stopped(stop))return;std::vector<USHORT> wanted;
            if(cap.UsagePage==0x85){const USHORT usages[]={0x64,0x66,0x67,0x44};for(auto usage:usages)if(Contains(cap,usage))wanted.push_back(usage);}
            else if(cap.UsagePage==6&&Contains(cap,0x20))wanted.push_back(0x20);
            else if(cap.UsagePage==0x0d&&Contains(cap,0x3b))wanted.push_back(0x3b);
            if(wanted.empty())continue;
            if(!reports.contains(cap.ReportID)){Bytes report(type==HidP_Feature?caps.FeatureReportByteLength:caps.InputReportByteLength);
                if(!report.empty())report[0]=cap.ReportID;if(!ReadReport(handle,stop,report,type))report.clear();reports.emplace(cap.ReportID,std::move(report));}
            auto& report=reports[cap.ReportID];if(report.empty())continue;
            for(auto usage:wanted){ULONG raw=0;
                if(HidP_GetUsageValue(type,cap.UsagePage,cap.LinkCollection,usage,&raw,parsed,reinterpret_cast<PCHAR>(report.data()),static_cast<ULONG>(report.size()))!=HIDP_STATUS_SUCCESS)continue;
                const int percent=NormalizeHidBattery(raw,cap.LogicalMin,cap.LogicalMax,cap.UsagePage,usage);if(percent>=0)device.percent=percent;
                if(cap.UsagePage==0x85){if(usage==0x66)capacities[cap.LinkCollection].first=raw;else if(usage==0x67)capacities[cap.LinkCollection].second=raw;else if(usage==0x44)charging|=raw!=0;}}
        }
    }
    if(device.percent<0)for(const auto& [link,capacity]:capacities){(void)link;if(capacity.first&&capacity.second&&*capacity.second>0&&*capacity.first<=*capacity.second){device.percent=static_cast<int>(100ull*(*capacity.first)/(*capacity.second));break;}}
    device.charging=charging;
}
}
std::vector<BatteryDevice> ScanHidBatteries(HANDLE stop){
    std::vector<BatteryDevice> result;GUID guid{};HidD_GetHidGuid(&guid);
    auto set=SetupDiGetClassDevsW(&guid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);if(set==INVALID_HANDLE_VALUE)return result;
    SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(interfaceData)};
    for(DWORD index=0;!Stopped(stop)&&SetupDiEnumDeviceInterfaces(set,nullptr,&guid,index,&interfaceData);++index){
        DWORD size=0;SetupDiGetDeviceInterfaceDetailW(set,&interfaceData,nullptr,0,&size,nullptr);if(!size||size>65536)continue;
        std::vector<BYTE> memory(size);auto detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(memory.data());detail->cbSize=sizeof(*detail);
        SP_DEVINFO_DATA info{sizeof(info)};if(!SetupDiGetDeviceInterfaceDetailW(set,&interfaceData,detail,size,nullptr,&info))continue;
        const auto path=Lower(detail->DevicePath);if(path.find(L"vhf")!=path.npos||path.find(L"root#")!=path.npos)continue;
        const auto transport=device_identity::PhysicalTransport(info.DevInst);if(transport==device_identity::Transport::Unknown)continue;
        Handle handle;handle.value=CreateFileW(detail->DevicePath,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(handle.value==INVALID_HANDLE_VALUE)handle.value=CreateFileW(detail->DevicePath,0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);if(handle.value==INVALID_HANDLE_VALUE)continue;
        Parsed parsed;if(!HidD_GetPreparsedData(handle.value,&parsed.value))continue;HIDP_CAPS caps{};if(HidP_GetCaps(parsed.value,&caps)!=HIDP_STATUS_SUCCESS)continue;
        BatteryDevice device;device.kind=caps.UsagePage==1&&caps.Usage==6?BatteryKind::Keyboard:caps.UsagePage==1&&caps.Usage==2?BatteryKind::Mouse:caps.UsagePage==1&&(caps.Usage==4||caps.Usage==5)?BatteryKind::Gamepad:BatteryKind::Unknown;
        wchar_t product[256]{};HidD_GetProductString(handle.value,product,sizeof(product));device.name=product;
        if(device.name.empty()){DEVPROPTYPE type=0;wchar_t text[512]{};if(SetupDiGetDevicePropertyW(set,&info,&DEVPKEY_Device_FriendlyName,&type,reinterpret_cast<BYTE*>(text),sizeof(text),nullptr,0))device.name=text;}
        if(device.name.empty())device.name=L"HID device";
        const bool batteryCapable=BatteryCapability(parsed.value,caps);
        const auto productName=Lower(device.name);const bool receiver=transport==device_identity::Transport::Usb&&(productName.find(L"receiver")!=productName.npos||productName.find(L"接收器")!=productName.npos);
        if(!batteryCapable&&!receiver)continue;
        GUID container{};DEVPROPTYPE type=0;std::wstring identity=detail->DevicePath;
        if(SetupDiGetDevicePropertyW(set,&info,&DEVPKEY_Device_ContainerId,&type,reinterpret_cast<BYTE*>(&container),sizeof(container),nullptr,0)&&type==DEVPROP_TYPE_GUID&&!IsEqualGUID(container,GUID{})){wchar_t text[40]{};StringFromGUID2(container,text,40);identity=text;}
        device.id=L"hid:"+identity;if(device.kind==BatteryKind::Keyboard)device.id+=L":keyboard";else if(device.kind==BatteryKind::Mouse)device.id+=L":mouse";
        device.source=L"Windows HID";StandardBattery(handle.value,stop,parsed.value,caps,device);
        if(!batteryCapable&&receiver){device.id=L"hid:"+identity;device.kind=BatteryKind::Unknown;device.source=L"USB receiver";}
        device.readAt=GetTickCount64();result.push_back(std::move(device));
    }
    SetupDiDestroyDeviceInfoList(set);MergeBatteryDevices(result);return result;
}
}
