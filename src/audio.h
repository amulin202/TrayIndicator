#pragma once
namespace indicator {
bool ReadVolume(unsigned& percent);
bool StepVolume(bool up);
bool ReadMute(bool& muted);
bool SetMute(bool muted);
// Reads mute and optional volume (-1 when endpoint reports mute but not scalar volume).
bool ReadAudioState(bool& muted, int& volumePercent);
void ShutdownAudio();
}
