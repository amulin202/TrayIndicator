#pragma once
#include <windows.h>
#include <memory>
namespace indicator {
class FnKeyBlocker {
public:
    FnKeyBlocker();
    ~FnKeyBlocker();
    void Configure(bool enabled);
    void Stop();
    HRESULT Status() const;
private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
}
