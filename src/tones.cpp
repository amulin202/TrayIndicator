#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "tones.h"
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "winmm.lib")

namespace indicator {
namespace {
constexpr unsigned kSampleRate = 44100;
constexpr double kTwoPi = 6.28318530717958647692;
SRWLOCK g_toneLock = SRWLOCK_INIT;
std::vector<std::uint8_t> g_activeWav;

template <typename T>
void AppendLe(std::vector<std::uint8_t>& out, T value) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}
}

std::vector<std::uint8_t> BuildToneWav(unsigned frequencyHz, int durationMs, int volumePercent) {
    const int vol = std::clamp(volumePercent, 0, 100);
    const int duration = std::clamp(durationMs, 20, 1000);
    const unsigned freq = std::clamp(frequencyHz, 120u, 8000u);
    const int sampleCount = static_cast<int>((static_cast<long long>(kSampleRate) * duration) / 1000);
    const int fadeSamples = std::max(1, static_cast<int>(kSampleRate * 5 / 1000));
    const double normalized = vol / 100.0;
    const double peak = 0.5 * 32767.0 * (normalized * normalized);

    const std::uint32_t dataBytes = static_cast<std::uint32_t>(sampleCount * 2);
    std::vector<std::uint8_t> wav;
    wav.reserve(44 + dataBytes);

    const auto appendTag = [&](const char tag[4]) {
        wav.insert(wav.end(), reinterpret_cast<const std::uint8_t*>(tag),
                   reinterpret_cast<const std::uint8_t*>(tag) + 4);
    };
    appendTag("RIFF");
    AppendLe<std::uint32_t>(wav, 36u + dataBytes);
    appendTag("WAVE");
    appendTag("fmt ");
    AppendLe<std::uint32_t>(wav, 16u);
    AppendLe<std::uint16_t>(wav, 1u); // PCM
    AppendLe<std::uint16_t>(wav, 1u); // mono
    AppendLe<std::uint32_t>(wav, kSampleRate);
    AppendLe<std::uint32_t>(wav, kSampleRate * 2u);
    AppendLe<std::uint16_t>(wav, 2u);
    AppendLe<std::uint16_t>(wav, 16u);
    appendTag("data");
    AppendLe<std::uint32_t>(wav, dataBytes);

    for (int i = 0; i < sampleCount; ++i) {
        const double edge = static_cast<double>(std::min(i, sampleCount - 1 - i)) / fadeSamples;
        const double env = std::min(1.0, edge);
        const double sample = peak * env * std::sin(kTwoPi * freq * i / kSampleRate);
        AppendLe<std::int16_t>(wav, static_cast<std::int16_t>(std::lround(sample)));
    }
    return wav;
}

void PlayToneAsync(unsigned frequencyHz, int durationMs, int volumePercent) {
    if (volumePercent <= 0) return;
    auto next = BuildToneWav(frequencyHz, durationMs, volumePercent);
    AcquireSRWLockExclusive(&g_toneLock);
    PlaySoundW(nullptr, nullptr, 0);
    g_activeWav = std::move(next);
    PlaySoundW(reinterpret_cast<LPCWSTR>(g_activeWav.data()), nullptr,
               SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    ReleaseSRWLockExclusive(&g_toneLock);
}

void StopTone() {
    AcquireSRWLockExclusive(&g_toneLock);
    PlaySoundW(nullptr, nullptr, 0);
    g_activeWav.clear();
    ReleaseSRWLockExclusive(&g_toneLock);
}
}
