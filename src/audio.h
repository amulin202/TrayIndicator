#pragma once
namespace indicator {
bool ReadVolume(unsigned& percent);
bool StepVolume(bool up);
bool ReadMute(bool& muted);
bool SetMute(bool muted);
}
