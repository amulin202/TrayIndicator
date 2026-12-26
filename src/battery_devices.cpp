#define NOMINMAX
#define INITGUID
#include "battery.h"
#include "com_support.h"
#include "device_identity.h"
#include "text_util.h"
#include <bluetoothapis.h>
#include <cfgmgr32.h>
#include <devguid.h>
#include <devpkey.h>
#include <setupapi.h>
#include <xinput.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.Power.h>
#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "bthprops.lib")

namespace indicator {
namespace {
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Foundation;

const DEVPROPKEY kBluetoothBattery = {{0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};
const DEVPROPKEY kConnected = {{0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};
const winrt::guid kBatteryLevelStatusUuid{0x00002bed, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};

std::wstring Mac(const std::wstring& value) {
    const auto text = ToUpper(value);
    const auto start = text.find(L"DEV_");
    if (start != std::wstring::npos && text.size() >= start + 16) {
        auto candidate = text.substr(start + 4, 12);
        if (std::all_of(candidate.begin(), candidate.end(), [](wchar_t c) { return iswxdigit(c) != 0; }))
            return candidate;
    }
    std::wstring flat;
    for (auto c : text) if (c != L':' && c != L'-') flat += c;
    return flat.size() == 12 && std::all_of(flat.begin(), flat.end(), [](wchar_t c) { return iswxdigit(c) != 0; })
        ? flat : L"";
}

std::wstring ParentAddress(DEVINST node, std::wstring id, bool bluetooth) {
    for (int depth = 0; depth < 12; ++depth) {
        if (bluetooth) {
            auto address = Mac(id);
            if (!address.empty()) return address;
        } else if (ToLower(id).rfind(L"usb\\", 0) == 0 && ToLower(id).find(L"&mi_") == id.npos) {
            auto split = id.find_last_of(L'\\');
            auto serial = id.substr(split + 1);
            if (!serial.empty() && serial.find(L'&') == serial.npos) return ToLower(serial);
        }
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
        wchar_t text[1024]{};
        if (CM_Get_Device_IDW(node, text, 1024, 0) != CR_SUCCESS) break;
        id = text;
    }
    return {};
}

bool HasStartedChild(DEVINST inst) {
    DEVINST child = 0;
    if (CM_Get_Child(&child, inst, 0) != CR_SUCCESS) return false;
    while (child != 0) {
        ULONG st = 0, prob = 0;
        if (CM_Get_DevNode_Status(&st, &prob, child, 0) == CR_SUCCESS && (st & DN_STARTED)) return true;
        if (CM_Get_Sibling(&child, child, 0) != CR_SUCCESS) break;
    }
    return false;
}

bool AndroidInterface(HDEVINFO set, SP_DEVINFO_DATA& device) {
    std::array<wchar_t, 2048> list{};
    DEVPROPTYPE type = 0;
    if (!SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_CompatibleIds, &type,
                                   reinterpret_cast<BYTE*>(list.data()), sizeof(list), nullptr, 0) ||
        type != DEVPROP_TYPE_STRING_LIST) return false;
    list.back() = 0;
    for (const wchar_t* entry = list.data(); entry < list.data() + list.size() && *entry; entry += wcslen(entry) + 1) {
        if (ToLower(entry).find(L"class_ff&subclass_42&prot_01") != std::wstring::npos) return true;
    }
    return false;
}

BatteryKind ClassKind(unsigned raw, bool le) {
    if (le) {
        const auto category = raw >> 6, sub = raw & 63;
        if (category == 15) {
            if (sub == 1) return BatteryKind::Keyboard;
            if (sub == 2) return BatteryKind::Mouse;
            if (sub == 3 || sub == 4) return BatteryKind::Gamepad;
        }
        if (category == 37) return BatteryKind::Headset;
    } else {
        const auto major = (raw >> 8) & 31, minor = (raw >> 2) & 63;
        if (major == 4 && (minor == 1 || minor == 2 || minor == 6)) return BatteryKind::Headset;
        if (major == 5) {
            if ((minor & 15) == 1 || (minor & 15) == 2) return BatteryKind::Gamepad;
            if ((minor >> 4) == 1 || (minor >> 4) == 3) return BatteryKind::Keyboard;
            if ((minor >> 4) == 2) return BatteryKind::Mouse;
        }
    }
    return BatteryKind::Bluetooth;
}

std::wstring PropertyText(HDEVINFO set, SP_DEVINFO_DATA& device, const DEVPROPKEY& key) {
    std::array<wchar_t, 1024> value{};
    DEVPROPTYPE type = 0;
    DWORD needed = 0;
    if (!SetupDiGetDevicePropertyW(set, &device, &key, &type, reinterpret_cast<BYTE*>(value.data()),
                                   static_cast<DWORD>(sizeof(value)), &needed, 0)) return {};
    if (type != DEVPROP_TYPE_STRING) return {};
    value.back() = 0;
    return value.data();
}

bool PropertyNumber(HDEVINFO set, SP_DEVINFO_DATA& device, const DEVPROPKEY& key, int& number, bool allowBoolean = false) {
    std::array<BYTE, 16> value{};
    DEVPROPTYPE type = 0;
    DWORD needed = 0;
    if (!SetupDiGetDevicePropertyW(set, &device, &key, &type, value.data(),
                                   static_cast<DWORD>(value.size()), &needed, 0)) return false;
    switch (type) {
    case DEVPROP_TYPE_BYTE: number = value[0]; return true;
    case DEVPROP_TYPE_BOOLEAN: if (!allowBoolean) return false; number = value[0] != 0; return true;
    case DEVPROP_TYPE_UINT16: number = *reinterpret_cast<USHORT*>(value.data()); return true;
    case DEVPROP_TYPE_UINT32: number = static_cast<int>(*reinterpret_cast<DWORD*>(value.data())); return true;
    default: return false;
    }
}

std::wstring Container(HDEVINFO set, SP_DEVINFO_DATA& device, const std::wstring& fallback) {
    GUID guid{};
    DEVPROPTYPE type = 0;
    if (SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_ContainerId, &type,
                                  reinterpret_cast<BYTE*>(&guid), sizeof(guid), nullptr, 0) &&
        type == DEVPROP_TYPE_GUID && !IsEqualGUID(guid, GUID{})) {
        wchar_t text[40]{};
        StringFromGUID2(guid, text, 40);
        return text;
    }
    return fallback;
}

// Event-driven wait with zero polling spin.
template <class Operation>
bool Completed(Operation& operation, HANDLE stop, DWORD budget = 900) {
    if (operation.Status() == AsyncStatus::Completed) return true;
    if (operation.Status() != AsyncStatus::Started) return false;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!done) return false;
    try {
        operation.Completed([done](auto const&, auto const&) { SetEvent(done); });
    } catch (...) {
        CloseHandle(done);
        return operation.Status() == AsyncStatus::Completed;
    }
    HANDLE waits[] = {stop, done};
    const DWORD waited = WaitForMultipleObjects(2, waits, FALSE, budget);
    CloseHandle(done);
    if (waited != WAIT_OBJECT_0 + 1) {
        try { operation.Cancel(); } catch (...) {}
        return false;
    }
    return operation.Status() == AsyncStatus::Completed;
}

std::wstring ClassifyCharacteristic(GattCharacteristic const& ch) {
    std::wstring label;
    try {
        label = ch.UserDescription().c_str();
        const auto formats = ch.PresentationFormats();
        if (formats.Size() == 1) {
            const auto fmt = formats.GetAt(0);
            return ClassifyGattComponent(label, fmt.Namespace(), fmt.Description());
        }
    } catch (...) {
    }
    return ClassifyGattComponent(label);
}

// Reads all standard BLE Battery Service instances (0x180F): both legacy 0x2A19
// Battery Level and BAS 1.1 0x2BED Battery Level Status. Uses Cached discovery
// and Uncached reads for reliability and low latency.
void ReadGattBattery(BluetoothLEDevice const& device, HANDLE stop, BatteryDevice& target) {
    auto request = device.GetGattServicesForUuidAsync(GattServiceUuids::Battery(), BluetoothCacheMode::Cached);
    if (!Completed(request, stop, 1200)) return;
    const auto services = request.GetResults();
    if (services.Status() != GattCommunicationStatus::Success) return;

    struct PartReading { std::wstring kind; int percent; bool charging; };
    std::vector<PartReading> readings;

    for (const auto& service : services.Services()) {
        if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) break;
        auto charsReq = service.GetCharacteristicsAsync(BluetoothCacheMode::Cached);
        if (!Completed(charsReq, stop, 800)) { service.Close(); continue; }
        const auto charsRes = charsReq.GetResults();
        if (charsRes.Status() != GattCommunicationStatus::Success) { service.Close(); continue; }

        const size_t beforeCount = readings.size();
        std::wstring serviceKind;
        int levelChars = 0;
        GattCharacteristic statusChar{nullptr};

        for (const auto& ch : charsRes.Characteristics()) {
            if (ch.Uuid() == GattCharacteristicUuids::BatteryLevel()) {
                ++levelChars;
                serviceKind = ClassifyCharacteristic(ch);
                auto read = ch.ReadValueAsync(BluetoothCacheMode::Uncached);
                if (!Completed(read, stop, 700)) continue;
                const auto val = read.GetResults();
                if (val.Status() == GattCommunicationStatus::Success && val.Value().Length() >= 1) {
                    const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(val.Value());
                    const int level = reader.ReadByte();
                    if (level <= 100) readings.push_back({serviceKind, level, false});
                }
            } else if (ch.Uuid() == kBatteryLevelStatusUuid) {
                statusChar = ch;
            }
        }
        if (readings.size() == beforeCount && statusChar) {
            if (levelChars > 1) serviceKind.clear();
            auto read = statusChar.ReadValueAsync(BluetoothCacheMode::Uncached);
            if (Completed(read, stop, 700)) {
                const auto val = read.GetResults();
                if (val.Status() == GattCommunicationStatus::Success && val.Value().Length() >= 4) {
                    const uint32_t len = std::min<uint32_t>(val.Value().Length(), 7u);
                    std::array<BYTE, 7> raw{};
                    const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(val.Value());
                    reader.ReadBytes(winrt::array_view<uint8_t>(raw.data(), raw.data() + len));
                    int pct = -1, charging = -1;
                    USHORT id = 0;
                    bool hasId = false;
                    if (ParseGattLevelStatus(raw.data(), len, pct, id, hasId, charging)) {
                        if (serviceKind.empty() && hasId) serviceKind = ClassifyGattComponent(L"", 1, id);
                        if (serviceKind.empty()) serviceKind = ClassifyCharacteristic(statusChar);
                        readings.push_back({serviceKind, pct, charging == 1});
                    }
                }
            }
        }
        service.Close();
    }

    if (readings.empty()) return;
    int lowest = 101;
    bool anyCharging = false;
    for (const auto& r : readings) {
        lowest = std::min(lowest, r.percent);
        anyCharging = anyCharging || r.charging;
    }
    if (lowest <= 100) target.percent = lowest;
    target.charging = target.charging || anyCharging;

    // Populate components only when every reading has a distinct known label.
    std::map<std::wstring, BatteryComponent> labeled;
    bool allLabeled = readings.size() >= 2;
    for (const auto& r : readings) {
        if (r.kind.empty() || labeled.contains(r.kind)) { allLabeled = false; break; }
        labeled.emplace(r.kind, BatteryComponent{r.kind, r.percent, r.charging});
    }
    if (allLabeled) {
        target.components.clear();
        for (const wchar_t* order : {L"left", L"right", L"case"}) {
            if (auto it = labeled.find(order); it != labeled.end()) target.components.push_back(it->second);
        }
    }
}

struct BluetoothCandidate {
    BatteryDevice device;
    std::wstring mac;
    bool le = false, classic = false, connected = false, hasConnection = false, rootName = false;
    bool started = false;
};

void ReadBluetooth(BluetoothCandidate& candidate, HANDLE stop, bool winrtReady) {
    if (!winrtReady) return;
    bool connected = false;
    int queried = 0;
    const int required = static_cast<int>(candidate.le) + static_cast<int>(candidate.classic);
    for (bool le : {true, false}) {
        if (!(le ? candidate.le : candidate.classic)) continue;
        try {
            const auto address = std::stoull(candidate.mac, nullptr, 16);
            if (le) {
                auto operation = BluetoothLEDevice::FromBluetoothAddressAsync(address);
                if (!Completed(operation, stop, 1000)) continue;
                const auto device = operation.GetResults();
                if (!device) continue;
                const bool linked = device.ConnectionStatus() == BluetoothConnectionStatus::Connected;
                connected = connected || linked;
                ++queried;
                if (!device.Name().empty()) candidate.device.name = device.Name().c_str();
                const auto kind = ClassKind(device.Appearance().RawValue(), true);
                if (kind != BatteryKind::Bluetooth) candidate.device.kind = kind;
                if (linked && (candidate.device.percent < 0 || candidate.device.components.empty())) {
                    ReadGattBattery(device, stop, candidate.device);
                }
                device.Close();
            } else {
                auto operation = BluetoothDevice::FromBluetoothAddressAsync(address);
                if (!Completed(operation, stop, 900)) continue;
                const auto device = operation.GetResults();
                if (!device) continue;
                connected = connected || device.ConnectionStatus() == BluetoothConnectionStatus::Connected;
                ++queried;
                if (!device.Name().empty()) candidate.device.name = device.Name().c_str();
                const auto kind = ClassKind(device.ClassOfDevice().RawValue(), false);
                if (kind != BatteryKind::Bluetooth) candidate.device.kind = kind;
                device.Close();
            }
        } catch (const winrt::hresult_error&) {
        }
    }
    if (connected || queried == required) {
        candidate.hasConnection = true;
        candidate.connected = connected;
    }
}

bool AddGameControllers(std::vector<BatteryDevice>& output) {
    bool standardGamepad = false;
    using namespace winrt::Windows::Gaming::Input;
    using winrt::Windows::System::Power::BatteryStatus;
    try {
        for (const auto& controller : RawGameController::RawGameControllers()) {
            BatteryDevice item;
            item.id = L"wgi:" + std::wstring(controller.NonRoamableId().c_str());
            item.name = controller.DisplayName().c_str();
            if (item.name.empty()) item.name = L"Game controller";
            item.kind = BatteryKind::Gamepad;
            item.source = L"Windows.Gaming.Input";
            const auto battery = controller.try_as<IGameControllerBatteryInfo>();
            if (battery) {
                const auto report = battery.TryGetBatteryReport();
                if (report) {
                    if (report.Status() == BatteryStatus::NotPresent) continue;
                    item.charging = report.Status() == BatteryStatus::Charging;
                    const auto remaining = report.RemainingCapacityInMilliwattHours();
                    const auto full = report.FullChargeCapacityInMilliwattHours();
                    if (remaining && full && remaining.Value() >= 0 && full.Value() > 0)
                        item.percent = static_cast<int>(std::clamp(100ll * remaining.Value() / full.Value(), 0ll, 100ll));
                }
            }
            if (!controller.IsWireless() && item.percent < 0) continue;
            const auto mac = Mac(controller.NonRoamableId().c_str());
            if (!mac.empty()) item.id = L"bt:" + mac;
            if (Gamepad::FromGameController(controller)) standardGamepad = true;
            output.push_back(std::move(item));
        }
    } catch (const winrt::hresult_error&) {
    }
    return standardGamepad;
}

void AddXInput(std::vector<BatteryDevice>& output) {
    HMODULE dll = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) dll = LoadLibraryExW(L"xinput1_3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    const auto query = reinterpret_cast<DWORD(WINAPI*)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*)>(
        GetProcAddress(dll, "XInputGetBatteryInformation"));
    if (query) {
        for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
            XINPUT_BATTERY_INFORMATION battery{};
            if (query(slot, BATTERY_DEVTYPE_GAMEPAD, &battery) != ERROR_SUCCESS ||
                battery.BatteryType == BATTERY_TYPE_DISCONNECTED ||
                battery.BatteryType == BATTERY_TYPE_WIRED) continue;
            BatteryDevice device;
            device.id = L"xinput:" + std::to_wstring(slot);
            device.name = L"Xbox Controller " + std::to_wstring(slot + 1);
            device.kind = BatteryKind::Gamepad;
            device.source = L"XInput";
            device.approximate = true;
            if (battery.BatteryType != BATTERY_TYPE_UNKNOWN) {
                switch (battery.BatteryLevel) {
                case BATTERY_LEVEL_EMPTY: device.percent = 0; device.lowSignal = true; break;
                case BATTERY_LEVEL_LOW: device.percent = 15; device.lowSignal = true; break;
                case BATTERY_LEVEL_MEDIUM: device.percent = 50; break;
                case BATTERY_LEVEL_FULL: device.percent = 100; break;
                }
            }
            output.push_back(std::move(device));
        }
    }
    FreeLibrary(dll);
}

void AddSystemBattery(std::vector<BatteryDevice>& output) {
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps) || sps.BatteryFlag == 128 || sps.BatteryFlag == 255 ||
        sps.BatteryLifePercent > 100) return;
    BatteryDevice sys;
    sys.id = L"sys:battery";
    sys.name = L"System Battery";
    sys.source = L"System";
    sys.kind = BatteryKind::Portable;
    sys.percent = sps.BatteryLifePercent;
    sys.charging = (sps.ACLineStatus == 1) || ((sps.BatteryFlag & 8) != 0);
    if (!sys.charging && sps.BatteryLifeTime != BATTERY_LIFE_UNKNOWN && sps.BatteryLifeTime > 0) {
        sys.secondsLeft = static_cast<double>(sps.BatteryLifeTime);
    }
    sys.readAt = GetTickCount64();
    output.push_back(std::move(sys));
}

std::set<std::wstring> QueryDisconnectedClassicMacs() {
    std::set<std::wstring> offline;
    BLUETOOTH_DEVICE_SEARCH_PARAMS sp{sizeof(sp), TRUE, TRUE, FALSE, TRUE, FALSE};
    BLUETOOTH_DEVICE_INFO bdi{sizeof(bdi)};
    if (HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&sp, &bdi)) {
        do {
            if (!bdi.fConnected) {
                wchar_t mac[16]{};
                const BYTE* a = bdi.Address.rgBytes;
                swprintf_s(mac, L"%02X%02X%02X%02X%02X%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
                offline.emplace(mac);
            }
        } while (BluetoothFindNextDevice(hFind, &bdi));
        BluetoothFindDeviceClose(hFind);
    }
    return offline;
}
}

bool ParseGattLevelStatus(const BYTE* bytes, size_t length, int& percent,
                          USHORT& identifier, bool& hasIdentifier, int& chargingState) {
    percent = -1;
    identifier = 0;
    hasIdentifier = false;
    chargingState = -1;
    if (!bytes || length < 4) return false;
    constexpr BYTE kFlagId = 1, kFlagLevel = 2, kFlagAdditional = 4;
    if ((bytes[0] & kFlagLevel) == 0 || (bytes[1] & 1) == 0) return false;
    hasIdentifier = (bytes[0] & kFlagId) != 0;
    const size_t offset = hasIdentifier ? 5 : 3;
    const size_t required = offset + 1 + ((bytes[0] & kFlagAdditional) != 0 ? 1 : 0);
    if (length < required || bytes[offset] > 100) return false;
    if (hasIdentifier) identifier = static_cast<USHORT>(bytes[3] | (bytes[4] << 8));
    percent = bytes[offset];
    const unsigned chgBits = (bytes[1] >> 5) & 3u;
    chargingState = chgBits == 1 ? 1 : (chgBits == 2 || chgBits == 3) ? 0 : -1;
    return true;
}

std::wstring ClassifyGattComponent(const std::wstring& description, BYTE ns, USHORT code) {
    // Bluetooth SIG Assigned Numbers: GATT Namespace Descriptors (ns == 1).
    if (ns == 1) {
        if (code == 0x010D) return L"left";
        if (code == 0x010E) return L"right";
    }
    if (description.empty()) return {};
    const auto low = ToLower(description);
    if (low.find(L"left") != low.npos || low.find(L"左") != low.npos) return L"left";
    if (low.find(L"right") != low.npos || low.find(L"右") != low.npos) return L"right";
    if (low.find(L"case") != low.npos || low.find(L"box") != low.npos ||
        low.find(L"cradle") != low.npos || low.find(L"盒") != low.npos) return L"case";
    return {};
}

std::vector<BatteryDevice> ScanBatteryDevices(HANDLE stop, bool includeSystemBattery) {
    std::vector<BatteryDevice> result;
    if (includeSystemBattery) AddSystemBattery(result);

    const auto offlineClassicMacs = QueryDisconnectedClassicMacs();
    std::map<std::wstring, BluetoothCandidate> bluetooth;
    std::map<std::wstring, std::wstring> bluetoothContainers;
    bool androidPresent = false;

    const auto set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set != INVALID_HANDLE_VALUE) {
        for (DWORD index = 0; WaitForSingleObject(stop, 0) != WAIT_OBJECT_0; ++index) {
            SP_DEVINFO_DATA data{sizeof(data)};
            if (!SetupDiEnumDeviceInfo(set, index, &data)) break;
            wchar_t instance[1024]{};
            if (!SetupDiGetDeviceInstanceIdW(set, &data, instance, 1024, nullptr)) continue;
            const std::wstring id(instance);
            const auto lower = ToLower(id);
            const bool bt = lower.rfind(L"bthenum\\", 0) == 0 ||
                            lower.rfind(L"bthle\\", 0) == 0 ||
                            lower.rfind(L"bthledevice\\", 0) == 0;
            auto name = PropertyText(set, data, DEVPKEY_Device_FriendlyName);
            if (name.empty()) name = PropertyText(set, data, DEVPKEY_Device_BusReportedDeviceDesc);
            if (name.empty()) name = PropertyText(set, data, DEVPKEY_Device_DeviceDesc);
            int battery = -1, connection = 0;
            const bool hasBattery = PropertyNumber(set, data, kBluetoothBattery, battery) && battery >= 0 && battery <= 100;

            if (bt) {
                const auto mac = ParentAddress(data.DevInst, id, true);
                if (mac.empty()) continue;
                auto& candidate = bluetooth[mac];
                candidate.mac = mac;
                bluetoothContainers[Container(set, data, id)] = mac;
                candidate.device.address = mac;
                candidate.device.id = L"bt:" + mac;
                candidate.device.source = L"Bluetooth / Windows PnP";
                candidate.le = candidate.le || lower.rfind(L"bthle", 0) == 0;
                candidate.classic = candidate.classic || lower.rfind(L"bthenum", 0) == 0;
                const bool root = lower.find(L"\\dev_") != lower.npos;
                if (!name.empty() && (root || candidate.device.name.empty() || !candidate.rootName)) {
                    candidate.device.name = name;
                    candidate.rootName = root;
                }
                if (hasBattery) candidate.device.percent = battery;
                if (PropertyNumber(set, data, kConnected, connection, true)) {
                    candidate.hasConnection = true;
                    candidate.connected = candidate.connected || connection != 0;
                }
                ULONG devStatus = 0, devProb = 0;
                if (CM_Get_DevNode_Status(&devStatus, &devProb, data.DevInst, 0) == CR_SUCCESS &&
                    (devStatus & DN_STARTED)) {
                    if (lower.rfind(L"bthle\\dev_", 0) != 0 || HasStartedChild(data.DevInst)) {
                        candidate.started = true;
                    }
                }
                if (IsEqualGUID(data.ClassGuid, GUID_DEVCLASS_KEYBOARD)) candidate.device.kind = BatteryKind::Keyboard;
                else if (IsEqualGUID(data.ClassGuid, GUID_DEVCLASS_MOUSE)) candidate.device.kind = BatteryKind::Mouse;
            } else if (lower.rfind(L"usb\\", 0) == 0 && AndroidInterface(set, data) &&
                       device_identity::PhysicalTransport(data.DevInst) != device_identity::Transport::Unknown) {
                androidPresent = true;
                const auto serial = ParentAddress(data.DevInst, id, false);
                BatteryDevice phone;
                phone.id = serial.empty() ? L"pnp:" + Container(set, data, id) : L"mobile:" + serial;
                phone.name = name.empty() ? L"Android device" : name;
                phone.source = L"Windows PnP";
                phone.kind = BatteryKind::Phone;
                phone.percent = hasBattery ? battery : -1;
                result.push_back(std::move(phone));
            } else if (hasBattery && !name.empty() &&
                       device_identity::PhysicalTransport(data.DevInst) != device_identity::Transport::Unknown) {
                const auto kind = IsEqualGUID(data.ClassGuid, GUID_DEVCLASS_KEYBOARD) ? BatteryKind::Keyboard
                    : IsEqualGUID(data.ClassGuid, GUID_DEVCLASS_MOUSE) ? BatteryKind::Mouse : BatteryKind::Unknown;
                auto identity = L"pnp:" + Container(set, data, id);
                if (lower.rfind(L"hid\\", 0) == 0) {
                    identity = L"hid:" + Container(set, data, id);
                    if (kind == BatteryKind::Keyboard) identity += L":keyboard";
                    else if (kind == BatteryKind::Mouse) identity += L":mouse";
                }
                result.push_back({identity, name, L"Windows PnP", battery, false, false, false, kind});
            }
        }
        SetupDiDestroyDeviceInfoList(set);
    } else {
        throw std::runtime_error("Windows device enumeration failed");
    }

    bool winrtReady = false;
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); winrtReady = true; }
    catch (const winrt::hresult_error&) {}

    // Filter out clearly disconnected Bluetooth devices before initiating WinRT/GATT queries,
    // and run active Bluetooth queries concurrently (up to 4 at a time).
    std::vector<BluetoothCandidate*> activeBt;
    for (auto& [mac, candidate] : bluetooth) {
        if (candidate.hasConnection && !candidate.connected) continue;
        if (!candidate.hasConnection && !candidate.le && offlineClassicMacs.contains(mac)) continue;
        if (!candidate.hasConnection && candidate.le && !candidate.started && candidate.device.percent < 0) continue;
        activeBt.push_back(&candidate);
    }
    constexpr size_t kMaxParallel = 4;
    struct BtJob { BluetoothCandidate* cand; HANDLE stop; bool winrtReady; };
    for (size_t i = 0; i < activeBt.size() && WaitForSingleObject(stop, 0) != WAIT_OBJECT_0; i += kMaxParallel) {
        const size_t end = std::min(i + kMaxParallel, activeBt.size());
        if (end - i == 1) {
            ReadBluetooth(*activeBt[i], stop, winrtReady);
        } else {
            BtJob jobs[kMaxParallel]{};
            HANDLE threads[kMaxParallel]{};
            DWORD count = 0;
            for (size_t j = i; j < end; ++j) {
                jobs[count] = {activeBt[j], stop, winrtReady};
                threads[count] = CreateThread(nullptr, 0, [](LPVOID lp) -> DWORD {
                    auto* job = static_cast<BtJob*>(lp);
                    bool localInit = false;
                    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); localInit = true; }
                    catch (...) {}
                    ReadBluetooth(*job->cand, job->stop, job->winrtReady && localInit);
                    if (localInit) winrt::uninit_apartment();
                    return 0;
                }, &jobs[count], 0, nullptr);
                if (threads[count]) ++count;
                else ReadBluetooth(*activeBt[j], stop, winrtReady);
            }
            if (count > 0) {
                WaitForMultipleObjects(count, threads, TRUE, INFINITE);
                for (DWORD t = 0; t < count; ++t) CloseHandle(threads[t]);
            }
        }
        for (size_t j = i; j < end; ++j) {
            auto& candidate = *activeBt[j];
            if (candidate.hasConnection && candidate.connected && !candidate.device.name.empty()) {
                result.push_back(candidate.device);
            }
        }
    }

    if (WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) {
        auto hid = ScanHidBatteries(stop);
        for (auto& device : hid) {
            auto container = device.id.size() > 4 ? device.id.substr(4) : L"";
            if (const auto suffix = container.find(L":keyboard"); suffix != container.npos) container.resize(suffix);
            if (const auto suffix = container.find(L":mouse"); suffix != container.npos) container.resize(suffix);
            const auto found = bluetoothContainers.find(container);
            if (found != bluetoothContainers.end()) {
                const auto candidate = bluetooth.find(found->second);
                if (candidate == bluetooth.end() || !candidate->second.hasConnection || !candidate->second.connected)
                    continue;
                device.id = L"bt:" + found->second;
                device.address = found->second;
                if (!candidate->second.device.name.empty()) device.name = candidate->second.device.name;
            }
            result.push_back(std::move(device));
        }
        auto mobile = ScanMobileBatteries(stop, androidPresent);
        result.insert(result.end(), mobile.begin(), mobile.end());
    }
    bool gamepadProvider = false;
    if (winrtReady && WaitForSingleObject(stop, 0) != WAIT_OBJECT_0) gamepadProvider = AddGameControllers(result);
    if (!gamepadProvider) AddXInput(result);
    MergeBatteryDevices(result);
    for (auto& device : result) if (!device.readAt) device.readAt = GetTickCount64();
    if (winrtReady) winrt::uninit_apartment();
    return result;
}

struct MonitorLock {
    SRWLOCK& lock;
    explicit MonitorLock(SRWLOCK& l) : lock(l) { AcquireSRWLockExclusive(&lock); }
    ~MonitorLock() { ReleaseSRWLockExclusive(&lock); }
};

struct BatteryMonitor::Implementation {
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE refresh = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    mutable SRWLOCK lock = SRWLOCK_INIT;
    HANDLE worker = nullptr;
    BatterySnapshot snapshot;
    BatteryOptions options;
    std::map<std::wstring, BatteryDevice> lastKnown;
    unsigned long long generation = 0;
    HWND window = nullptr;
    UINT message = 0;
    ~Implementation() {
        if (worker) CloseHandle(worker);
        if (stop) CloseHandle(stop);
        if (refresh) CloseHandle(refresh);
        if (cancel) CloseHandle(cancel);
    }

    static DWORD WINAPI WorkerProc(LPVOID lp) {
        auto* impl = static_cast<Implementation*>(lp);
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        BatteryHistory history;
        const auto directory = BatteryDataDirectory();
        const auto historyPath = directory.empty() ? L"" : directory + L"\\battery-history.json";
        if (!historyPath.empty()) history.Load(historyPath);
        auto now = []() {
            FILETIME ft{};
            GetSystemTimeAsFileTime(&ft);
            ULARGE_INTEGER n{};
            n.LowPart = ft.dwLowDateTime;
            n.HighPart = ft.dwHighDateTime;
            return n.QuadPart / 10000000.0;
        };
        HANDLE waits[] = {impl->stop, impl->refresh};
        BatteryOptions options;
        do {
            unsigned long long generation;
            {
                MonitorLock guard(impl->lock);
                generation = impl->generation;
                options = impl->options;
                ResetEvent(impl->cancel);
            }
            if (WaitForSingleObject(impl->stop, 0) == WAIT_OBJECT_0) break;
            if (options.paused) continue;
            try {
                auto devices = ScanBatteryDevices(impl->cancel, options.includeSystemBattery);
                {
                    MonitorLock guard(impl->lock);
                    if (generation != impl->generation || WaitForSingleObject(impl->stop, 0) == WAIT_OBJECT_0)
                        continue;
                    if (options.history) {
                        history.Observe(devices, now());
                        for (auto& d : devices) {
                            if (d.secondsLeft < 0) d.secondsLeft = history.SecondsLeft(d);
                        }
                        if (!historyPath.empty()) history.Save(historyPath, now());
                    }
                    std::set<std::wstring> activeIds;
                    for (const auto& d : devices) {
                        activeIds.insert(d.id);
                        if (d.percent >= 0 && d.id != L"sys:battery") {
                            auto copy = d;
                            copy.disconnected = false;
                            copy.lastKnown = false;
                            impl->lastKnown[d.id] = std::move(copy);
                        }
                    }
                    const ULONGLONG tick = GetTickCount64();
                    for (auto it = impl->lastKnown.begin(); it != impl->lastKnown.end();) {
                        if (tick - it->second.readAt > 24ull * 60 * 60 * 1000) {
                            it = impl->lastKnown.erase(it);
                            continue;
                        }
                        if (!activeIds.contains(it->first)) {
                            auto stale = it->second;
                            stale.disconnected = true;
                            stale.lastKnown = true;
                            stale.charging = false;
                            stale.secondsLeft = -1;
                            devices.push_back(std::move(stale));
                        }
                        ++it;
                    }
                    impl->snapshot.devices = std::move(devices);
                    impl->snapshot.scanning = false;
                    impl->snapshot.completedAt = tick;
                    impl->snapshot.error.clear();
                    impl->snapshot.generation = generation;
                }
                PostMessageW(impl->window, impl->message, 0, 0);
            } catch (...) {
                MonitorLock guard(impl->lock);
                if (generation != impl->generation) continue;
                impl->snapshot.scanning = false;
                impl->snapshot.error = L"Device scan failed";
                PostMessageW(impl->window, impl->message, 0, 0);
            }
        } while (WaitForMultipleObjects(2, waits, FALSE,
                    options.paused ? INFINITE : static_cast<DWORD>(std::clamp(options.refreshSeconds, 5, 600) * 1000)) != WAIT_OBJECT_0);
        if (options.history && !historyPath.empty()) history.Save(historyPath, now(), true);
        winrt::uninit_apartment();
        return 0;
    }
};

BatteryMonitor::BatteryMonitor() : impl_(new Implementation) {}
BatteryMonitor::~BatteryMonitor() { Stop(); }

void BatteryMonitor::Start(HWND window, UINT message) {
    if (impl_->worker || !impl_->stop || !impl_->refresh || !impl_->cancel) return;
    ResetEvent(impl_->stop);
    ResetEvent(impl_->refresh);
    impl_->window = window;
    impl_->message = message;
    impl_->worker = CreateThread(nullptr, 0, &Implementation::WorkerProc, impl_.get(), 0, nullptr);
}

void BatteryMonitor::Stop() {
    if (impl_->stop) SetEvent(impl_->stop);
    if (impl_->cancel) SetEvent(impl_->cancel);
    if (impl_->worker) {
        WaitForSingleObject(impl_->worker, INFINITE);
        CloseHandle(impl_->worker);
        impl_->worker = nullptr;
    }
}

void BatteryMonitor::Refresh() {
    if (impl_->refresh) SetEvent(impl_->refresh);
}

void BatteryMonitor::Configure(const BatteryOptions& options) {
    {
        MonitorLock guard(impl_->lock);
        if (impl_->options == options) return;
        impl_->options = options;
        ++impl_->generation;
        SetEvent(impl_->cancel);
    }
    SetEvent(impl_->refresh);
}

BatterySnapshot BatteryMonitor::Snapshot() const {
    MonitorLock guard(impl_->lock);
    return impl_->snapshot;
}
}
