#pragma once
#include <cstdint>
#include <vector>

namespace indicator {
// Synthesizes a short 44.1 kHz mono 16-bit PCM WAV with 5 ms fade ramps and
// perceptual squared-gain volume (adapted from CapsNumTray's Tones.cs, MIT).
std::vector<std::uint8_t> BuildToneWav(unsigned frequencyHz, int durationMs, int volumePercent);
void PlayToneAsync(unsigned frequencyHz, int durationMs, int volumePercent);
void StopTone();
}
