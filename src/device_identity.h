#pragma once
#include <windows.h>
#include <cfgmgr32.h>
#include <cwctype>
#include <string>
namespace indicator::device_identity {
enum class Transport { Unknown,Usb,Bluetooth };
inline Transport PhysicalTransport(DEVINST node){
    Transport result=Transport::Unknown;
    for(int depth=0;depth<20;++depth){
        wchar_t text[1024]{};if(CM_Get_Device_IDW(node,text,1024,0)!=CR_SUCCESS)return Transport::Unknown;
        std::wstring id=text;for(auto& c:id)c=static_cast<wchar_t>(towlower(c));
        const bool platformRoot=id.rfind(L"root\\acpi_hal\\",0)==0||id.rfind(L"root\\pci\\",0)==0;
        if((id.rfind(L"root\\",0)==0&&!platformRoot)||id.rfind(L"swd\\",0)==0||id.find(L"vhf")!=id.npos||id.find(L"rdp_kbd")!=id.npos||id.find(L"rdp_mou")!=id.npos)return Transport::Unknown;
        if(id.rfind(L"bthenum\\",0)==0||id.rfind(L"bthle",0)==0)result=Transport::Bluetooth;
        if(id.rfind(L"usb\\vid_",0)==0&&result==Transport::Unknown)result=Transport::Usb;
        DEVINST parent=0;if(CM_Get_Parent(&parent,node,0)!=CR_SUCCESS)break;node=parent;
    }
    return result;
}
}
