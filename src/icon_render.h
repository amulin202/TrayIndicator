#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <algorithm>
#include <vector>
namespace indicator {
inline int TrayIconSize(){
    auto taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);UINT dpi=taskbar?GetDpiForWindow(taskbar):GetDpiForSystem();
    return std::max(16,GetSystemMetricsForDpi(SM_CXSMICON,dpi?dpi:96));
}
inline HICON AlphaIcon(Gdiplus::Bitmap& source,int size){
    Gdiplus::Bitmap scaled(size,size,PixelFormat32bppPARGB);
    {Gdiplus::Graphics g(&scaled);g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.Clear(Gdiplus::Color(0,0,0,0));g.DrawImage(&source,Gdiplus::Rect(0,0,size,size),0,0,source.GetWidth(),source.GetHeight(),Gdiplus::UnitPixel);}
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=size;info.bmiHeader.biHeight=-size;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void* pixels=nullptr;auto color=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&pixels,nullptr,0);if(!color)return nullptr;
    Gdiplus::Rect rectangle(0,0,size,size);Gdiplus::BitmapData data{};
    if(scaled.LockBits(&rectangle,Gdiplus::ImageLockModeRead,PixelFormat32bppPARGB,&data)!=Gdiplus::Ok){DeleteObject(color);return nullptr;}
    for(int y=0;y<size;++y)CopyMemory(static_cast<BYTE*>(pixels)+y*size*4,static_cast<BYTE*>(data.Scan0)+y*data.Stride,size*4);scaled.UnlockBits(&data);
    std::vector<BYTE> maskBytes(((size+31)/32)*4*size,0);auto mask=CreateBitmap(size,size,1,1,maskBytes.data());
    ICONINFO icon{};icon.fIcon=TRUE;icon.hbmColor=color;icon.hbmMask=mask;auto result=mask?CreateIconIndirect(&icon):nullptr;
    if(mask)DeleteObject(mask);DeleteObject(color);return result;
}
}
