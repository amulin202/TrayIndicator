#pragma once
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <map>

namespace indicator {
enum class BatteryKind { Bluetooth,Mouse,Keyboard,Headset,Gamepad,Phone,Portable,Unknown };
struct BatteryComponent {
    std::wstring name;
    int percent=-1;
    bool charging=false;
    bool operator==(const BatteryComponent&) const = default;
};

struct BatteryDevice {
    std::wstring id,name,source;
    int percent = -1;
    bool charging = false;
    bool approximate = false;
    bool lowSignal = false;
    BatteryKind kind = BatteryKind::Bluetooth;
    std::vector<BatteryComponent> components;
    std::wstring address;
    double secondsLeft=-1;
    ULONGLONG readAt=0;
};

struct BatterySnapshot {
    std::vector<BatteryDevice> devices;
    bool scanning = true;
    ULONGLONG completedAt = 0;
    std::wstring error;
    unsigned long long generation=0;
};
struct BatteryOptions {
    int refreshSeconds=30;
    bool history=true,paused=false;
    bool operator==(const BatteryOptions&) const = default;
};

struct BatteryWarning {
    BatteryDevice device;
    int stage = 0;
};

// Unknown values and charging devices never generate low-battery warnings.
class LowBatteryPolicy {
public:
    std::vector<BatteryWarning> Observe(const std::vector<BatteryDevice>& devices,
                                        ULONGLONG now,bool enabled,int threshold=20);
private:
    struct State {
        int candidate = 0, samples = 0, notified = 0;
        ULONGLONG lastAlert = 0, lastSeen = 0;
    };
    std::map<std::wstring,State> states_;
};

std::vector<BatteryDevice> ScanBatteryDevices(HANDLE stop);
void MergeBatteryDevices(std::vector<BatteryDevice>& devices);
std::vector<BatteryDevice> ScanHidBatteries(HANDLE stop);
std::vector<BatteryDevice> ScanMobileBatteries(HANDLE stop,bool androidPresent=false);
int NormalizeHidBattery(ULONG value,LONG minimum,LONG maximum,USHORT page,USHORT usage);
bool ParseAndroidBattery(const std::string& text,BatteryDevice& device);
std::wstring BatteryDataDirectory();
bool AtomicWriteUtf8(const std::wstring& path,const std::string& text);

class BatteryHistory {
public:
    void Observe(const std::vector<BatteryDevice>& devices,double now);
    double SecondsLeft(const BatteryDevice& device) const;
    void Load(const std::wstring& path);
    void Save(const std::wstring& path,double now,bool force=false);
private:
    struct Entry { double used=0,last=-1,seen=0;std::vector<std::pair<double,int>> samples; };
    std::map<std::wstring,Entry> entries_;
    bool dirty_=false;
    double saved_=0;
};

// Startup establishes a quiet baseline; two successful observations confirm a transition.
class ConnectionPolicy {
public:
    std::vector<std::pair<BatteryDevice,bool>> Observe(const std::vector<BatteryDevice>& devices,bool valid,bool enabled);
private:
    std::map<std::wstring,BatteryDevice> previous_;
    std::map<std::wstring,int> candidates_;
    bool initialized_=false;
};

class BatteryMonitor {
public:
    BatteryMonitor();
    ~BatteryMonitor();
    void Start(HWND window,UINT message);
    void Stop();
    void Refresh();
    void Configure(const BatteryOptions& options);
    BatterySnapshot Snapshot() const;
private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};

class BatteryIconRenderer {
public:
    explicit BatteryIconRenderer(HINSTANCE instance);
    ~BatteryIconRenderer();
    HICON Render(const BatteryDevice& device);
private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
}
