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

namespace indicator {
namespace {
bool ModernAudio() {
    OSVERSIONINFOW version{sizeof(version)};
#pragma warning(suppress: 4996)
    return GetVersionExW(&version) && version.dwMajorVersion >= 6;
}

class Endpoint {
public:
    bool Open() {
        if (!apartment_) return false;
        ComPointer<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(enumerator.put()))) || !enumerator) return false;
        ComPointer<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender,eConsole,device.put())) || !device)
            return false;
        return SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_INPROC_SERVER,
                          nullptr,reinterpret_cast<void**>(volume_.put()))) && volume_;
    }
    IAudioEndpointVolume* operator->() const { return volume_.operator->(); }
private:
    ComApartment apartment_;
    ComPointer<IAudioEndpointVolume> volume_;
};

class Mixer {
public:
    Mixer() { mixerOpen(&handle_,0,0,0,0); }
    ~Mixer() { if (handle_) mixerClose(handle_); }
    bool Control(DWORD kind,MIXERCONTROLW& control) const {
        if (!handle_) return false;
        MIXERLINEW line{sizeof(line)};
        line.dwComponentType = MIXERLINE_COMPONENTTYPE_DST_SPEAKERS;
        if (mixerGetLineInfoW(reinterpret_cast<HMIXEROBJ>(handle_),&line,
            MIXER_OBJECTF_HMIXER | MIXER_GETLINEINFOF_COMPONENTTYPE) != MMSYSERR_NOERROR) return false;
        MIXERLINECONTROLSW controls{sizeof(controls)};
        controls.dwLineID = line.dwLineID;
        controls.dwControlType = kind;
        controls.cControls = 1;
        controls.cbmxctrl = sizeof(control);
        controls.pamxctrl = &control;
        return mixerGetLineControlsW(reinterpret_cast<HMIXEROBJ>(handle_),&controls,
            MIXER_OBJECTF_HMIXER | MIXER_GETLINECONTROLSF_ONEBYTYPE) == MMSYSERR_NOERROR;
    }
    bool Value(const MIXERCONTROLW& control,DWORD& value,bool write = false) const {
        MIXERCONTROLDETAILS details{sizeof(details)};
        details.dwControlID = control.dwControlID;
        details.cChannels = 1;
        details.cbDetails = sizeof(value);
        details.paDetails = &value;
        if (write) return mixerSetControlDetails(reinterpret_cast<HMIXEROBJ>(handle_),&details,
                                                MIXER_OBJECTF_HMIXER) == MMSYSERR_NOERROR;
        return mixerGetControlDetailsW(reinterpret_cast<HMIXEROBJ>(handle_),&details,
                                       MIXER_OBJECTF_HMIXER) == MMSYSERR_NOERROR;
    }
private:
    HMIXER handle_ = nullptr;
};
}

bool ReadVolume(unsigned& percent) {
    percent = 0;
    if (ModernAudio()) {
        Endpoint endpoint;
        float scalar = 0;
        if (!endpoint.Open() || FAILED(endpoint->GetMasterVolumeLevelScalar(&scalar))) return false;
        percent = static_cast<unsigned>(std::lround(std::clamp(scalar,0.0f,1.0f)*100));
        return true;
    }
    Mixer mixer;
    MIXERCONTROLW control{sizeof(control)};
    DWORD value = 0;
    if (!mixer.Control(MIXERCONTROL_CONTROLTYPE_VOLUME,control) || !control.Bounds.dwMaximum ||
        !mixer.Value(control,value)) return false;
    percent = static_cast<unsigned>(100ull*value/control.Bounds.dwMaximum);
    percent = std::min(percent,100u);
    return true;
}

bool StepVolume(bool up) {
    if (ModernAudio()) {
        Endpoint endpoint;
        if (!endpoint.Open()) return false;
        return SUCCEEDED(up ? endpoint->VolumeStepUp(nullptr) : endpoint->VolumeStepDown(nullptr));
    }
    unsigned percent = 0;
    if (!ReadVolume(percent)) return false;
    percent = up ? std::min(100u,percent+5) : (percent > 5 ? percent-5 : 0);
    Mixer mixer;
    MIXERCONTROLW control{sizeof(control)};
    if (!mixer.Control(MIXERCONTROL_CONTROLTYPE_VOLUME,control)) return false;
    DWORD value = static_cast<DWORD>(static_cast<std::uint64_t>(percent)*control.Bounds.dwMaximum/100);
    return mixer.Value(control,value,true);
}

bool ReadMute(bool& muted) {
    muted = false;
    if (ModernAudio()) {
        Endpoint endpoint;
        BOOL value = FALSE;
        if (!endpoint.Open() || FAILED(endpoint->GetMute(&value))) return false;
        muted = value != FALSE;
        return true;
    }
    Mixer mixer;
    MIXERCONTROLW control{sizeof(control)};
    DWORD value = 0;
    if (!mixer.Control(MIXERCONTROL_CONTROLTYPE_MUTE,control) || !mixer.Value(control,value)) return false;
    muted = value != 0;
    return true;
}

bool SetMute(bool muted) {
    if (ModernAudio()) {
        Endpoint endpoint;
        return endpoint.Open() && SUCCEEDED(endpoint->SetMute(muted,nullptr));
    }
    Mixer mixer;
    MIXERCONTROLW control{sizeof(control)};
    DWORD value = muted ? 1 : 0;
    return mixer.Control(MIXERCONTROL_CONTROLTYPE_MUTE,control) && mixer.Value(control,value,true);
}
}
