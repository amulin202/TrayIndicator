#define NOMINMAX
#include "fn_keys.h"
#include <roapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Input.h>
#include <atomic>

#pragma comment(lib, "windowsapp.lib")

namespace indicator {
namespace {
void ShutdownQueueBounded(winrt::Windows::System::DispatcherQueueController& queue) {
    if (!queue) return;
    try {
        auto op = queue.ShutdownQueueAsync();
        HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (done) {
            op.Completed([done](auto const&, auto const&) { SetEvent(done); });
            WaitForSingleObject(done, 500);
            CloseHandle(done);
        }
    } catch (...) {
    }
    queue = nullptr;
}
}

struct FnKeyBlocker::Implementation {
    std::shared_ptr<std::atomic<bool>> enabled = std::make_shared<std::atomic<bool>>(false);
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    winrt::Windows::UI::Input::SystemButtonEventController controller{nullptr};
    HRESULT status = S_FALSE;
    bool apartment = false;
};

FnKeyBlocker::FnKeyBlocker() : impl_(std::make_unique<Implementation>()) {}
FnKeyBlocker::~FnKeyBlocker() { Stop(); }

void FnKeyBlocker::Configure(bool enabled) {
    impl_->enabled->store(enabled);
    if (!enabled) {
        impl_->status = S_FALSE;
        return;
    }
    if (impl_->controller) {
        impl_->status = S_OK;
        return;
    }
    try {
        if (!impl_->apartment) {
            const auto result = RoInitialize(RO_INIT_SINGLETHREADED);
            if (FAILED(result) && result != RPC_E_CHANGED_MODE) winrt::throw_hresult(result);
            impl_->apartment = SUCCEEDED(result);
        }
        impl_->queue = winrt::Windows::System::DispatcherQueueController::CreateOnDedicatedThread();
        impl_->controller = winrt::Windows::UI::Input::SystemButtonEventController::CreateForDispatcherQueue(
            impl_->queue.DispatcherQueue());
        auto state = impl_->enabled;
        // System Fn events only; keyboard-firmware-only Fn combos remain outside Windows.
        const auto handle = [state](auto const&, auto const& args) {
            if (state->load()) args.Handled(true);
        };
        impl_->controller.SystemFunctionButtonPressed(handle);
        impl_->controller.SystemFunctionButtonReleased(handle);
        impl_->controller.SystemFunctionLockChanged(handle);
        impl_->controller.SystemFunctionLockIndicatorChanged(handle);
        impl_->status = S_OK;
    } catch (const winrt::hresult_error& error) {
        impl_->status = error.code();
        if (impl_->controller) {
            try { impl_->controller.Close(); } catch (...) {}
            impl_->controller = nullptr;
        }
        ShutdownQueueBounded(impl_->queue);
    }
}

HRESULT FnKeyBlocker::Status() const { return impl_->status; }

void FnKeyBlocker::Stop() {
    impl_->enabled->store(false);
    if (impl_->controller) {
        try { impl_->controller.Close(); } catch (...) {}
        impl_->controller = nullptr;
    }
    ShutdownQueueBounded(impl_->queue);
    if (impl_->apartment) {
        RoUninitialize();
        impl_->apartment = false;
    }
    impl_->status = S_FALSE;
}
}
