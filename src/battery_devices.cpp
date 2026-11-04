#define NOMINMAX
#define INITGUID
#include "battery.h"
#include <setupapi.h>
#include <devpkey.h>
#include <devguid.h>
#include <cfgmgr32.h>
#include <xinput.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include "com_support.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.System.Power.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <array>
#include <cwctype>
#include <mutex>
#include <thread>
#include <stdexcept>
#include "device_identity.h"

#pragma comment(lib,"setupapi.lib")
#pragma comment(lib,"cfgmgr32.lib")
#pragma comment(lib,"windowsapp.lib")

namespace indicator {
namespace {
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Foundation;

const DEVPROPKEY kBluetoothBattery={{0x104ea319,0x6ee2,0x4701,{0xbd,0x47,0x8d,0xdb,0xf4,0x25,0xbb,0xe5}},2};
const DEVPROPKEY kConnected={{0x83da6326,0x97a6,0x4088,{0x94,0x53,0xa1,0x92,0x3f,0x57,0x3b,0x29}},15};

std::wstring Lower(std::wstring text) {
    for (auto& letter:text) letter=static_cast<wchar_t>(towlower(letter));
    return text;
}

std::wstring Mac(const std::wstring& value) {
    std::wstring text=value;
    for (auto& letter:text) letter=static_cast<wchar_t>(towupper(letter));
    const auto start=text.find(L"DEV_");
    if (start!=std::wstring::npos && text.size()>=start+16) {
        auto candidate=text.substr(start+4,12);
        if (std::all_of(candidate.begin(),candidate.end(),[](wchar_t c){return iswxdigit(c)!=0;})) return candidate;
    }
    std::wstring flat;for(auto c:text)if(c!=L':'&&c!=L'-')flat+=c;
    return flat.size()==12&&std::all_of(flat.begin(),flat.end(),[](wchar_t c){return iswxdigit(c)!=0;})?flat:L"";
}
std::wstring ParentAddress(DEVINST node,std::wstring id,bool bluetooth){
    for(int depth=0;depth<12;++depth){
        if(bluetooth){auto address=Mac(id);if(!address.empty())return address;}
        else if(Lower(id).rfind(L"usb\\",0)==0&&Lower(id).find(L"&mi_")==id.npos){auto split=id.find_last_of(L'\\');auto serial=id.substr(split+1);if(!serial.empty()&&serial.find(L'&')==serial.npos)return Lower(serial);}
        DEVINST parent=0;if(CM_Get_Parent(&parent,node,0)!=CR_SUCCESS)break;node=parent;wchar_t text[1024]{};if(CM_Get_Device_IDW(node,text,1024,0)!=CR_SUCCESS)break;id=text;
    }
    return {};
}
bool AndroidInterface(HDEVINFO set,SP_DEVINFO_DATA& device){
    std::array<wchar_t,2048> list{};DEVPROPTYPE type=0;
    if(!SetupDiGetDevicePropertyW(set,&device,&DEVPKEY_Device_CompatibleIds,&type,reinterpret_cast<BYTE*>(list.data()),sizeof(list),nullptr,0)||type!=DEVPROP_TYPE_STRING_LIST)return false;
    list.back()=0;
    for(const wchar_t* entry=list.data();entry<list.data()+list.size()&&*entry;entry+=wcslen(entry)+1)
        if(Lower(entry).find(L"class_ff&subclass_42&prot_01")!=std::wstring::npos)return true;
    return false;
}

BatteryKind ClassKind(unsigned raw,bool le) {
    if (le) {
        const auto category=raw>>6,sub=raw&63;
        if (category==15) {
            if (sub==1) return BatteryKind::Keyboard;
            if (sub==2) return BatteryKind::Mouse;
            if (sub==3 || sub==4) return BatteryKind::Gamepad;
        }
        if (category==37) return BatteryKind::Headset;
    } else {
        const auto major=(raw>>8)&31,minor=(raw>>2)&63;
        if (major==4 && (minor==1 || minor==2 || minor==6)) return BatteryKind::Headset;
        if (major==5) {
            if ((minor&15)==1 || (minor&15)==2) return BatteryKind::Gamepad;
            if ((minor>>4)==1 || (minor>>4)==3) return BatteryKind::Keyboard;
            if ((minor>>4)==2) return BatteryKind::Mouse;
        }
    }
    return BatteryKind::Bluetooth;
}

std::wstring PropertyText(HDEVINFO set,SP_DEVINFO_DATA& device,const DEVPROPKEY& key) {
    std::array<wchar_t,1024> value{};
    DEVPROPTYPE type=0;
    DWORD needed=0;
    if (!SetupDiGetDevicePropertyW(set,&device,&key,&type,reinterpret_cast<BYTE*>(value.data()),
                                   static_cast<DWORD>(sizeof(value)),&needed,0)) return {};
    if (type!=DEVPROP_TYPE_STRING) return {};
    value.back()=0;
    return value.data();
}

bool PropertyNumber(HDEVINFO set,SP_DEVINFO_DATA& device,const DEVPROPKEY& key,int& number,bool allowBoolean=false) {
    std::array<BYTE,16> value{};
    DEVPROPTYPE type=0;
    DWORD needed=0;
    if (!SetupDiGetDevicePropertyW(set,&device,&key,&type,value.data(),static_cast<DWORD>(value.size()),&needed,0)) return false;
    switch (type) {
    case DEVPROP_TYPE_BYTE: number=value[0];return true;
    case DEVPROP_TYPE_BOOLEAN:if(!allowBoolean)return false;number=value[0]!=0;return true;
    case DEVPROP_TYPE_UINT16:number=*reinterpret_cast<USHORT*>(value.data());return true;
    case DEVPROP_TYPE_UINT32:number=static_cast<int>(*reinterpret_cast<DWORD*>(value.data()));return true;
    default:return false;
    }
}

std::wstring Container(HDEVINFO set,SP_DEVINFO_DATA& device,const std::wstring& fallback) {
    GUID guid{};DEVPROPTYPE type=0;
    if (SetupDiGetDevicePropertyW(set,&device,&DEVPKEY_Device_ContainerId,&type,
        reinterpret_cast<BYTE*>(&guid),sizeof(guid),nullptr,0) && type==DEVPROP_TYPE_GUID && !IsEqualGUID(guid,GUID{})) {
        wchar_t text[40]{};StringFromGUID2(guid,text,40);return text;
    }
    return fallback;
}

template<class Operation> bool Completed(Operation& operation,HANDLE stop,DWORD budget=900) {
    const auto started=GetTickCount64();
    while (operation.Status()==AsyncStatus::Started) {
        if (WaitForSingleObject(stop,10)==WAIT_OBJECT_0 || GetTickCount64()-started>=budget) {
            operation.Cancel();return false;
        }
    }
    return operation.Status()==AsyncStatus::Completed;
}

int GattBattery(BluetoothLEDevice const& device,HANDLE stop) {
    auto request=device.GetGattServicesForUuidAsync(GattServiceUuids::Battery(),BluetoothCacheMode::Uncached);
    if (!Completed(request,stop,700)) return -1;
    const auto services=request.GetResults();
    if (services.Status()!=GattCommunicationStatus::Success) return -1;
    for (const auto& service:services.Services()) {
        auto characteristicRequest=service.GetCharacteristicsForUuidAsync(GattCharacteristicUuids::BatteryLevel(),BluetoothCacheMode::Uncached);
        if (!Completed(characteristicRequest,stop,500)) continue;
        const auto characteristics=characteristicRequest.GetResults();
        if (characteristics.Status()!=GattCommunicationStatus::Success) continue;
        for (const auto& characteristic:characteristics.Characteristics()) {
            auto read=characteristic.ReadValueAsync(BluetoothCacheMode::Uncached);
            if (!Completed(read,stop,500)) continue;
            const auto value=read.GetResults();
            if (value.Status()==GattCommunicationStatus::Success && value.Value().Length()) {
                const auto reader=winrt::Windows::Storage::Streams::DataReader::FromBuffer(value.Value());
                const int level=reader.ReadByte();
                if (level<=100) return level;
            }
        }
    }
    return -1;
}

struct BluetoothCandidate {
    BatteryDevice device;
    std::wstring mac;
    bool le=false,classic=false,connected=false,hasConnection=false,rootName=false;
};

void ReadBluetooth(BluetoothCandidate& candidate,HANDLE stop,bool winrtReady) {
    if (!winrtReady) return;
    bool connected=false;
    int queried=0;
    const int required=static_cast<int>(candidate.le)+static_cast<int>(candidate.classic);
    for (bool le : {true,false}) {
        if (!(le ? candidate.le : candidate.classic)) continue;
        try {
            const auto address=std::stoull(candidate.mac,nullptr,16);
            if (le) {
            auto operation=BluetoothLEDevice::FromBluetoothAddressAsync(address);
            if (!Completed(operation,stop)) continue;
            const auto device=operation.GetResults();
            if (!device) continue;
            const bool linked=device.ConnectionStatus()==BluetoothConnectionStatus::Connected;
            connected=connected || linked;++queried;
            if (!device.Name().empty()) candidate.device.name=device.Name().c_str();
            const auto kind=ClassKind(device.Appearance().RawValue(),true);
            if (kind!=BatteryKind::Bluetooth) candidate.device.kind=kind;
            if (linked && candidate.device.percent<0) candidate.device.percent=GattBattery(device,stop);
            device.Close();
            } else {
            auto operation=BluetoothDevice::FromBluetoothAddressAsync(address);
            if (!Completed(operation,stop)) continue;
            const auto device=operation.GetResults();
            if (!device) continue;
            connected=connected || device.ConnectionStatus()==BluetoothConnectionStatus::Connected;++queried;
            if (!device.Name().empty()) candidate.device.name=device.Name().c_str();
            const auto kind=ClassKind(device.ClassOfDevice().RawValue(),false);
            if (kind!=BatteryKind::Bluetooth) candidate.device.kind=kind;
            device.Close();
            }
        } catch (const winrt::hresult_error&) {}
    }
    if (connected || queried==required) {
        candidate.hasConnection=true;candidate.connected=connected;
    }
}

bool AddGameControllers(std::vector<BatteryDevice>& output) {
    bool standardGamepad=false;
    using namespace winrt::Windows::Gaming::Input;
    using winrt::Windows::System::Power::BatteryStatus;
    try {
        for (const auto& controller:RawGameController::RawGameControllers()) {
            BatteryDevice item;
            item.id=L"wgi:"+std::wstring(controller.NonRoamableId().c_str());
            item.name=controller.DisplayName().c_str();
            if (item.name.empty()) item.name=L"Game controller";
            item.kind=BatteryKind::Gamepad;
            item.source=L"Windows.Gaming.Input";
            const auto battery=controller.try_as<IGameControllerBatteryInfo>();
            if (battery) {
                const auto report=battery.TryGetBatteryReport();
                if (report) {
                    if(report.Status()==BatteryStatus::NotPresent)continue;
                    item.charging=report.Status()==BatteryStatus::Charging;
                    const auto remaining=report.RemainingCapacityInMilliwattHours();
                    const auto full=report.FullChargeCapacityInMilliwattHours();
                    if (remaining && full && remaining.Value()>=0 && full.Value()>0)
                        item.percent=static_cast<int>(std::clamp(100ll*remaining.Value()/full.Value(),0ll,100ll));
                }
            }
            if (!controller.IsWireless() && item.percent<0) continue;
            const auto mac=Mac(controller.NonRoamableId().c_str());
            if (!mac.empty()) item.id=L"bt:"+mac;
            if(Gamepad::FromGameController(controller))standardGamepad=true;
            output.push_back(std::move(item));
        }
    } catch (const winrt::hresult_error&) {}
    return standardGamepad;
}

void AddXInput(std::vector<BatteryDevice>& output) {
    HMODULE dll=LoadLibraryExW(L"xinput1_4.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) dll=LoadLibraryExW(L"xinput1_3.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    const auto query=reinterpret_cast<DWORD(WINAPI*)(DWORD,BYTE,XINPUT_BATTERY_INFORMATION*)>(GetProcAddress(dll,"XInputGetBatteryInformation"));
    std::vector<BatteryDevice> found;
    if (query) for (DWORD slot=0;slot<XUSER_MAX_COUNT;++slot) {
        XINPUT_BATTERY_INFORMATION battery{};
        if (query(slot,BATTERY_DEVTYPE_GAMEPAD,&battery)!=ERROR_SUCCESS ||
            battery.BatteryType==BATTERY_TYPE_DISCONNECTED || battery.BatteryType==BATTERY_TYPE_WIRED) continue;
        BatteryDevice device;
        device.id=L"xinput:"+std::to_wstring(slot);
        device.name=L"Xbox Controller "+std::to_wstring(slot+1);
        device.kind=BatteryKind::Gamepad;device.source=L"XInput";device.approximate=true;
        if (battery.BatteryType!=BATTERY_TYPE_UNKNOWN) switch (battery.BatteryLevel) {
        case BATTERY_LEVEL_EMPTY:device.percent=0;device.lowSignal=true;break;
        case BATTERY_LEVEL_LOW:device.percent=15;device.lowSignal=true;break;
        case BATTERY_LEVEL_MEDIUM:device.percent=50;break;
        case BATTERY_LEVEL_FULL:device.percent=100;break;
        }
        found.push_back(std::move(device));
    }
    FreeLibrary(dll);
    output.insert(output.end(),found.begin(),found.end());
}


}

std::vector<BatteryDevice> ScanBatteryDevices(HANDLE stop) {
    std::vector<BatteryDevice> result;
    std::map<std::wstring,BluetoothCandidate> bluetooth;
    std::map<std::wstring,std::wstring> bluetoothContainers;
    bool androidPresent=false;
    const auto set=SetupDiGetClassDevsW(nullptr,nullptr,nullptr,DIGCF_ALLCLASSES|DIGCF_PRESENT);
    if (set!=INVALID_HANDLE_VALUE) {
        for (DWORD index=0;WaitForSingleObject(stop,0)!=WAIT_OBJECT_0;++index) {
            SP_DEVINFO_DATA data{sizeof(data)};
            if (!SetupDiEnumDeviceInfo(set,index,&data)) break;
            wchar_t instance[1024]{};
            if (!SetupDiGetDeviceInstanceIdW(set,&data,instance,1024,nullptr)) continue;
            const std::wstring id(instance);
            const auto lower=Lower(id);
            const bool bt=lower.rfind(L"bthenum\\",0)==0 || lower.rfind(L"bthle\\",0)==0 || lower.rfind(L"bthledevice\\",0)==0;
            auto name=PropertyText(set,data,DEVPKEY_Device_FriendlyName);
            if (name.empty()) name=PropertyText(set,data,DEVPKEY_Device_BusReportedDeviceDesc);
            if (name.empty()) name=PropertyText(set,data,DEVPKEY_Device_DeviceDesc);
            int battery=-1,connection=0;
            const bool hasBattery=PropertyNumber(set,data,kBluetoothBattery,battery) && battery>=0 && battery<=100;
            if (bt) {
                const auto mac=ParentAddress(data.DevInst,id,true);
                if (mac.empty()) continue;
                auto& candidate=bluetooth[mac];candidate.mac=mac;
                bluetoothContainers[Container(set,data,id)]=mac;
                candidate.device.address=mac;
                candidate.device.id=L"bt:"+mac;candidate.device.source=L"Bluetooth / Windows PnP";
                candidate.le=candidate.le || lower.rfind(L"bthle",0)==0;
                candidate.classic=candidate.classic || lower.rfind(L"bthenum",0)==0;
                const bool root=lower.find(L"\\dev_")!=lower.npos;
                if (!name.empty() && (root || candidate.device.name.empty() || !candidate.rootName)) {
                    candidate.device.name=name;candidate.rootName=root;
                }
                if (hasBattery) candidate.device.percent=battery;
                if (PropertyNumber(set,data,kConnected,connection,true)) {
                    candidate.hasConnection=true;candidate.connected=candidate.connected || connection!=0;
                }
                if(IsEqualGUID(data.ClassGuid,GUID_DEVCLASS_KEYBOARD))candidate.device.kind=BatteryKind::Keyboard;
                else if(IsEqualGUID(data.ClassGuid,GUID_DEVCLASS_MOUSE))candidate.device.kind=BatteryKind::Mouse;
            } else if(lower.rfind(L"usb\\",0)==0&&AndroidInterface(set,data)&&device_identity::PhysicalTransport(data.DevInst)!=device_identity::Transport::Unknown){
                androidPresent=true;
                const auto serial=ParentAddress(data.DevInst,id,false);
                BatteryDevice phone;phone.id=serial.empty()?L"pnp:"+Container(set,data,id):L"mobile:"+serial;phone.name=name.empty()?L"Android device":name;
                phone.source=L"Windows PnP";phone.kind=BatteryKind::Phone;phone.percent=hasBattery?battery:-1;result.push_back(std::move(phone));
            } else if (hasBattery && !name.empty()&&device_identity::PhysicalTransport(data.DevInst)!=device_identity::Transport::Unknown) {
                const auto kind=IsEqualGUID(data.ClassGuid,GUID_DEVCLASS_KEYBOARD)?BatteryKind::Keyboard:IsEqualGUID(data.ClassGuid,GUID_DEVCLASS_MOUSE)?BatteryKind::Mouse:BatteryKind::Unknown;
                auto identity=L"pnp:"+Container(set,data,id);
                if(lower.rfind(L"hid\\",0)==0){identity=L"hid:"+Container(set,data,id);if(kind==BatteryKind::Keyboard)identity+=L":keyboard";else if(kind==BatteryKind::Mouse)identity+=L":mouse";}
                result.push_back({identity,name,L"Windows PnP",battery,false,false,false,kind});
            }
        }
        SetupDiDestroyDeviceInfoList(set);
    } else throw std::runtime_error("Windows device enumeration failed");
    bool winrtReady=false;
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded);winrtReady=true; }
    catch (const winrt::hresult_error&) {}
    for (auto& entry:bluetooth) {
        if (WaitForSingleObject(stop,0)==WAIT_OBJECT_0) break;
        auto& candidate=entry.second;
        ReadBluetooth(candidate,stop,winrtReady);
        if (candidate.hasConnection && candidate.connected && !candidate.device.name.empty()) result.push_back(std::move(candidate.device));
    }
    if(WaitForSingleObject(stop,0)!=WAIT_OBJECT_0){
        auto hid=ScanHidBatteries(stop);
        for(auto& device:hid){
            auto container=device.id.substr(4);
            if(const auto suffix=container.find(L":keyboard");suffix!=container.npos)container.resize(suffix);
            if(const auto suffix=container.find(L":mouse");suffix!=container.npos)container.resize(suffix);
            const auto found=bluetoothContainers.find(container);
            if(found!=bluetoothContainers.end()){const auto candidate=bluetooth.find(found->second);if(candidate==bluetooth.end()||!candidate->second.hasConnection||!candidate->second.connected)continue;
                device.id=L"bt:"+found->second;device.address=found->second;if(!candidate->second.device.name.empty())device.name=candidate->second.device.name;}
            result.push_back(std::move(device));
        }
        auto mobile=ScanMobileBatteries(stop,androidPresent);result.insert(result.end(),mobile.begin(),mobile.end());
    }
    bool gamepadProvider=false;if (winrtReady && WaitForSingleObject(stop,0)!=WAIT_OBJECT_0)gamepadProvider=AddGameControllers(result);
    if(!gamepadProvider)AddXInput(result);
    MergeBatteryDevices(result);
    for(auto& device:result)if(!device.readAt)device.readAt=GetTickCount64();
    if (winrtReady) winrt::uninit_apartment();
    return result;
}

struct BatteryMonitor::Implementation {
    HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    HANDLE refresh=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE cancel=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    mutable std::mutex mutex;
    std::thread worker;
    BatterySnapshot snapshot;
    BatteryOptions options;
    unsigned long long generation=0;
    HWND window=nullptr;UINT message=0;
    ~Implementation() {
        if (stop) CloseHandle(stop);
        if (refresh) CloseHandle(refresh);
        if (cancel) CloseHandle(cancel);
    }
};

BatteryMonitor::BatteryMonitor():impl_(new Implementation) {}
BatteryMonitor::~BatteryMonitor() { Stop(); }
void BatteryMonitor::Start(HWND window,UINT message) {
    if (impl_->worker.joinable() || !impl_->stop || !impl_->refresh || !impl_->cancel) return;
    ResetEvent(impl_->stop);
    ResetEvent(impl_->refresh);
    impl_->window=window;impl_->message=message;
    impl_->worker=std::thread([this] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        BatteryHistory history;const auto directory=BatteryDataDirectory();const auto historyPath=directory.empty()?L"":directory+L"\\battery-history.json";
        if(!historyPath.empty())history.Load(historyPath);
        auto now=[](){FILETIME ft{};GetSystemTimeAsFileTime(&ft);ULARGE_INTEGER n{};n.LowPart=ft.dwLowDateTime;n.HighPart=ft.dwHighDateTime;return n.QuadPart/10000000.0;};
        HANDLE waits[]={impl_->stop,impl_->refresh};
        BatteryOptions options;
        do {
            unsigned long long generation;
            {std::lock_guard lock(impl_->mutex);generation=impl_->generation;options=impl_->options;ResetEvent(impl_->cancel);}
            if(WaitForSingleObject(impl_->stop,0)==WAIT_OBJECT_0)break;
            if(options.paused)continue;
            try {
                auto devices=ScanBatteryDevices(impl_->cancel);
                {
                    std::lock_guard<std::mutex> lock(impl_->mutex);
                    if(generation!=impl_->generation || WaitForSingleObject(impl_->stop,0)==WAIT_OBJECT_0)continue;
                    if(options.history){history.Observe(devices,now());for(auto& d:devices)d.secondsLeft=history.SecondsLeft(d);
                        if(!historyPath.empty())history.Save(historyPath,now());}
                    impl_->snapshot.devices=std::move(devices);
                    impl_->snapshot.scanning=false;
                    impl_->snapshot.completedAt=GetTickCount64();
                    impl_->snapshot.error.clear();impl_->snapshot.generation=generation;
                }
                PostMessageW(impl_->window,impl_->message,0,0);
            } catch (...) {
                std::lock_guard<std::mutex> lock(impl_->mutex);
                if(generation!=impl_->generation)continue;
                impl_->snapshot.scanning=false;
                impl_->snapshot.error=L"Device scan failed";
                PostMessageW(impl_->window,impl_->message,0,0);
            }
        } while (WaitForMultipleObjects(2,waits,FALSE,options.paused?INFINITE:static_cast<DWORD>(std::clamp(options.refreshSeconds,5,600)*1000))!=WAIT_OBJECT_0);
        if(options.history&&!historyPath.empty())history.Save(historyPath,now(),true);
        winrt::uninit_apartment();
    });
}
void BatteryMonitor::Stop() {
    if (impl_->stop) SetEvent(impl_->stop);
    if (impl_->cancel) SetEvent(impl_->cancel);
    if (impl_->worker.joinable()) impl_->worker.join();
}
void BatteryMonitor::Refresh() { if (impl_->refresh) SetEvent(impl_->refresh); }
void BatteryMonitor::Configure(const BatteryOptions& options) {
    {std::lock_guard lock(impl_->mutex);if(impl_->options==options)return;impl_->options=options;++impl_->generation;SetEvent(impl_->cancel);}
    SetEvent(impl_->refresh);
}
BatterySnapshot BatteryMonitor::Snapshot() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->snapshot;
}
}
