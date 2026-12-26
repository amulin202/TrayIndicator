#pragma once
#include "config.h"
#include <vector>

namespace indicator {
struct UserApplication {
    std::wstring path, name;
    DWORD processId = 0;
};

std::vector<UserApplication> EnumerateUserApplications();

// Adapted from KeySentry's BossKey (MIT): non-blocking cross-process checks,
// WebView/child mouse-capture safety guard, cloaked window filtering, optional
// mute/media-pause coordination, and crash-recovery journal.
class WindowPrivacy {
public:
    bool Toggle(const Settings& settings);
    void Restore(bool waitForExit = false);
    void Recover();
    void Poll();
    bool HasHidden() const { return !hidden_.empty(); }
    bool LastHadCaptureSkip() const { return captureSkipped_; }
private:
    struct Entry {
        HWND window = nullptr;
        DWORD pid = 0;
        int show = SW_SHOWNORMAL;
        DWORD tag = 0;
    };
    std::vector<Entry> hidden_;
    bool restoring_ = false;
    bool mutedByUs_ = false;
    bool wasMutedBefore_ = false;
    bool captureSkipped_ = false;

    bool Save() const;
    void RestoreAudioIfNeeded();
    static bool Same(const Entry& entry);
};
}
