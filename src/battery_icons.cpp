#define NOMINMAX
#include "battery.h"
#include <gdiplus.h>
#include <objidl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include "icon_render.h"

#pragma comment(lib,"gdiplus.lib")

namespace indicator {
struct BatteryIconRenderer::Implementation {
    ULONG_PTR token = 0;
    std::array<std::unique_ptr<Gdiplus::Bitmap>,32> glyphs;
    explicit Implementation(HINSTANCE instance) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token,&input,nullptr) != Gdiplus::Ok) { token=0; return; }
        for (int theme=0;theme<2;++theme) for (int kind=0;kind<5;++kind) {
            const auto resource=FindResourceW(instance,MAKEINTRESOURCEW(2000+theme*16+kind),RT_RCDATA);
            if (!resource) continue;
            const auto data=LoadResource(instance,resource);
            const DWORD size=SizeofResource(instance,resource);
            if (!data || !size) continue;
            const auto memory=GlobalAlloc(GMEM_MOVEABLE,size);
            if (!memory) continue;
            auto* bytes=GlobalLock(memory);
            if (!bytes) { GlobalFree(memory); continue; }
            CopyMemory(bytes,LockResource(data),size);GlobalUnlock(memory);
            IStream* stream=nullptr;
            if (FAILED(CreateStreamOnHGlobal(memory,TRUE,&stream))) { GlobalFree(memory); continue; }
            auto source=std::unique_ptr<Gdiplus::Bitmap>(Gdiplus::Bitmap::FromStream(stream));
            if (source && source->GetLastStatus()==Gdiplus::Ok)
                glyphs[theme*16+kind].reset(source->Clone(0,0,64,64,PixelFormat32bppARGB));
            source.reset();stream->Release();
        }
    }
    ~Implementation() {
        for (auto& bitmap : glyphs) bitmap.reset();
        if (token) Gdiplus::GdiplusShutdown(token);
    }
};

BatteryIconRenderer::BatteryIconRenderer(HINSTANCE instance):impl_(new Implementation(instance)) {}
BatteryIconRenderer::~BatteryIconRenderer() = default;

HICON BatteryIconRenderer::Render(const BatteryDevice& device) {
    if (!impl_->token) return nullptr;
    DWORD light=0,size=sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size);
    const BYTE foreground=light ? 0 : 255;
    const bool active=device.percent>=0 || device.charging;
    const int targetSize=TrayIconSize();
    Gdiplus::Bitmap bitmap(targetSize*4,targetSize*4,PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&bitmap);
    graphics.ScaleTransform(targetSize/16.0f,targetSize/16.0f);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.Clear(Gdiplus::Color(0,0,0,0));
    Gdiplus::Pen track(Gdiplus::Color(active ? 70 : 45,foreground,foreground,foreground),6.5f);
    graphics.DrawEllipse(&track,3.75f,3.75f,56.5f,56.5f);
    const auto color=device.charging ? Gdiplus::Color(255,16,196,80) :
        device.percent<=20 && device.percent>=0 ? Gdiplus::Color(255,232,17,35) :
        device.percent<=30 && device.percent>=0 ? Gdiplus::Color(255,255,185,0) :
        Gdiplus::Color(255,foreground,foreground,foreground);
    Gdiplus::Pen arc(color,6.5f);
    arc.SetStartCap(Gdiplus::LineCapRound);arc.SetEndCap(Gdiplus::LineCapRound);
    if (device.percent>=100) graphics.DrawEllipse(&arc,3.75f,3.75f,56.5f,56.5f);
    else if (device.percent>0) graphics.DrawArc(&arc,3.75f,3.75f,56.5f,56.5f,-90.0f,3.6f*std::max(device.percent,2));
    else if (device.charging) for (int start=-90;start<270;start+=45)
        graphics.DrawArc(&arc,3.75f,3.75f,56.5f,56.5f,static_cast<float>(start),30.0f);
    const int kind=static_cast<int>(device.kind);
    const int index=(light ? 16 : 0)+(kind<=4?kind:0);
    if(device.kind==BatteryKind::Phone){
        Gdiplus::Pen outline(Gdiplus::Color(255,foreground,foreground,foreground),3.0f);
        graphics.DrawRectangle(&outline,23.0f,17.0f,18.0f,31.0f);graphics.DrawLine(&outline,29.0f,42.0f,35.0f,42.0f);
    } else if(device.kind==BatteryKind::Unknown||device.kind==BatteryKind::Portable){
        Gdiplus::Pen outline(Gdiplus::Color(255,foreground,foreground,foreground),3.0f);
        if(device.source==L"USB receiver"){
            graphics.DrawRectangle(&outline,22.0f,25.0f,20.0f,23.0f);graphics.DrawRectangle(&outline,26.0f,16.0f,12.0f,9.0f);
            graphics.DrawLine(&outline,30.0f,18.0f,30.0f,22.0f);graphics.DrawLine(&outline,34.0f,18.0f,34.0f,22.0f);
        }else{
            graphics.DrawRectangle(&outline,22.0f,22.0f,20.0f,24.0f);graphics.DrawLine(&outline,28.0f,17.0f,36.0f,17.0f);
        }
    } else if (impl_->glyphs[index]) {
        Gdiplus::ImageAttributes attributes;
        Gdiplus::ColorMatrix matrix={1,0,0,0,0, 0,1,0,0,0, 0,0,1,0,0, 0,0,0,active?1.0f:0.43f,0, 0,0,0,0,1};
        attributes.SetColorMatrix(&matrix);
        graphics.DrawImage(impl_->glyphs[index].get(),Gdiplus::Rect(0,0,64,64),0,0,64,64,Gdiplus::UnitPixel,&attributes);
    }
    graphics.Flush(Gdiplus::FlushIntentionSync);
    return AlphaIcon(bitmap,targetSize);
}
}
