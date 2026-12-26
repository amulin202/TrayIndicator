#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include "battery.h"
#include "com_support.h"
#include "text_util.h"
#include <PortableDevice.h>
#include <PortableDeviceApi.h>
#include <algorithm>
#include <charconv>
#include <cstdio>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "PortableDeviceGuids.lib")

namespace indicator {
namespace {
std::string Trim(std::string s) {
    const auto first = s.find_first_not_of(" \r\n\t");
    const auto last = s.find_last_not_of(" \r\n\t");
    return first == s.npos ? "" : s.substr(first, last - first + 1);
}

bool NextLine(const std::string& text, size_t& pos, std::string& line) {
    if (pos >= text.size()) return false;
    const auto nl = text.find('\n', pos);
    if (nl == text.npos) { line = text.substr(pos); pos = text.size(); }
    else { line = text.substr(pos, nl - pos); pos = nl + 1; }
    return true;
}

std::wstring Wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::wstring Identity(std::wstring s) { return L"mobile:" + ToLower(std::move(s)); }
bool Stopped(HANDLE stop) { return WaitForSingleObject(stop, 0) == WAIT_OBJECT_0; }

struct Socket {
    SOCKET value = INVALID_SOCKET;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
};

bool Wait(SOCKET socket, bool write, HANDLE stop, ULONGLONG deadline) {
    while (!Stopped(stop) && GetTickCount64() < deadline) {
        fd_set ready, errors;
        FD_ZERO(&ready);
        FD_ZERO(&errors);
        FD_SET(socket, &ready);
        FD_SET(socket, &errors);
        timeval time{0, 20000};
        const int count = select(0, write ? nullptr : &ready, write ? &ready : nullptr, &errors, &time);
        if (count < 0 || FD_ISSET(socket, &errors)) return false;
        if (count > 0) return true;
    }
    return false;
}

bool Connect(Socket& socket, HANDLE stop, DWORD timeoutMs = 300) {
    socket.value = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket.value == INVALID_SOCKET) return false;
    u_long nonblocking = 1;
    ioctlsocket(socket.value, FIONBIO, &nonblocking);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(5037);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(socket.value, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) return true;
    if (WSAGetLastError() != WSAEWOULDBLOCK || !Wait(socket.value, true, stop, GetTickCount64() + timeoutMs))
        return false;
    int error = 0, size = sizeof(error);
    return getsockopt(socket.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 && !error;
}

bool StartInstalledAndroidServer(HANDLE stop) {
    DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!size || size > 32768) return false;
    std::wstring path(size, L'\0');
    if (!GetEnvironmentVariableW(L"PATH", path.data(), size)) return false;
    wchar_t executable[32768]{};
    if (!SearchPathW(path.c_str(), L"adb.exe", nullptr, 32768, executable, nullptr)) return false;
    std::wstring command = L"\"" + std::wstring(executable) + L"\" start-server";
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    if (Stopped(stop) || !CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE,
                                         CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return false;
    HANDLE waits[] = {stop, process.hProcess};
    const auto result = WaitForMultipleObjects(2, waits, FALSE, 2500);
    DWORD code = 1;
    if (result == WAIT_OBJECT_0 + 1) GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return result == WAIT_OBJECT_0 + 1 && code == 0;
}

bool Send(SOCKET socket, const std::string& bytes, HANDLE stop, ULONGLONG deadline) {
    size_t sent = 0;
    while (sent < bytes.size()) {
        if (!Wait(socket, true, stop, deadline)) return false;
        const int count = send(socket, bytes.data() + sent, static_cast<int>(bytes.size() - sent), 0);
        if (count <= 0) return false;
        sent += count;
    }
    return true;
}

bool Read(SOCKET socket, char* bytes, size_t length, HANDLE stop, ULONGLONG deadline) {
    size_t done = 0;
    while (done < length) {
        if (!Wait(socket, false, stop, deadline)) return false;
        const int count = recv(socket, bytes + done, static_cast<int>(length - done), 0);
        if (count <= 0) return false;
        done += count;
    }
    return true;
}

bool Request(SOCKET socket, const std::string& command, HANDLE stop, ULONGLONG deadline) {
    if (command.size() > 0xffff) return false;
    char prefix[5]{};
    std::snprintf(prefix, sizeof(prefix), "%04x", static_cast<unsigned>(command.size()));
    if (!Send(socket, std::string(prefix, 4) + command, stop, deadline)) return false;
    char status[4]{};
    return Read(socket, status, 4, stop, deadline) && std::string_view(status, 4) == "OKAY";
}

void Android(std::vector<BatteryDevice>& result, HANDLE stop, bool androidPresent) {
    struct Winsock {
        bool ready = false;
        Winsock() { WSADATA data{}; ready = WSAStartup(MAKEWORD(2, 2), &data) == 0; }
        ~Winsock() { if (ready) WSACleanup(); }
    };
    static Winsock winsock;
    if (!winsock.ready) return;

    // Avoid paying loopback connect latency every 30 s when no Android USB device
    // is present and ADB wasn't recently reachable (re-probe every 5 min for Wi-Fi ADB).
    static ULONGLONG lastMissProbe = 0;
    static bool adbRecentlyAlive = false;
    const ULONGLONG now = GetTickCount64();
    if (!androidPresent && !adbRecentlyAlive && lastMissProbe && now - lastMissProbe < 300000) return;

    Socket host;
    if (!Connect(host, stop, androidPresent ? 350 : 120)) {
        adbRecentlyAlive = false;
        lastMissProbe = now;
        static ULONGLONG lastStartAttempt = 0;
        if (!androidPresent || (lastStartAttempt && now - lastStartAttempt < 60000)) return;
        lastStartAttempt = now;
        if (!StartInstalledAndroidServer(stop)) return;
        closesocket(host.value);
        host.value = INVALID_SOCKET;
        if (!Connect(host, stop, 350)) return;
    }
    adbRecentlyAlive = true;

    const auto deadline = GetTickCount64() + 1000;
    if (!Request(host.value, "host:devices", stop, deadline)) return;
    char header[4]{};
    if (!Read(host.value, header, 4, stop, deadline)) return;
    unsigned length = 0;
    const auto parsed = std::from_chars(header, header + 4, length, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != header + 4 || length > 65535) return;
    std::string devices(length, '\0');
    if (!Read(host.value, devices.data(), devices.size(), stop, deadline)) return;
    size_t rowPos = 0;
    std::string row;
    int count = 0;
    const auto limit = GetTickCount64() + 6000;
    while (NextLine(devices, rowPos, row) && count < 16 && !Stopped(stop) && GetTickCount64() < limit) {
        const auto split = row.find('\t');
        if (split == row.npos) continue;
        const auto serial = row.substr(0, split);
        const auto state = Trim(row.substr(split + 1));
        if (serial.empty() || serial.size() > 1024 || serial.rfind("emulator-", 0) == 0 || state != "device")
            continue;
        ++count;
        Socket socket;
        if (!Connect(socket, stop)) continue;
        const auto end = std::min(limit, GetTickCount64() + 2000);
        const std::string cmd =
            "shell:getprop ro.serialno; getprop ro.product.model; "
            "printf 'marketname: '; getprop ro.product.marketname; "
            "printf 'qemu: '; getprop ro.kernel.qemu; "
            "printf 'boot_qemu: '; getprop ro.boot.qemu; "
            "printf 'characteristics: '; getprop ro.build.characteristics; dumpsys battery";
        if (!Request(socket.value, "host:transport:" + serial, stop, end) ||
            !Request(socket.value, cmd, stop, end)) continue;
        std::string output;
        char bytes[4096];
        while (output.size() < 131072 && Wait(socket.value, false, stop, end)) {
            const int n = recv(socket.value, bytes, sizeof(bytes), 0);
            if (n <= 0) break;
            output.append(bytes, n);
        }
        BatteryDevice device;
        device.id = L"adb:" + Wide(serial);
        device.kind = BatteryKind::Phone;
        device.source = L"Android";
        if (!Stopped(stop) && ParseAndroidBattery(output, device)) {
            device.readAt = GetTickCount64();
            result.push_back(std::move(device));
        }
    }
}

void Portable(std::vector<BatteryDevice>& result, HANDLE stop) {
    ComApartment apartment;
    if (!apartment) return;
    ComPointer<IPortableDeviceManager> manager;
    if (FAILED(CoCreateInstance(CLSID_PortableDeviceManager, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(manager.put())))) return;
    DWORD count = 0;
    if (FAILED(manager->GetDevices(nullptr, &count)) || !count || count > 256) return;
    std::vector<LPWSTR> ids(count, nullptr);
    if (FAILED(manager->GetDevices(ids.data(), &count))) return;
    for (DWORD i = 0; i < count; ++i) {
        if (!ids[i]) continue;
        if (!Stopped(stop)) {
            bool opened = false;
            BatteryDevice battery;
            battery.id = L"wpd:" + std::wstring(ids[i]);
            battery.kind = BatteryKind::Portable;
            battery.source = L"Windows portable device";
            DWORD nameSize = 0;
            manager->GetDeviceFriendlyName(ids[i], nullptr, &nameSize);
            if (nameSize && nameSize < 4096) {
                std::vector<wchar_t> name(nameSize);
                if (SUCCEEDED(manager->GetDeviceFriendlyName(ids[i], name.data(), &nameSize)))
                    battery.name = name.data();
            }
            ComPointer<IPortableDevice> device;
            ComPointer<IPortableDeviceValues> client;
            if (SUCCEEDED(CoCreateInstance(CLSID_PortableDeviceFTM, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(device.put()))) &&
                SUCCEEDED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(client.put())))) {
                client->SetStringValue(WPD_CLIENT_NAME, L"TrayIndicator");
                client->SetUnsignedIntegerValue(WPD_CLIENT_DESIRED_ACCESS, GENERIC_READ);
                if (SUCCEEDED(device->Open(ids[i], client.operator->()))) {
                    opened = true;
                    ComPointer<IPortableDeviceContent> content;
                    ComPointer<IPortableDeviceProperties> properties;
                    ComPointer<IPortableDeviceKeyCollection> keys;
                    ComPointer<IPortableDeviceValues> values;
                    if (SUCCEEDED(device->Content(content.put())) &&
                        SUCCEEDED(content->Properties(properties.put())) &&
                        SUCCEEDED(CoCreateInstance(CLSID_PortableDeviceKeyCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(keys.put())))) {
                        for (const auto& key : {WPD_DEVICE_POWER_LEVEL, WPD_DEVICE_POWER_SOURCE,
                                                WPD_DEVICE_SERIAL_NUMBER, WPD_DEVICE_MODEL, WPD_DEVICE_TYPE})
                            keys->Add(key);
                        if (!Stopped(stop) && SUCCEEDED(properties->GetValues(WPD_DEVICE_OBJECT_ID, keys.operator->(), values.put()))) {
                            ULONG level = 0, power = 0, type = 0;
                            if (SUCCEEDED(values->GetUnsignedIntegerValue(WPD_DEVICE_POWER_LEVEL, &level)) && level <= 100)
                                battery.percent = static_cast<int>(level);
                            if (SUCCEEDED(values->GetUnsignedIntegerValue(WPD_DEVICE_POWER_SOURCE, &power)))
                                battery.charging = power == WPD_POWER_SOURCE_EXTERNAL && battery.percent >= 0 && battery.percent < 100;
                            if (SUCCEEDED(values->GetUnsignedIntegerValue(WPD_DEVICE_TYPE, &type)) && type == WPD_DEVICE_TYPE_PHONE)
                                battery.kind = BatteryKind::Phone;
                            LPWSTR serial = nullptr;
                            if (SUCCEEDED(values->GetStringValue(WPD_DEVICE_SERIAL_NUMBER, &serial)) && serial) {
                                if (*serial) battery.id = Identity(serial);
                                CoTaskMemFree(serial);
                            }
                            LPWSTR model = nullptr;
                            if (SUCCEEDED(values->GetStringValue(WPD_DEVICE_MODEL, &model)) && model) {
                                if (battery.name.empty()) battery.name = model;
                                CoTaskMemFree(model);
                            }
                        }
                    }
                    device->Close();
                }
            }
            if (battery.name.empty()) battery.name = L"Portable device";
            if (opened && (battery.percent >= 0 || battery.kind == BatteryKind::Phone))
                result.push_back(std::move(battery));
        }
        CoTaskMemFree(ids[i]);
    }
}
}

bool ParseAndroidBattery(const std::string& text, BatteryDevice& device) {
    size_t pos = 0;
    std::string serial, model;
    if (!NextLine(text, pos, serial) || !NextLine(text, pos, model)) return false;
    model = Trim(model);
    if (model.size() > 512) return false;
    auto next = device;
    serial = Trim(serial);
    if (!serial.empty() && serial != "unknown" && serial.size() <= 512) next.id = Identity(Wide(serial));
    next.kind = BatteryKind::Phone;
    long long level = -1, scale = 100, status = 0;
    std::string line, marketName;
    while (NextLine(text, pos, line)) {
        const auto split = line.find(':');
        if (split == line.npos) continue;
        const auto key = Trim(line.substr(0, split));
        const auto value = Trim(line.substr(split + 1));
        if ((key == "qemu" || key == "boot_qemu") && (value == "1" || value == "true")) return false;
        if (key == "present" && value == "false") return false;
        if (key == "marketname" && !value.empty() && value.size() <= 512) marketName = value;
        if (key == "characteristics" && (value.find("tablet") != value.npos ||
                                         value.find("tv") != value.npos ||
                                         value.find("watch") != value.npos))
            next.kind = BatteryKind::Portable;
        long long number = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) continue;
        if (key == "level") level = number;
        else if (key == "scale") scale = number;
        else if (key == "status") status = number;
    }
    const auto chosenModel = !model.empty() ? model : marketName;
    if (chosenModel.empty()) return false;
    next.name = Wide(chosenModel);
    if (next.name.empty()) return false;
    next.percent = scale > 0 && scale <= 100000 && level >= 0 && level <= scale
        ? static_cast<int>(level * 100 / scale) : -1;
    // status 2 = CHARGING; status 5 = FULL (plugged in, avoids logging bogus discharge).
    next.charging = (status == 2) || (status == 5);
    next.source = L"Android";
    device = std::move(next);
    return true;
}

std::vector<BatteryDevice> ScanMobileBatteries(HANDLE stop, bool androidPresent) {
    std::vector<BatteryDevice> result;
    Portable(result, stop);
    if (!Stopped(stop)) Android(result, stop, androidPresent);
    MergeBatteryDevices(result);
    return result;
}
}
