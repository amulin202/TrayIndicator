#define NOMINMAX
#include "audio.h"
#include "com_support.h"
#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace indicator {
namespace {
struct AudioLock {
    SRWLOCK& lock;
    explicit AudioLock(SRWLOCK& l) : lock(l) { AcquireSRWLockExclusive(&lock); }
    ~AudioLock() { ReleaseSRWLockExclusive(&lock); }
};

struct CachedEndpoint {
    SRWLOCK lock = SRWLOCK_INIT;
    IMMDeviceEnumerator* enumerator = nullptr;
    IAudioEndpointVolume* volume = nullptr;
    std::wstring deviceId;
    DWORD threadId = 0;

    void ReleaseUnlocked() {
        if (volume) { volume->Release(); volume = nullptr; }
        if (enumerator) { enumerator->Release(); enumerator = nullptr; }
        deviceId.clear();
        threadId = 0;
    }

    IAudioEndpointVolume* AcquireUnlocked(ComApartment& apartment) {
        if (!apartment) return nullptr;
        const DWORD tid = GetCurrentThreadId();
        if (threadId && threadId != tid) ReleaseUnlocked();
        if (!enumerator) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&enumerator))) || !enumerator) {
                enumerator = nullptr;
                return nullptr;
            }
            threadId = tid;
        }
        ComPointer<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.put())) || !device) {
            if (volume) { volume->Release(); volume = nullptr; }
            deviceId.clear();
            return nullptr;
        }
        LPWSTR rawId = nullptr;
        std::wstring currentId;
        if (SUCCEEDED(device->GetId(&rawId)) && rawId) {
            currentId = rawId;
            CoTaskMemFree(rawId);
        }
        if (!volume || (!currentId.empty() && currentId != deviceId)) {
            if (volume) { volume->Release(); volume = nullptr; }
            if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER,
                                           nullptr, reinterpret_cast<void**>(&volume))) && volume) {
                deviceId = currentId;
            } else {
                volume = nullptr;
                deviceId.clear();
            }
        }
        return volume;
    }

    void InvalidateVolumeUnlocked() {
        if (volume) { volume->Release(); volume = nullptr; }
        deviceId.clear();
    }
};

CachedEndpoint& AudioCache() {
    static CachedEndpoint cache;
    return cache;
}
}

void ShutdownAudio() {
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    cache.ReleaseUnlocked();
}

bool ReadVolume(unsigned& percent) {
    percent = 0;
    ComApartment apartment;
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    auto* vol = cache.AcquireUnlocked(apartment);
    if (!vol) return false;
    float scalar = 0.0f;
    if (FAILED(vol->GetMasterVolumeLevelScalar(&scalar))) {
        cache.InvalidateVolumeUnlocked();
        return false;
    }
    percent = static_cast<unsigned>(std::lround(std::clamp(scalar, 0.0f, 1.0f) * 100.0f));
    return true;
}

bool StepVolume(bool up) {
    ComApartment apartment;
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    auto* vol = cache.AcquireUnlocked(apartment);
    if (!vol) return false;
    const HRESULT hr = up ? vol->VolumeStepUp(nullptr) : vol->VolumeStepDown(nullptr);
    if (FAILED(hr)) {
        cache.InvalidateVolumeUnlocked();
        return false;
    }
    return true;
}

bool ReadMute(bool& muted) {
    muted = false;
    ComApartment apartment;
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    auto* vol = cache.AcquireUnlocked(apartment);
    if (!vol) return false;
    BOOL value = FALSE;
    if (FAILED(vol->GetMute(&value))) {
        cache.InvalidateVolumeUnlocked();
        return false;
    }
    muted = value != FALSE;
    return true;
}

bool SetMute(bool muted) {
    ComApartment apartment;
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    auto* vol = cache.AcquireUnlocked(apartment);
    if (!vol) return false;
    if (FAILED(vol->SetMute(muted ? TRUE : FALSE, nullptr))) {
        cache.InvalidateVolumeUnlocked();
        return false;
    }
    return true;
}

bool ReadAudioState(bool& muted, int& volumePercent) {
    muted = false;
    volumePercent = -1;
    ComApartment apartment;
    auto& cache = AudioCache();
    AudioLock lock(cache.lock);
    auto* vol = cache.AcquireUnlocked(apartment);
    if (!vol) return false;
    BOOL muteVal = FALSE;
    if (FAILED(vol->GetMute(&muteVal))) {
        cache.InvalidateVolumeUnlocked();
        return false;
    }
    muted = muteVal != FALSE;
    float scalar = 0.0f;
    if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) {
        volumePercent = static_cast<int>(std::lround(std::clamp(scalar, 0.0f, 1.0f) * 100.0f));
    }
    return true;
}
}
