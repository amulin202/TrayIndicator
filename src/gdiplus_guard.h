#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")

namespace indicator {
struct SrwGuard {
    SRWLOCK& lock;
    explicit SrwGuard(SRWLOCK& l) : lock(l) { AcquireSRWLockExclusive(&lock); }
    ~SrwGuard() { ReleaseSRWLockExclusive(&lock); }
    SrwGuard(const SrwGuard&) = delete;
    SrwGuard& operator=(const SrwGuard&) = delete;
};

class GdiplusGuard {
public:
    GdiplusGuard() {
        SrwGuard guard(Lock());
        if (RefCount()++ == 0) {
            Gdiplus::GdiplusStartupInput input;
            if (Gdiplus::GdiplusStartup(&Token(), &input, nullptr) != Gdiplus::Ok) Token() = 0;
        }
        active_ = Token() != 0;
    }

    ~GdiplusGuard() {
        SrwGuard guard(Lock());
        if (--RefCount() == 0 && Token() != 0) {
            Gdiplus::GdiplusShutdown(Token());
            Token() = 0;
        }
    }

    explicit operator bool() const { return active_; }
    GdiplusGuard(const GdiplusGuard&) = delete;
    GdiplusGuard& operator=(const GdiplusGuard&) = delete;

private:
    static SRWLOCK& Lock() { static SRWLOCK lock = SRWLOCK_INIT; return lock; }
    static int& RefCount() { static int count = 0; return count; }
    static ULONG_PTR& Token() { static ULONG_PTR token = 0; return token; }
    bool active_ = false;
};
}
