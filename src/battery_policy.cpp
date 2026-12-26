#define NOMINMAX
#include "battery.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace indicator {
void MergeBatteryDevices(std::vector<BatteryDevice>& devices) {
    std::map<std::wstring, std::vector<std::wstring>> hid;
    for (const auto& device : devices) {
        if (device.id.rfind(L"hid:{", 0) == 0 && device.id.size() >= 42 && device.source != L"USB receiver")
            hid[device.id.substr(4, 38)].push_back(device.id);
    }
    for (auto& [container, ids] : hid) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    }
    for (auto& device : devices) {
        if (device.source == L"USB receiver" && device.id.rfind(L"hid:{", 0) == 0 &&
            hid.contains(device.id.substr(4, 38))) {
            device.id.clear();
        } else if (device.id.rfind(L"pnp:{", 0) == 0) {
            auto found = hid.find(device.id.substr(4, 38));
            if (found != hid.end()) device.id = found->second.size() == 1 ? found->second.front() : L"";
        }
    }
    std::map<std::wstring, BatteryDevice> unique;
    for (auto& device : devices) {
        if (device.id.empty() || device.name.empty()) continue;
        if (device.percent < 0 || device.percent > 100) device.percent = -1;
        const auto found = unique.find(device.id);
        if (found == unique.end()) {
            unique.emplace(device.id, device);
            continue;
        }
        auto& previous = found->second;
        const auto priority = [](const BatteryDevice& d) {
            if (d.percent < 0) return 0;
            if (d.approximate) return 1;
            return d.source == L"Windows PnP" || d.source == L"Bluetooth / Windows PnP" ||
                   d.source == L"Windows.Gaming.Input" ? 2 : 3;
        };
        if (priority(device) > priority(previous)) {
            const auto name = previous.name;
            const auto prevParts = previous.components;
            previous = device;
            if (previous.name.empty()) previous.name = name;
            if (previous.components.empty()) previous.components = prevParts;
        } else {
            if (device.source == L"Windows HID" && previous.source == device.source && device.readAt > previous.readAt)
                previous.name = device.name;
            if (!device.components.empty()) previous.components = device.components;
            if (previous.address.empty()) previous.address = device.address;
            previous.charging = previous.charging || device.charging;
            previous.lowSignal = previous.lowSignal || device.lowSignal;
            if (previous.kind == BatteryKind::Bluetooth || previous.kind == BatteryKind::Unknown)
                previous.kind = device.kind;
        }
    }
    devices.clear();
    for (auto& entry : unique) devices.push_back(std::move(entry.second));
    std::sort(devices.begin(), devices.end(), [](const auto& a, const auto& b) {
        if (a.disconnected != b.disconnected) return !a.disconnected;
        const auto compared = _wcsicmp(a.name.c_str(), b.name.c_str());
        return compared < 0 || (compared == 0 && a.id < b.id);
    });
}

std::vector<BatteryWarning> LowBatteryPolicy::Observe(const std::vector<BatteryDevice>& devices,
                                                      ULONGLONG now, bool enabled, int threshold) {
    threshold = std::clamp(threshold, 5, 50);
    std::vector<BatteryWarning> warnings;
    for (const auto& device : devices) {
        if (device.disconnected || device.lastKnown) continue;
        auto& state = states_[device.id];
        state.lastSeen = now;
        int level = device.percent;
        bool charging = device.charging;
        if (!device.components.empty()) {
            level = -1;
            charging = true;
            for (const auto& part : device.components) {
                if (!part.charging && part.percent >= 0) {
                    charging = false;
                    level = level < 0 ? part.percent : std::min(level, part.percent);
                }
            }
        }
        if (!enabled || charging || (level > threshold + 5 && !device.lowSignal)) {
            state.candidate = state.samples = state.notified = 0;
            continue;
        }
        if (level < 0 && !device.lowSignal) continue;
        const int stage = level >= 0 && level <= std::min(5, threshold) ? 3
            : level >= 0 && level <= std::min(10, threshold) ? 2
            : (level >= 0 && level <= threshold) || device.lowSignal ? 1 : 0;
        if (!stage) {
            state.candidate = state.samples = 0;
            continue;
        }
        if (state.candidate == stage) ++state.samples;
        else { state.candidate = stage; state.samples = 1; }
        if (state.samples < 2 && !(stage == 3 && level == 0)) continue;
        const bool escalated = stage > state.notified;
        const bool repeatDue = now - state.lastAlert >= 6ull * 60 * 60 * 1000;
        if (escalated || (state.notified && repeatDue)) {
            warnings.push_back({device, stage});
            state.notified = stage;
            state.lastAlert = now;
        }
    }
    for (auto it = states_.begin(); it != states_.end();) {
        if (now - it->second.lastSeen > 7ull * 24 * 60 * 60 * 1000) it = states_.erase(it);
        else ++it;
    }
    return warnings;
}

std::vector<FullChargeEvent> FullChargeTracker::Observe(const std::vector<BatteryDevice>& devices, bool enabled) {
    std::vector<FullChargeEvent> events;
    std::set<std::wstring> active;
    for (const auto& d : devices) {
        if (d.disconnected || d.lastKnown || d.approximate) continue;
        active.insert(d.id);
        auto& st = states_[d.id];
        const auto checkBit = [&](unsigned bit, int pct, const wchar_t* partName) {
            if (pct >= 0 && pct < 100) {
                st.belowMask |= bit;
                st.notifiedMask &= ~bit;
            } else if (pct == 100) {
                if (enabled && (st.belowMask & bit) && !(st.notifiedMask & bit)) {
                    events.push_back({d, partName});
                    st.notifiedMask |= bit;
                }
            }
        };
        if (!d.components.empty()) {
            for (const auto& part : d.components) {
                const unsigned bit = part.name == L"left" ? 2u : part.name == L"right" ? 4u : 8u;
                checkBit(bit, part.percent, part.name.c_str());
            }
        } else {
            checkBit(1u, d.percent, L"");
        }
    }
    for (auto it = states_.begin(); it != states_.end();) {
        if (!active.contains(it->first)) it = states_.erase(it);
        else ++it;
    }
    return events;
}

std::vector<SmartAlertEvent> SmartAlertPolicy::Observe(const std::vector<BatteryDevice>& devices, bool enabled) {
    std::vector<SmartAlertEvent> events;
    std::set<std::wstring> active;
    for (const auto& d : devices) {
        if (d.disconnected || d.lastKnown || d.approximate) continue;
        active.insert(d.id);
        auto& mask = sent_[d.id];
        if (!enabled) { mask = 0; continue; }
        const bool anyCharging = d.charging || std::any_of(d.components.begin(), d.components.end(),
                                                           [](const auto& p) { return p.charging; });
        // 1. Estimated remaining runtime <= 30 min (resets above 35 min).
        const double mins = d.secondsLeft >= 0 ? d.secondsLeft / 60.0 : -1.0;
        if (anyCharging || mins < 0 || mins > 35.0) {
            mask &= ~1u;
        } else if (mins > 0.0 && mins <= 30.0 && !(mask & 1u)) {
            events.push_back({d, SmartAlertKind::RuntimeLow, std::max(1, static_cast<int>(std::lround(mins)))});
            mask |= 1u;
        }
        // 2. TWS Left/Right earbud imbalance >= 15% (resets below 10%).
        int left = -1, right = -1;
        for (const auto& p : d.components) {
            if (p.name == L"left") left = p.percent;
            else if (p.name == L"right") right = p.percent;
        }
        if (anyCharging || left < 0 || right < 0) {
            mask &= ~2u;
        } else {
            const int gap = std::abs(left - right);
            if (gap < 10) mask &= ~2u;
            else if (gap >= 15 && !(mask & 2u)) {
                events.push_back({d, SmartAlertKind::EarbudImbalance, gap});
                mask |= 2u;
            }
        }
    }
    for (auto it = sent_.begin(); it != sent_.end();) {
        if (!active.contains(it->first)) it = sent_.erase(it);
        else ++it;
    }
    return events;
}
}
