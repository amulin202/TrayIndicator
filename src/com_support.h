#pragma once
#include <objbase.h>

namespace indicator {
class ComApartment {
public:
    ComApartment() : result_(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)) {}
    ~ComApartment() { if (SUCCEEDED(result_)) CoUninitialize(); }
    explicit operator bool() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;
private:
    HRESULT result_;
};

template<class T> class ComPointer {
public:
    ComPointer() = default;
    ~ComPointer() { if (pointer_) pointer_->Release(); }
    T* operator->() const { return pointer_; }
    explicit operator bool() const { return pointer_ != nullptr; }
    T** put() { if (pointer_) pointer_->Release(); pointer_ = nullptr; return &pointer_; }
    ComPointer(const ComPointer&) = delete;
    ComPointer& operator=(const ComPointer&) = delete;
private:
    T* pointer_ = nullptr;
};
}
