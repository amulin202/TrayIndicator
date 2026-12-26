#define NOMINMAX
#include "battery.h"
#include "device_identity.h"
#include "mini_json.h"
#include "storage.h"
#include "text_util.h"
#include <devpkey.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <hidusage.h>
#include <setupapi.h>
#include <algorithm>
#include <map>
#include <optional>

#pragma comment(lib, "hid.lib")

namespace indicator {
int NormalizeHidBattery(ULONG value, LONG minimum, LONG maximum, USHORT page, USHORT usage) {
    if (page == 0x85 && (usage == 0x64 || usage == 0x65)) return value <= 100 ? static_cast<int>(value) : -1;
    if (!((page == 6 && usage == 0x20) || (page == 0x0d && usage == 0x3b))) return -1;
    if (minimum < 0 || maximum <= minimum || value > static_cast<ULONG>(maximum) ||
        value < static_cast<ULONG>(minimum)) return -1;
    return static_cast<int>((static_cast<unsigned long long>(value) - minimum) * 100 / (maximum - minimum));
}

namespace {
using Bytes = std::vector<BYTE>;
struct Handle { HANDLE value = INVALID_HANDLE_VALUE; ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); } };
struct Parsed { PHIDP_PREPARSED_DATA value = nullptr; ~Parsed() { if (value) HidD_FreePreparsedData(value); } };

bool Stopped(HANDLE stop) { return WaitForSingleObject(stop, 0) == WAIT_OBJECT_0; }

bool ReadReport(HANDLE handle, HANDLE stop, Bytes& data, HIDP_REPORT_TYPE type) {
    if (Stopped(stop) || data.empty() || data.size() > 4096) return false;
    OVERLAPPED operation{};
    operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!operation.hEvent) return false;
    DWORD count = 0;
    const auto code = type == HidP_Feature ? IOCTL_HID_GET_FEATURE : IOCTL_HID_GET_INPUT_REPORT;
    BOOL ok = DeviceIoControl(handle, code, data.data(), static_cast<DWORD>(data.size()),
                              data.data(), static_cast<DWORD>(data.size()), &count, &operation);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        HANDLE waits[] = {stop, operation.hEvent};
        if (WaitForMultipleObjects(2, waits, FALSE, 180) != WAIT_OBJECT_0 + 1) {
            CancelIoEx(handle, &operation);
            GetOverlappedResult(handle, &operation, &count, TRUE);
            ok = FALSE;
        } else {
            ok = GetOverlappedResult(handle, &operation, &count, FALSE);
        }
    }
    CloseHandle(operation.hEvent);
    if (!ok || !count) return false;
    if (count < data.size()) data.resize(count);
    return true;
}

template <class Cap>
bool Contains(const Cap& cap, USHORT usage) {
    return cap.IsRange ? usage >= cap.Range.UsageMin && usage <= cap.Range.UsageMax : usage == cap.NotRange.Usage;
}

bool BatteryCapability(PHIDP_PREPARSED_DATA parsed, const HIDP_CAPS& caps) {
    for (auto type : {HidP_Feature, HidP_Input}) {
        USHORT count = type == HidP_Feature ? caps.NumberFeatureValueCaps : caps.NumberInputValueCaps;
        if (!count || count > 1024) continue;
        std::vector<HIDP_VALUE_CAPS> values(count);
        if (HidP_GetValueCaps(type, values.data(), &count, parsed) != HIDP_STATUS_SUCCESS) continue;
        for (USHORT i = 0; i < count; ++i) {
            const auto& cap = values[i];
            if ((cap.UsagePage == 6 && Contains(cap, 0x20)) ||
                (cap.UsagePage == 0x0d && Contains(cap, 0x3b)) ||
                (cap.UsagePage == 0x85 && (Contains(cap, 0x64) || Contains(cap, 0x65) ||
                                           Contains(cap, 0x66) || Contains(cap, 0x67))))
                return true;
        }
    }
    return false;
}

void StandardBattery(HANDLE handle, HANDLE stop, PHIDP_PREPARSED_DATA parsed, const HIDP_CAPS& caps, BatteryDevice& device) {
    std::map<USHORT, std::pair<std::optional<ULONG>, std::optional<ULONG>>> capacities;
    bool charging = false;
    for (auto type : {HidP_Feature, HidP_Input}) {
        std::map<BYTE, Bytes> reports;
        const auto getReport = [&](BYTE reportId) -> const Bytes& {
            if (!reports.contains(reportId)) {
                Bytes report(type == HidP_Feature ? caps.FeatureReportByteLength : caps.InputReportByteLength);
                if (!report.empty()) report[0] = reportId;
                if (!ReadReport(handle, stop, report, type)) report.clear();
                reports.emplace(reportId, std::move(report));
            }
            return reports[reportId];
        };

        const auto totalVals = type == HidP_Feature ? caps.NumberFeatureValueCaps : caps.NumberInputValueCaps;
        if (totalVals && totalVals <= 1024) {
            std::vector<HIDP_VALUE_CAPS> values(totalVals);
            USHORT count = totalVals;
            if (HidP_GetValueCaps(type, values.data(), &count, parsed) == HIDP_STATUS_SUCCESS) {
                values.resize(count);
                for (const auto& cap : values) {
                    if (Stopped(stop)) return;
                    std::vector<USHORT> wanted;
                    if (cap.UsagePage == 0x85) {
                        for (USHORT usage : {USHORT{0x64}, USHORT{0x65}, USHORT{0x66}, USHORT{0x67}, USHORT{0x44}, USHORT{0xD0}}) {
                            if (Contains(cap, usage)) wanted.push_back(usage);
                        }
                    } else if (cap.UsagePage == 6 && Contains(cap, 0x20)) {
                        wanted.push_back(0x20);
                    } else if (cap.UsagePage == 0x0d && Contains(cap, 0x3b)) {
                        wanted.push_back(0x3b);
                    }
                    if (wanted.empty()) continue;
                    const auto& report = getReport(cap.ReportID);
                    if (report.empty()) continue;
                    for (auto usage : wanted) {
                        ULONG raw = 0;
                        if (HidP_GetUsageValue(type, cap.UsagePage, cap.LinkCollection, usage, &raw, parsed,
                                               reinterpret_cast<PCHAR>(const_cast<BYTE*>(report.data())),
                                               static_cast<ULONG>(report.size())) != HIDP_STATUS_SUCCESS) continue;
                        const int percent = NormalizeHidBattery(raw, cap.LogicalMin, cap.LogicalMax, cap.UsagePage, usage);
                        if (percent >= 0) device.percent = percent;
                        if (cap.UsagePage == 0x85) {
                            if (usage == 0x66) capacities[cap.LinkCollection].first = raw;
                            else if (usage == 0x67) capacities[cap.LinkCollection].second = raw;
                            else if (usage == 0x44 || usage == 0xD0) charging |= raw != 0;
                        }
                    }
                }
            }
        }

        const auto totalBtns = type == HidP_Feature ? caps.NumberFeatureButtonCaps : caps.NumberInputButtonCaps;
        if (totalBtns && totalBtns <= 1024) {
            std::vector<HIDP_BUTTON_CAPS> buttons(totalBtns);
            USHORT count = totalBtns;
            if (HidP_GetButtonCaps(type, buttons.data(), &count, parsed) == HIDP_STATUS_SUCCESS) {
                buttons.resize(count);
                for (const auto& cap : buttons) {
                    if (Stopped(stop) || cap.UsagePage != 0x85) continue;
                    if (!Contains(cap, 0x44) && !Contains(cap, 0xD0)) continue;
                    const auto& report = getReport(cap.ReportID);
                    if (report.empty()) continue;
                    USAGE active[16]{};
                    ULONG activeCount = _countof(active);
                    if (HidP_GetUsages(type, 0x85, cap.LinkCollection, active, &activeCount, parsed,
                                       reinterpret_cast<PCHAR>(const_cast<BYTE*>(report.data())),
                                       static_cast<ULONG>(report.size())) == HIDP_STATUS_SUCCESS) {
                        for (ULONG i = 0; i < activeCount; ++i) {
                            if (active[i] == 0x44 || active[i] == 0xD0) charging = true;
                        }
                    }
                }
            }
        }
    }
    if (device.percent < 0) {
        for (const auto& [link, capacity] : capacities) {
            (void)link;
            if (capacity.first && capacity.second && *capacity.second > 0 && *capacity.first <= *capacity.second) {
                device.percent = static_cast<int>(100ull * (*capacity.first) / (*capacity.second));
                break;
            }
        }
    }
    device.charging = charging;
}

struct ExternalHidProfile {
    USHORT vid = 0, pid = 0;
    std::wstring name, nameContains;
    BatteryKind kind = BatteryKind::Unknown;
    BYTE reportId = 0;
    int reportLength = 0;
    int batteryOffset = -1;
    int chargingOffset = -1;
    BYTE chargingMask = 0x01;
    int minRaw = 0, maxRaw = 100;
};

std::vector<ExternalHidProfile> LoadExternalProfiles() {
    std::vector<ExternalHidProfile> profiles;
    const auto base = BatteryDataDirectory();
    if (base.empty()) return profiles;
    const auto dir = base + L"\\profiles";
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return profiles;
    do {
        if (profiles.size() >= 64) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string raw;
        if (!ReadFileBytes(dir + L"\\" + fd.cFileName, raw, 65536) || raw.empty()) continue;
        json::Value obj;
        if (!json::Parser(raw).Parse(obj) || obj.type != json::Value::Type::Object) continue;
        ExternalHidProfile p;
        p.vid = static_cast<USHORT>(obj.Number("vid", 0));
        p.pid = static_cast<USHORT>(obj.Number("pid", 0));
        p.name = json::FromUtf8(obj.String("name"));
        p.nameContains = ToLower(json::FromUtf8(obj.String("nameContains")));
        p.reportId = static_cast<BYTE>(obj.Number("reportId", 0));
        p.reportLength = static_cast<int>(obj.Number("reportLength", 0));
        p.batteryOffset = static_cast<int>(obj.Number("batteryByteOffset", -1));
        p.chargingOffset = static_cast<int>(obj.Number("chargingByteOffset", -1));
        p.chargingMask = static_cast<BYTE>(obj.Number("chargingBitMask", 1));
        p.minRaw = static_cast<int>(obj.Number("minRawValue", 0));
        p.maxRaw = static_cast<int>(obj.Number("maxRawValue", 100));
        const auto cat = ToLower(json::FromUtf8(obj.String("category")));
        if (cat == L"mouse") p.kind = BatteryKind::Mouse;
        else if (cat == L"keyboard") p.kind = BatteryKind::Keyboard;
        else if (cat == L"headset" || cat == L"headphones") p.kind = BatteryKind::Headset;
        else if (cat == L"gamepad" || cat == L"controller") p.kind = BatteryKind::Gamepad;
        if (p.vid != 0 && p.batteryOffset >= 1 && p.maxRaw > p.minRaw) profiles.push_back(std::move(p));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return profiles;
}

bool TryExternalProfile(HANDLE handle, HANDLE stop, const HIDD_ATTRIBUTES& attrs, const HIDP_CAPS& caps,
                        const std::vector<ExternalHidProfile>& profiles, BatteryDevice& device) {
    if (profiles.empty() || !caps.FeatureReportByteLength) return false;
    const auto lowerName = ToLower(device.name);
    for (const auto& p : profiles) {
        if (p.vid != attrs.VendorID) continue;
        if (p.pid != 0 && p.pid != attrs.ProductID) continue;
        if (!p.nameContains.empty() && lowerName.find(p.nameContains) == lowerName.npos) continue;
        if (p.reportLength > 0 && caps.FeatureReportByteLength != p.reportLength) continue;
        Bytes report(caps.FeatureReportByteLength, 0);
        report[0] = p.reportId;
        if (!ReadReport(handle, stop, report, HidP_Feature)) continue;
        if (p.batteryOffset < 0 || static_cast<size_t>(p.batteryOffset) >= report.size()) continue;
        const int raw = report[p.batteryOffset];
        if (raw < p.minRaw || raw > p.maxRaw) continue;
        device.percent = std::clamp((raw - p.minRaw) * 100 / (p.maxRaw - p.minRaw), 0, 100);
        if (p.chargingOffset >= 0 && static_cast<size_t>(p.chargingOffset) < report.size()) {
            device.charging = (report[p.chargingOffset] & p.chargingMask) != 0;
        }
        if (!p.name.empty()) device.name = p.name;
        if (p.kind != BatteryKind::Unknown) device.kind = p.kind;
        device.source = L"HID profile";
        return true;
    }
    return false;
}

bool LooksLikeReceiver(const std::wstring& lowerName) {
    for (auto keyword : {L"receiver", L"接收器", L"dongle", L"2.4g", L"lightspeed", L"unifying", L"bolt"}) {
        if (lowerName.find(keyword) != lowerName.npos) return true;
    }
    return false;
}
}

std::vector<BatteryDevice> ScanHidBatteries(HANDLE stop) {
    std::vector<BatteryDevice> result;
    const auto profiles = LoadExternalProfiles();
    GUID guid{};
    HidD_GetHidGuid(&guid);
    auto set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return result;
    SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(interfaceData)};
    for (DWORD index = 0; !Stopped(stop) && SetupDiEnumDeviceInterfaces(set, nullptr, &guid, index, &interfaceData); ++index) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0, &size, nullptr);
        if (!size || size > 65536) continue;
        std::vector<BYTE> memory(size);
        auto detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(memory.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA info{sizeof(info)};
        if (!SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail, size, nullptr, &info)) continue;
        const auto path = ToLower(detail->DevicePath);
        if (path.find(L"vhf") != path.npos || path.find(L"root#") != path.npos) continue;
        const auto transport = device_identity::PhysicalTransport(info.DevInst);
        if (transport == device_identity::Transport::Unknown) continue;
        Handle handle;
        handle.value = CreateFileW(detail->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (handle.value == INVALID_HANDLE_VALUE)
            handle.value = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (handle.value == INVALID_HANDLE_VALUE) continue;
        Parsed parsed;
        if (!HidD_GetPreparsedData(handle.value, &parsed.value)) continue;
        HIDP_CAPS caps{};
        if (HidP_GetCaps(parsed.value, &caps) != HIDP_STATUS_SUCCESS) continue;
        HIDD_ATTRIBUTES attrs{sizeof(attrs)};
        HidD_GetAttributes(handle.value, &attrs);

        BatteryDevice device;
        device.kind = caps.UsagePage == 1 && caps.Usage == 6 ? BatteryKind::Keyboard
            : caps.UsagePage == 1 && caps.Usage == 2 ? BatteryKind::Mouse
            : caps.UsagePage == 1 && (caps.Usage == 4 || caps.Usage == 5) ? BatteryKind::Gamepad
            : BatteryKind::Unknown;
        wchar_t product[256]{};
        HidD_GetProductString(handle.value, product, sizeof(product));
        device.name = product;
        if (device.name.empty()) {
            DEVPROPTYPE type = 0;
            wchar_t text[512]{};
            if (SetupDiGetDevicePropertyW(set, &info, &DEVPKEY_Device_FriendlyName, &type,
                                          reinterpret_cast<BYTE*>(text), sizeof(text), nullptr, 0))
                device.name = text;
        }
        if (device.name.empty()) device.name = L"HID device";

        const bool batteryCapable = BatteryCapability(parsed.value, caps);
        const bool receiver = transport == device_identity::Transport::Usb && LooksLikeReceiver(ToLower(device.name));
        GUID container{};
        DEVPROPTYPE type = 0;
        std::wstring identity = detail->DevicePath;
        if (SetupDiGetDevicePropertyW(set, &info, &DEVPKEY_Device_ContainerId, &type,
                                      reinterpret_cast<BYTE*>(&container), sizeof(container), nullptr, 0) &&
            type == DEVPROP_TYPE_GUID && !IsEqualGUID(container, GUID{})) {
            wchar_t text[40]{};
            StringFromGUID2(container, text, 40);
            identity = text;
        }
        device.id = L"hid:" + identity;
        if (device.kind == BatteryKind::Keyboard) device.id += L":keyboard";
        else if (device.kind == BatteryKind::Mouse) device.id += L":mouse";
        device.source = L"Windows HID";

        bool matchedExternal = false;
        if (batteryCapable) {
            StandardBattery(handle.value, stop, parsed.value, caps, device);
        }
        if (device.percent < 0 && !profiles.empty()) {
            matchedExternal = TryExternalProfile(handle.value, stop, attrs, caps, profiles, device);
        }
        if (!batteryCapable && !matchedExternal && !receiver) continue;
        if (!batteryCapable && !matchedExternal && receiver) {
            device.id = L"hid:" + identity;
            device.kind = BatteryKind::Unknown;
            device.source = L"USB receiver";
        }
        device.readAt = GetTickCount64();
        result.push_back(std::move(device));
    }
    SetupDiDestroyDeviceInfoList(set);
    MergeBatteryDevices(result);
    return result;
}
}
