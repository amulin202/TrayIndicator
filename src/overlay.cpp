#define NOMINMAX
#include "overlay.h"
#include "advanced_ui.h"
#include <shellscalingapi.h>
#include <algorithm>
#include <bit>
#include <gdiplus.h>
#pragma comment(lib,"gdiplus.lib")
#pragma comment(lib,"shcore.lib")
namespace indicator {
namespace {
HMONITOR Monitor(const Settings& s){
    POINT cursor{};GetCursorPos(&cursor);auto primary=MonitorFromPoint(POINT{},MONITOR_DEFAULTTOPRIMARY);
    if(s.osdMonitor==L"*cursor*")return MonitorFromPoint(cursor,MONITOR_DEFAULTTOPRIMARY);
    struct Match{const std::wstring& name;HMONITOR result;};Match match{s.osdMonitor,primary};
    if(!s.osdMonitor.empty())EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR h,HDC,LPRECT,LPARAM p)->BOOL{auto m=reinterpret_cast<Match*>(p);MONITORINFOEXW info{};info.cbSize=sizeof(info);if(GetMonitorInfoW(h,&info)&&m->name==info.szDevice)m->result=h;return TRUE;},reinterpret_cast<LPARAM>(&match));return match.result;
}
}
unsigned OverlayMask(const Settings& s,unsigned locks,bool transient){
    unsigned mask=s.osdMode==1?7:s.osdMode==2?locks:transient?7:0;
    return (mask|s.osdPinned)&s.osdKeys&7;
}
RECT OverlayBounds(const Settings& s,unsigned locks,bool transient,bool volume){
    const auto monitor=Monitor(s);MONITORINFO info{sizeof(info)};GetMonitorInfoW(monitor,&info);auto work=info.rcWork;
    UINT dx=96,dy=96;GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&dx,&dy);
    const auto mask=OverlayMask(s,locks,transient);const int count=std::max(1,std::popcount(mask));
    bool classic=volume||(s.osdLayout==0&&mask==7);
    int width=classic?121:s.osdLayout==2?160:count*140+12;
    int height=classic?122:s.osdLayout==2?count*48+12:68;
    width=std::clamp(MulDiv(width,s.osdScale*static_cast<int>(dx),9600),32,static_cast<int>(work.right-work.left));
    height=std::clamp(MulDiv(height,s.osdScale*static_cast<int>(dy),9600),32,static_cast<int>(work.bottom-work.top));
    const int margin=MulDiv(10,dx,96);int column=1,row=1;
    if(s.location.size()==2){column=s.location[0]==L'l'?0:s.location[0]==L'r'?2:1;row=s.location[1]==L't'?0:s.location[1]==L'b'?2:1;}
    int x=column==0?work.left+margin:column==2?work.right-width-margin:work.left+(work.right-work.left-width)/2;
    int y=row==0?work.top+margin:row==2?work.bottom-height-margin:work.top+(work.bottom-work.top-height)/2;
    if(s.osdCustomPosition){x=s.osdX;y=s.osdY;}
    x=std::clamp(x,static_cast<int>(work.left),static_cast<int>(work.right)-width);y=std::clamp(y,static_cast<int>(work.top),static_cast<int>(work.bottom)-height);
    return {x,y,x+width,y+height};
}
void PositionOverlay(HWND window,const Settings& s,unsigned locks,bool transient,bool volume){
    auto r=OverlayBounds(s,locks,transient,volume);
    auto style=GetWindowLongPtrW(window,GWL_EXSTYLE)|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW;
    if(s.osdDraggable)style&=~WS_EX_TRANSPARENT;else style|=WS_EX_TRANSPARENT;
    SetWindowLongPtrW(window,GWL_EXSTYLE,style);
    SetWindowPos(window,HWND_TOPMOST,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE);
    auto region=CreateRoundRectRgn(0,0,r.right-r.left+1,r.bottom-r.top+1,20,20);if(!SetWindowRgn(window,region,TRUE))DeleteObject(region);
}
void PaintOverlay(HWND window,HDC dc,const Settings& s,unsigned locks,bool transient,HDC frame,bool ready,bool volume){
    RECT client{};GetClientRect(window,&client);const auto mask=OverlayMask(s,locks,transient);
    if(volume||(s.osdLayout==0&&mask==7)){
        FillRect(dc,&client,GetSysColorBrush(COLOR_BTNFACE));if(ready&&frame)SetStretchBltMode(dc,HALFTONE),StretchBlt(dc,0,0,client.right,client.bottom,frame,0,0,121,122,SRCCOPY);return;
    }
    const bool dark=s.osdTheme==2||(s.osdTheme==0&&SystemDark(false));
    const COLORREF background=dark?RGB(30,34,40):RGB(246,248,250),foreground=dark?RGB(235,239,245):RGB(35,42,50);
    auto brush=CreateSolidBrush(background);FillRect(dc,&client,brush);DeleteObject(brush);SetBkMode(dc,TRANSPARENT);
    const int count=std::max(1,std::popcount(mask)),padding=std::max<int>(4,client.bottom/16);int index=0;
    const wchar_t* names[]={L"Caps Lock",L"Num Lock",L"Scroll Lock"};const unsigned bits[]={2,4,1};
    for(int i=0;i<3;++i)if(mask&bits[i]){
        RECT r=client;if(s.osdLayout==2){r.top=index*client.bottom/count;r.bottom=(index+1)*client.bottom/count;}else{r.left=index*client.right/count;r.right=(index+1)*client.right/count;}
        ++index;InflateRect(&r,-padding,-padding);const bool on=(locks&bits[i])!=0;
        auto cell=CreateSolidBrush(on?(dark?RGB(34,94,58):RGB(211,240,222)):(dark?RGB(48,53,62):RGB(229,233,238)));FillRect(dc,&r,cell);DeleteObject(cell);
        int fontHeight=std::max<int>(11,(r.bottom-r.top)*2/5);
        auto makeFont=[](int height){return CreateFontW(-height,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");};
        auto font=makeFont(fontHeight);auto old=SelectObject(dc,font);SetTextColor(dc,foreground);
        auto label=std::wstring(names[i])+L" "+(s.language==UiLanguage::English?(on?L"ON":L"OFF"):(on?L"开":L"关"));
        const int available=std::max<int>(1,r.right-r.left-8);
        for(int attempt=0;attempt<3;++attempt){SIZE size{};GetTextExtentPoint32W(dc,label.c_str(),static_cast<int>(label.size()),&size);if(size.cx<=available||fontHeight<=6)break;
            fontHeight=std::max(6,std::min(fontHeight-1,fontHeight*available/static_cast<int>(size.cx)));
            SelectObject(dc,old);DeleteObject(font);font=makeFont(fontHeight);SelectObject(dc,font);
        }
        DrawTextW(dc,label.c_str(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,old);DeleteObject(font);
    }
}
// KeySentry's mute display reads the audio endpoint after the key event and shows
// that state, rather than predicting it by toggling a cached value.
void PaintMuteOverlay(HWND window,HDC dc,const Settings& s,bool muted,unsigned volume){
    RECT r{};GetClientRect(window,&r);const bool dark=s.osdTheme==2||(s.osdTheme==0&&SystemDark(false));
    const auto background=dark?RGB(30,34,40):RGB(246,248,250);auto brush=CreateSolidBrush(background);FillRect(dc,&r,brush);DeleteObject(brush);
    Gdiplus::Graphics g(dc);g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    const float scale=std::min(r.right,r.bottom)/64.0f;g.TranslateTransform((r.right-64*scale)/2,(r.bottom-64*scale)/2);g.ScaleTransform(scale,scale);
    const auto ink=muted?Gdiplus::Color(255,200,50,65):dark?Gdiplus::Color(255,235,239,245):Gdiplus::Color(255,35,42,50);
    Gdiplus::SolidBrush speaker(ink);const Gdiplus::PointF shape[]={{12,25},{23,25},{36,15},{36,47},{23,37},{12,37}};g.FillPolygon(&speaker,shape,6);
    Gdiplus::Pen pen(ink,3.0f);pen.SetStartCap(Gdiplus::LineCapRound);pen.SetEndCap(Gdiplus::LineCapRound);
    if(muted){g.DrawLine(&pen,44.0f,24.0f,56.0f,38.0f);g.DrawLine(&pen,44.0f,38.0f,56.0f,24.0f);}
    else {
        if(volume>0)g.DrawArc(&pen,30.0f,23.0f,15.0f,17.0f,-55.0f,110.0f);
        if(volume>=35)g.DrawArc(&pen,26.0f,17.0f,27.0f,29.0f,-55.0f,110.0f);
        if(volume>=70)g.DrawArc(&pen,22.0f,11.0f,39.0f,41.0f,-55.0f,110.0f);
    }
    Gdiplus::Pen track(Gdiplus::Color(70,dark?235:35,dark?239:42,dark?245:50),3.0f);track.SetStartCap(Gdiplus::LineCapRound);track.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&track,14.0f,55.0f,54.0f,55.0f);
    if(!muted&&volume)g.DrawLine(&pen,14.0f,55.0f,14.0f+40.0f*std::min(volume,100u)/100.0f,55.0f);
}
}
