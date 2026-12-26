#define NOMINMAX
#include "battery.h"
#include "mini_json.h"
#include "storage.h"
#include "text_util.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace indicator {
std::wstring BatteryDataDirectory() {
    std::vector<wchar_t> overridePath(32768);
    const auto length = GetEnvironmentVariableW(L"TRAYINDICATOR_DATA_DIR", overridePath.data(),
                                                static_cast<DWORD>(overridePath.size()));
    if (length && length < overridePath.size()) return std::wstring(overridePath.data(), length);
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path))) return {};
    return std::wstring(path) + L"\\TrayIndicator";
}

bool AtomicWriteUtf8(const std::wstring& path, const std::string& text) {
    return AtomicWriteBytes(path, text);
}

void BatteryHistory::Observe(const std::vector<BatteryDevice>& devices, double now) {
    std::set<std::wstring> seen;
    for (const auto& d : devices) {
        if (d.disconnected || d.lastKnown || d.approximate || d.percent < 0 || d.percent > 100) continue;
        if (d.id == L"sys:battery") continue;
        seen.insert(d.id);
        auto& e = entries_[d.id];
        e.seen = now;
        const bool charging = d.charging || std::any_of(d.components.begin(), d.components.end(),
                                                        [](const auto& p) { return p.charging; });
        if (charging) {
            if (!e.samples.empty()) { e.samples.clear(); e.used = 0; dirty_ = true; }
            e.last = -1;
            continue;
        }
        // Ignore large gaps (>15 min, e.g. system sleep) so idle sleep never inflates active runtime.
        if (e.last >= 0) {
            const double delta = now - e.last;
            if (delta > 0.0 && delta <= 900.0) e.used += delta;
        }
        e.last = now;
        if (!e.samples.empty() && d.percent >= e.samples.back().second + 3) {
            e.samples.clear();
            e.used = 0;
            dirty_ = true;
        }
        if (e.samples.empty() || d.percent < e.samples.back().second) {
            e.samples.emplace_back(e.used, d.percent);
            if (e.samples.size() > 400) e.samples.erase(e.samples.begin());
            dirty_ = true;
        }
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (!seen.contains(it->first)) it->second.last = -1;
        if (now - it->second.seen > 60.0 * 86400) { it = entries_.erase(it); dirty_ = true; }
        else ++it;
    }
}

double BatteryHistory::SecondsLeft(const BatteryDevice& d) const {
    if (d.disconnected || d.lastKnown || d.approximate || d.charging || d.percent < 0 ||
        std::any_of(d.components.begin(), d.components.end(), [](const auto& p) { return p.charging; }))
        return -1;
    auto it = entries_.find(d.id);
    if (it == entries_.end()) return -1;
    const auto& s = it->second.samples;
    if (s.size() < 2 || s.back().first - s.front().first < 1800 || s.front().second - s.back().second < 3)
        return -1;
    double x = 0, y = 0;
    for (auto p : s) { x += p.first; y += p.second; }
    x /= s.size();
    y /= s.size();
    double xy = 0, xx = 0;
    for (auto p : s) { xy += (p.first - x) * (p.second - y); xx += (p.first - x) * (p.first - x); }
    if (xx <= 0 || xy >= 0) return -1;
    const double seconds = d.percent / (-xy / xx);
    return std::isfinite(seconds) && seconds <= 365.0 * 86400 ? seconds : -1;
}

void BatteryHistory::Load(const std::wstring& path) {
    std::string content;
    if (!ReadFileBytes(path, content, 4 * 1024 * 1024) || content.empty()) return;
    json::Value root;
    if (!json::Parser(content).Parse(root)) return;
    const auto* devices = root.Find("devices");
    if (!devices || devices->type != json::Value::Type::Array || devices->arr.size() > 512) return;
    for (const auto& o : devices->arr) {
        if (o.type != json::Value::Type::Object) continue;
        const auto id = json::FromUtf8(o.String("id"));
        if (id.empty() || id.size() > 4096) continue;
        Entry e;
        e.used = o.Number("used", 0.0);
        e.seen = o.Number("seen", 0.0);
        if (!std::isfinite(e.used) || e.used < 0 || !std::isfinite(e.seen)) continue;
        const auto* samples = o.Find("samples");
        if (!samples || samples->type != json::Value::Type::Array || samples->arr.size() > 400) continue;
        double last = -1;
        bool valid = true;
        for (const auto& sample : samples->arr) {
            if (sample.type != json::Value::Type::Array || sample.arr.size() != 2 ||
                sample.arr[0].type != json::Value::Type::Number ||
                sample.arr[1].type != json::Value::Type::Number) {
                valid = false;
                break;
            }
            const double t = sample.arr[0].number, pct = sample.arr[1].number;
            if (!std::isfinite(t) || t < 0 || t < last || !std::isfinite(pct) || pct < 0 || pct > 100) {
                valid = false;
                break;
            }
            last = t;
            e.samples.emplace_back(t, static_cast<int>(pct));
        }
        if (valid && last <= e.used) entries_.emplace(id, std::move(e));
    }
}

void BatteryHistory::Save(const std::wstring& path, double now, bool force) {
    if (!dirty_ || (!force && now - saved_ < 300)) return;
    std::string out = "{\"devices\":[";
    bool firstEntry = true;
    char numBuf[64]{};
    for (const auto& [id, e] : entries_) {
        if (!firstEntry) out.push_back(',');
        firstEntry = false;
        out += "{\"id\":";
        json::AppendEscaped(out, json::ToUtf8(id));
        std::snprintf(numBuf, sizeof(numBuf), ",\"used\":%.17g,\"seen\":%.17g,\"samples\":[", e.used, e.seen);
        out += numBuf;
        for (size_t i = 0; i < e.samples.size(); ++i) {
            if (i) out.push_back(',');
            std::snprintf(numBuf, sizeof(numBuf), "[%.17g,%d]", e.samples[i].first, e.samples[i].second);
            out += numBuf;
        }
        out += "]}";
    }
    out += "]}";
    EnsureDirectory(ParentDirectory(path));
    if (AtomicWriteUtf8(path, out)) {
        dirty_ = false;
        saved_ = now;
    }
}

bool ExportBatteryHistoryCsv(const std::wstring& historyPath, const std::wstring& csvPath) {
    std::string content;
    if (!ReadFileBytes(historyPath, content, 4 * 1024 * 1024) || content.empty()) return false;
    json::Value root;
    if (!json::Parser(content).Parse(root)) return false;
    const auto* devices = root.Find("devices");
    if (!devices || devices->type != json::Value::Type::Array) return false;
    std::string csv = "device_index,used_seconds,percent\r\n";
    int idx = 0;
    char row[96]{};
    for (const auto& o : devices->arr) {
        ++idx;
        const auto* samples = o.Find("samples");
        if (!samples || samples->type != json::Value::Type::Array) continue;
        for (const auto& s : samples->arr) {
            if (s.type == json::Value::Type::Array && s.arr.size() == 2 &&
                s.arr[0].type == json::Value::Type::Number && s.arr[1].type == json::Value::Type::Number) {
                std::snprintf(row, sizeof(row), "%d,%lld,%d\r\n", idx,
                              static_cast<long long>(s.arr[0].number), static_cast<int>(s.arr[1].number));
                csv += row;
            }
        }
    }
    EnsureDirectory(ParentDirectory(csvPath));
    return AtomicWriteBytes(csvPath, csv);
}

std::wstring FormatBatteryDiagnosticReport(const BatterySnapshot& snapshot) {
    std::wstring out = L"TrayIndicator Battery Diagnostics\r\nScanning: ";
    out += snapshot.scanning ? L"yes" : L"no";
    out += L" | Devices: " + std::to_wstring(snapshot.devices.size());
    if (!snapshot.error.empty()) out += L" | Error: " + snapshot.error;
    out += L"\r\n---\r\n";
    int idx = 0;
    for (const auto& d : snapshot.devices) {
        ++idx;
        out += L"#" + std::to_wstring(idx) + L" " + d.name + L" | ";
        out += d.percent >= 0 ? std::to_wstring(d.percent) + L"%" : L"unknown";
        if (d.charging) out += L" (charging)";
        if (d.approximate) out += L" (approx)";
        if (d.disconnected) out += L" (last-known)";
        out += L" | source=" + d.source;
        if (!d.components.empty()) {
            out += L" | parts=[";
            for (size_t i = 0; i < d.components.size(); ++i) {
                if (i) out += L", ";
                out += d.components[i].name + L":" + std::to_wstring(d.components[i].percent) + L"%";
                if (d.components[i].charging) out += L"+";
            }
            out += L"]";
        }
        if (d.secondsLeft >= 0) out += L" | est_min=" + std::to_wstring(static_cast<int>(d.secondsLeft / 60.0 + 0.5));
        out += L"\r\n";
    }
    return out;
}

std::vector<std::pair<BatteryDevice, bool>> ConnectionPolicy::Observe(
    const std::vector<BatteryDevice>& devices, bool valid, bool enabled) {
    std::vector<std::pair<BatteryDevice, bool>> changes;
    if (!valid) return changes;
    std::map<std::wstring, BatteryDevice> current;
    for (const auto& d : devices) {
        if (!d.disconnected && !d.lastKnown && d.id != L"sys:battery") current[d.id] = d;
    }
    if (!initialized_) {
        previous_ = current;
        initialized_ = true;
        return changes;
    }
    for (const auto& [id, d] : current) {
        if (previous_.contains(id)) {
            previous_[id] = d;
            candidates_.erase(id);
            continue;
        }
        if (++candidates_[id] >= 2) {
            previous_[id] = d;
            candidates_.erase(id);
            if (enabled) changes.emplace_back(d, true);
        }
    }
    for (auto it = previous_.begin(); it != previous_.end();) {
        if (current.contains(it->first)) { ++it; continue; }
        if (++candidates_[it->first] >= 2) {
            if (enabled) changes.emplace_back(it->second, false);
            candidates_.erase(it->first);
            it = previous_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = candidates_.begin(); it != candidates_.end();) {
        if (!current.contains(it->first) && !previous_.contains(it->first)) it = candidates_.erase(it);
        else ++it;
    }
    return changes;
}
}
