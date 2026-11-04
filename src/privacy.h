#pragma once
#include "config.h"
#include <vector>

namespace indicator {
struct UserApplication {
    std::wstring path,name;
    DWORD processId=0;
};
std::vector<UserApplication> EnumerateUserApplications();
// Adapted from KeySentry's BossKey: tracked window identity, asynchronous show/hide,
// shell exclusion and a recovery record written before hiding. See embedded MIT notice.
class WindowPrivacy {
public:
    bool Toggle(const Settings& settings);
    void Restore();
    void Recover();
    void Poll();
    bool HasHidden() const { return !hidden_.empty(); }
private:
    struct Entry { HWND window;DWORD pid;int show;DWORD tag; };
    std::vector<Entry> hidden_;
    bool restoring_=false;
    bool Save() const;
    static bool Same(const Entry& entry);
};
}
