#define NOMINMAX
#include "battery.h"
#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <set>
namespace indicator {
using namespace winrt::Windows::Data::Json;
std::wstring BatteryDataDirectory() {
    std::vector<wchar_t> overridePath(32768);const auto length=GetEnvironmentVariableW(L"TRAYINDICATOR_DATA_DIR",overridePath.data(),static_cast<DWORD>(overridePath.size()));
    if(length&&length<overridePath.size())return std::wstring(overridePath.data(),length);
    wchar_t path[MAX_PATH]{};
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,path)))return {};
    return std::wstring(path)+L"\\TrayIndicator";
}
bool AtomicWriteUtf8(const std::wstring& path,const std::string& text) {
    const auto temp=path+L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".tmp";
    HANDLE file=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    DWORD count=0;
    bool ok=WriteFile(file,text.data(),static_cast<DWORD>(text.size()),&count,nullptr)!=FALSE && count==text.size();
    if(ok)ok=FlushFileBuffers(file)!=FALSE;
    CloseHandle(file);
    if(ok)ok=MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
    if(!ok)DeleteFileW(temp.c_str());return ok;
}
void BatteryHistory::Observe(const std::vector<BatteryDevice>& devices,double now) {
    std::set<std::wstring> seen;
    for(const auto& d:devices) {
        if(d.approximate||d.percent<0||d.percent>100)continue;
        seen.insert(d.id);auto& e=entries_[d.id];e.seen=now;
        const bool charging=d.charging||std::any_of(d.components.begin(),d.components.end(),[](const auto& p){return p.charging;});
        if(charging){if(!e.samples.empty()){e.samples.clear();e.used=0;dirty_=true;}e.last=-1;continue;}
        if(e.last>=0)e.used+=std::clamp(now-e.last,0.0,600.0);
        e.last=now;
        if(!e.samples.empty()&&d.percent>=e.samples.back().second+3){e.samples.clear();e.used=0;dirty_=true;}
        if(e.samples.empty()||d.percent<e.samples.back().second){
            e.samples.emplace_back(e.used,d.percent);if(e.samples.size()>400)e.samples.erase(e.samples.begin());dirty_=true;
        }
    }
    for(auto it=entries_.begin();it!=entries_.end();) {
        if(!seen.contains(it->first))it->second.last=-1;
        if(now-it->second.seen>60.0*86400){it=entries_.erase(it);dirty_=true;}else ++it;
    }
}
double BatteryHistory::SecondsLeft(const BatteryDevice& d) const {
    if(d.approximate||d.charging||d.percent<0||std::any_of(d.components.begin(),d.components.end(),[](const auto& p){return p.charging;}))return -1;
    auto it=entries_.find(d.id);if(it==entries_.end())return -1;
    const auto& s=it->second.samples;if(s.size()<2||s.back().first-s.front().first<1800||s.front().second-s.back().second<3)return -1;
    double x=0,y=0;for(auto p:s){x+=p.first;y+=p.second;}x/=s.size();y/=s.size();
    double xy=0,xx=0;for(auto p:s){xy+=(p.first-x)*(p.second-y);xx+=(p.first-x)*(p.first-x);}
    if(xx<=0||xy>=0)return -1;const double seconds=d.percent/(-xy/xx);
    return std::isfinite(seconds)&&seconds<=365.0*86400?seconds:-1;
}
void BatteryHistory::Load(const std::wstring& path) {
    try {
        std::ifstream f{std::filesystem::path(path),std::ios::binary};if(!f)return;
        std::string content((std::istreambuf_iterator<char>(f)),{});if(content.size()>4*1024*1024)return;
        const auto root=JsonObject::Parse(winrt::to_hstring(content));
        const auto entries=root.GetNamedArray(L"devices");
        if(entries.Size()>512)return;
        for(auto value:entries){
            try {
                const auto o=value.GetObject();Entry e;
                auto id=std::wstring(o.GetNamedString(L"id"));if(id.empty()||id.size()>4096)continue;
                e.used=o.GetNamedNumber(L"used",0);e.seen=o.GetNamedNumber(L"seen",0);
                if(!std::isfinite(e.used)||e.used<0||!std::isfinite(e.seen))continue;
                auto samples=o.GetNamedArray(L"samples");if(samples.Size()>400)continue;
                double last=-1;bool valid=true;
                for(auto sample:samples){auto a=sample.GetArray();if(a.Size()!=2){valid=false;break;}
                    double t=a.GetNumberAt(0),pct=a.GetNumberAt(1);
                    if(!std::isfinite(t)||t<0||t<last||!std::isfinite(pct)||pct<0||pct>100){valid=false;break;}
                    last=t;e.samples.emplace_back(t,static_cast<int>(pct));}
                if(valid&&last<=e.used)entries_.emplace(id,std::move(e));
            }catch(const winrt::hresult_error&){}
        }
    }catch(const winrt::hresult_error&){}catch(const std::exception&){}
}
void BatteryHistory::Save(const std::wstring& path,double now,bool force) {
    if(!dirty_||(!force&&now-saved_<300))return;
    try {
        JsonObject root;JsonArray entries;
        for(const auto& [id,e]:entries_){JsonObject o;JsonArray samples;
            o.SetNamedValue(L"id",JsonValue::CreateStringValue(id));o.SetNamedValue(L"used",JsonValue::CreateNumberValue(e.used));
            o.SetNamedValue(L"seen",JsonValue::CreateNumberValue(e.seen));
            for(auto p:e.samples){JsonArray a;a.Append(JsonValue::CreateNumberValue(p.first));a.Append(JsonValue::CreateNumberValue(p.second));samples.Append(a);}
            o.SetNamedValue(L"samples",samples);entries.Append(o);}
        root.SetNamedValue(L"devices",entries);
        const auto directory=std::filesystem::path(path).parent_path();CreateDirectoryW(directory.c_str(),nullptr);
        if(AtomicWriteUtf8(path,winrt::to_string(root.Stringify()))){dirty_=false;saved_=now;}
    }catch(const winrt::hresult_error&){}
}
std::vector<std::pair<BatteryDevice,bool>> ConnectionPolicy::Observe(const std::vector<BatteryDevice>& devices,bool valid,bool enabled) {
    std::vector<std::pair<BatteryDevice,bool>> changes;if(!valid)return changes;
    std::map<std::wstring,BatteryDevice> current;for(const auto& d:devices)current[d.id]=d;
    if(!initialized_){previous_=current;initialized_=true;return changes;}
    for(const auto& [id,d]:current){
        if(previous_.contains(id)){previous_[id]=d;candidates_.erase(id);continue;}
        if(++candidates_[id]>=2){previous_[id]=d;candidates_.erase(id);if(enabled)changes.emplace_back(d,true);}
    }
    for(auto it=previous_.begin();it!=previous_.end();){
        if(current.contains(it->first)){++it;continue;}
        if(++candidates_[it->first]>=2){if(enabled)changes.emplace_back(it->second,false);candidates_.erase(it->first);it=previous_.erase(it);}
        else ++it;
    }
    // A disappearing unconfirmed newcomer cannot inherit a previous observation.
    for(auto it=candidates_.begin();it!=candidates_.end();)if(!current.contains(it->first)&&!previous_.contains(it->first))it=candidates_.erase(it);else ++it;
    return changes;
}
}
