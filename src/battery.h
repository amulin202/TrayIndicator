#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace indicator {
enum class BatteryKind { Bluetooth, Mouse, Keyboard, Headset, Gamepad, Phone, Portable, Unknown };

struct BatteryComponent {
    std::wstring name;
    int percent = -1;
    bool charging = false;
    bool operator==(const BatteryComponent&) const = default;
};

struct BatteryDevice {
    std::wstring id, name, source;
    int percent = -1;
    bool charging = false;
    bool approximate = false;
    bool lowSignal = false;
    BatteryKind kind = BatteryKind::Bluetooth;
    std::vector<BatteryComponent> components;
    std::wstring address;
    double secondsLeft = -1;
    ULONGLONG readAt = 0;
    bool disconnected = false;
    bool lastKnown = false;
};

struct BatterySnapshot {
    std::vector<BatteryDevice> devices;
    bool scanning = true;
    ULONGLONG completedAt = 0;
    std::wstring error;
    unsigned long long generation = 0;
};

struct BatteryOptions {
    int refreshSeconds = 30;
    bool history = true, paused = false;
    bool includeSystemBattery = false;
    bool operator==(const BatteryOptions&) const = default;
};

struct BatteryWarning {
    BatteryDevice device;
    int stage = 0;
};

struct FullChargeEvent {
    BatteryDevice device;
    std::wstring part; // empty = whole device, else "left"/"right"/"case"
};

enum class SmartAlertKind { RuntimeLow, EarbudImbalance };
struct SmartAlertEvent {
    BatteryDevice device;
    SmartAlertKind kind = SmartAlertKind::RuntimeLow;
    int detail = 0; // remaining minutes or percentage gap
};

// Unknown values and charging devices never generate low-battery warnings.
class LowBatteryPolicy {
public:
    std::vector<BatteryWarning> Observe(const std::vector<BatteryDevice>& devices,
                                        ULONGLONG now, bool enabled, int threshold = 20);
private:
    struct State {
        int candidate = 0, samples = 0, notified = 0;
        ULONGLONG lastAlert = 0, lastSeen = 0;
    };
    std::map<std::wstring, State> states_;
};

// Emits a full-charge notification only on an observed <100% -> 100% transition
// within the same active connection (adapted from BT-Charge-Indicator, MIT).
class FullChargeTracker {
public:
    std::vector<FullChargeEvent> Observe(const std::vector<BatteryDevice>& devices, bool enabled);
private:
    struct State {
        unsigned belowMask = 0; // bit0=device, bit1=left, bit2=right, bit3=case
        unsigned notifiedMask = 0;
    };
    std::map<std::wstring, State> states_;
};

// Monitors <30min estimated runtime (35min hysteresis) and >=15% TWS L/R imbalance
// (10% hysteresis) (adapted from BT-Charge-Indicator, MIT).
class SmartAlertPolicy {
public:
    std::vector<SmartAlertEvent> Observe(const std::vector<BatteryDevice>& devices, bool enabled);
private:
    std::map<std::wstring, unsigned> sent_;
};

std::vector<BatteryDevice> ScanBatteryDevices(HANDLE stop, bool includeSystemBattery = false);
void MergeBatteryDevices(std::vector<BatteryDevice>& devices);
std::vector<BatteryDevice> ScanHidBatteries(HANDLE stop);
std::vector<BatteryDevice> ScanMobileBatteries(HANDLE stop, bool androidPresent = false);
int NormalizeHidBattery(ULONG value, LONG minimum, LONG maximum, USHORT page, USHORT usage);
bool ParseAndroidBattery(const std::string& text, BatteryDevice& device);
// Parses Bluetooth SIG GATT Battery Level Status (UUID 0x2BED).
// chargingState: -1=unknown, 0=not charging, 1=charging.
bool ParseGattLevelStatus(const BYTE* bytes, size_t length, int& percent,
                          USHORT& identifier, bool& hasIdentifier, int& chargingState);
std::wstring ClassifyGattComponent(const std::wstring& description, BYTE ns = 0, USHORT code = 0);
std::wstring BatteryDataDirectory();
bool AtomicWriteUtf8(const std::wstring& path, const std::string& text);
std::wstring FormatBatteryDiagnosticReport(const BatterySnapshot& snapshot);
bool ExportBatteryHistoryCsv(const std::wstring& historyPath, const std::wstring& csvPath);

class BatteryHistory {
public:
    void Observe(const std::vector<BatteryDevice>& devices, double now);
    double SecondsLeft(const BatteryDevice& device) const;
    void Load(const std::wstring& path);
    void Save(const std::wstring& path, double now, bool force = false);
private:
    struct Entry { double used = 0, last = -1, seen = 0; std::vector<std::pair<double, int>> samples; };
    std::map<std::wstring, Entry> entries_;
    bool dirty_ = false;
    double saved_ = 0;
};

// Startup establishes a quiet baseline; two successful observations confirm a transition.
class ConnectionPolicy {
public:
    std::vector<std::pair<BatteryDevice, bool>> Observe(const std::vector<BatteryDevice>& devices, bool valid, bool enabled);
private:
    std::map<std::wstring, BatteryDevice> previous_;
    std::map<std::wstring, int> candidates_;
    bool initialized_ = false;
};

class BatteryMonitor {
public:
    BatteryMonitor();
    ~BatteryMonitor();
    void Start(HWND window, UINT message);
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
    HICON Render(const BatteryDevice& device, int style = 0, int lowThreshold = 20);
private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
}
