#define NOMINMAX
#include "battery.h"
#include <algorithm>

namespace indicator {
void MergeBatteryDevices(std::vector<BatteryDevice>& devices) {
    // A container identifies a physical USB device, not one device per HID
    // collection. Keep independently reported batteries, but discard a duplicate
    // receiver placeholder and reconcile a generic PnP reading with its HID node.
    std::map<std::wstring,std::vector<std::wstring>> hid;
    for(const auto& device:devices)if(device.id.rfind(L"hid:{",0)==0&&device.id.size()>=42&&device.source!=L"USB receiver")hid[device.id.substr(4,38)].push_back(device.id);
    for(auto& [container,ids]:hid){std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());}
    for(auto& device:devices){
        if(device.source==L"USB receiver"&&device.id.rfind(L"hid:{",0)==0&&hid.contains(device.id.substr(4,38)))device.id.clear();
        else if(device.id.rfind(L"pnp:{",0)==0){auto found=hid.find(device.id.substr(4,38));if(found!=hid.end())device.id=found->second.size()==1?found->second.front():L"";}
    }
    std::map<std::wstring,BatteryDevice> unique;
    for (auto& device : devices) {
        if (device.id.empty() || device.name.empty()) continue;
        if (device.percent < 0 || device.percent > 100) device.percent = -1;
        const auto found = unique.find(device.id);
        if (found == unique.end()) { unique.emplace(device.id,device); continue; }
        auto& previous = found->second;
        const auto priority=[](const BatteryDevice& d){
            if(d.percent<0)return 0;if(d.approximate)return 1;
            return d.source==L"Windows PnP"||d.source==L"Bluetooth / Windows PnP"||d.source==L"Windows.Gaming.Input"?2:3;
        };
        if (priority(device)>priority(previous)) {
            const auto name = previous.name;
            previous = device;
            if (previous.name.empty()) previous.name = name;
        } else {
            if(device.source==L"Windows HID"&&previous.source==device.source&&device.readAt>previous.readAt)previous.name=device.name;
            if(!device.components.empty())previous.components=device.components;
            if(previous.address.empty())previous.address=device.address;
            previous.charging = previous.charging || device.charging;
            previous.lowSignal = previous.lowSignal || device.lowSignal;
            if (previous.kind == BatteryKind::Bluetooth||previous.kind==BatteryKind::Unknown) previous.kind = device.kind;
        }
    }
    devices.clear();
    for (auto& entry : unique) devices.push_back(std::move(entry.second));
    std::sort(devices.begin(),devices.end(),[](const auto& a,const auto& b) {
        const auto compared = _wcsicmp(a.name.c_str(),b.name.c_str());
        return compared < 0 || (compared == 0 && a.id < b.id);
    });
}

std::vector<BatteryWarning> LowBatteryPolicy::Observe(const std::vector<BatteryDevice>& devices,
                                                    ULONGLONG now,bool enabled,int threshold) {
    threshold=std::clamp(threshold,5,50);
    std::vector<BatteryWarning> warnings;
    for (const auto& device : devices) {
        auto& state = states_[device.id];
        state.lastSeen = now;
        int level=device.percent;bool charging=device.charging;
        if(!device.components.empty()){
            level=-1;charging=true;
            for(const auto& part:device.components)if(!part.charging&&part.percent>=0){charging=false;level=level<0?part.percent:std::min(level,part.percent);}
        }
        if (!enabled || charging || (level > threshold+5 && !device.lowSignal)) {
            state.candidate = state.samples = state.notified = 0;
            continue;
        }
        if (level < 0 && !device.lowSignal) continue;
        const int stage = level >= 0 && level <= std::min(5,threshold) ? 3 :
                          level >= 0 && level <= std::min(10,threshold) ? 2 :
                          (level >= 0 && level <= threshold) || device.lowSignal ? 1 : 0;
        if (!stage) { state.candidate = state.samples = 0; continue; }
        if (state.candidate == stage) ++state.samples;
        else { state.candidate = stage; state.samples = 1; }
        // Debounce a single bad reading; critical empty readings may notify at once.
        if (state.samples < 2 && !(stage == 3 && level == 0)) continue;
        const bool escalated = stage > state.notified;
        const bool repeatDue = now-state.lastAlert >= 6ull*60*60*1000;
        if (escalated || (state.notified && repeatDue)) {
            warnings.push_back({device,stage});
            state.notified = stage;
            state.lastAlert = now;
        }
    }
    // Keep reconnect cooldowns, but bound memory for devices unseen for a week.
    for (auto it=states_.begin();it!=states_.end();) {
        if (now-it->second.lastSeen > 7ull*24*60*60*1000) it=states_.erase(it);
        else ++it;
    }
    return warnings;
}
}
