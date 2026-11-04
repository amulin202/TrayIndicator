#define NOMINMAX
#include "fn_keys.h"
#include <roapi.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Input.h>
#include <atomic>

#pragma comment(lib,"windowsapp.lib")
namespace indicator {
struct FnKeyBlocker::Implementation {
    std::shared_ptr<std::atomic<bool>> enabled=std::make_shared<std::atomic<bool>>(false);
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    winrt::Windows::UI::Input::SystemButtonEventController controller{nullptr};
    HRESULT status=S_FALSE;
    bool apartment=false;
};
FnKeyBlocker::FnKeyBlocker():impl_(std::make_unique<Implementation>()){}
FnKeyBlocker::~FnKeyBlocker(){Stop();}
void FnKeyBlocker::Configure(bool enabled){
    impl_->enabled->store(enabled);
    if(!enabled){impl_->status=S_FALSE;return;}
    if(impl_->controller){impl_->status=S_OK;return;}
    try {
        if(!impl_->apartment){
            auto result=RoInitialize(RO_INIT_SINGLETHREADED);
            if(FAILED(result)&&result!=RPC_E_CHANGED_MODE)winrt::throw_hresult(result);
            impl_->apartment=SUCCEEDED(result);
        }
        impl_->queue=winrt::Windows::System::DispatcherQueueController::CreateOnDedicatedThread();
        impl_->controller=winrt::Windows::UI::Input::SystemButtonEventController::CreateForDispatcherQueue(impl_->queue.DispatcherQueue());
        auto state=impl_->enabled;
        // These are system Fn events, never guessed virtual-key codes. Firmware
        // actions which the keyboard does not report to Windows remain outside this path.
        const auto handle=[state](auto const&,auto const& args){if(state->load())args.Handled(true);};
        impl_->controller.SystemFunctionButtonPressed(handle);
        impl_->controller.SystemFunctionButtonReleased(handle);
        impl_->controller.SystemFunctionLockChanged(handle);
        impl_->controller.SystemFunctionLockIndicatorChanged(handle);
        impl_->status=S_OK;
    }catch(const winrt::hresult_error& error){
        impl_->status=error.code();
        if(impl_->controller){try{impl_->controller.Close();}catch(...){}impl_->controller=nullptr;}
        if(impl_->queue){try{impl_->queue.ShutdownQueueAsync();}catch(...){}impl_->queue=nullptr;}
    }
}
HRESULT FnKeyBlocker::Status() const {return impl_->status;}
void FnKeyBlocker::Stop(){
    impl_->enabled->store(false);
    if(impl_->controller){try{impl_->controller.Close();}catch(...){}impl_->controller=nullptr;}
    if(impl_->queue){try{impl_->queue.ShutdownQueueAsync();}catch(...){}impl_->queue=nullptr;}
    if(impl_->apartment){RoUninitialize();impl_->apartment=false;}
    impl_->status=S_FALSE;
}
}
